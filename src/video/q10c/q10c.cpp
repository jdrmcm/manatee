// Converts the Steam Frame decoder's 10-bit pictures, Q10C (Qualcomm's
// UBWC-compressed TP10, three 10-bit samples in four bytes), into P010 in
// host memory, with the stock Turnip driver. See q10c.h for the interface.
//
// The method is adapted from FramePlayerX (crates/fp-render/src/q10c.rs and
// shaders/q10c.wgsl), Copyright 2026 remotesojourner, Apache License 2.0;
// see NOTICE and LICENSE-APACHE in this folder. FramePlayerX found that the
// GPU reads TP10 itself (FMT6_TP10_Y and FMT6_TP10_UV) although Turnip has
// no TP10 images, and that Turnip lays out a compressed (UBWC) 32-bit image
// byte for byte as the decoder lays out a TP10 plane. So each plane is bound
// as a "carrier" image of 32-bit texels over the decoder's buffer, the
// carrier's texture descriptor is fetched through VK_EXT_descriptor_buffer,
// and its format and width are changed to the TP10 ones (fields from Mesa's
// a6xx register descriptions). A texture reads at most 2^24 samples right,
// so planes are read in bands of whole metadata tiles. The plane layout
// (Y metadata, Y, UV metadata, UV) and the descriptor fields are as
// FramePlayerX measured them.
//
// Changed from FramePlayerX: written in C++ against the Vulkan C API, with
// its own headless device; the compute pass writes P010 into a pooled
// host-visible buffer that libavcodec hands out as the frame (no storage
// images, no renderer); no Dolby Vision; the decoder's buffers are imported
// once per V4L2 buffer index; a check of the first pictures of each decoder.
#include "video/q10c/q10c.h"

#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "q10c_spv.h"

namespace {

void say(const char* fmt, ...) {
  char line[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  fprintf(stderr, "[q10c] %s\n", line);
}

// DRM_FORMAT_MOD_QCOM_COMPRESSED: Qualcomm's UBWC.
constexpr uint64_t kQcomCompressed = 0x0500000000000001ull;
// Carrier texels: four bytes, as three TP10 samples.
constexpr VkFormat kCarrier = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
// Most samples one TP10 texture reads correctly.
constexpr uint64_t kMaxBandSamples = 1ull << 24;
// Bands start on metadata tiles: 16 rows of 4-row blocks.
constexpr uint32_t kBandAlign = 64;
// First pictures of each decoder that get the sample check.
constexpr int kChecked = 5;

// The a6xx/a7xx texture descriptor (Mesa's A6XX_TEX_MEMOBJ): word, shift and
// bits of the fields read or changed here.
namespace tex {
struct Field {
  int word, shift, bits;
};
constexpr int kWords = 16;
constexpr Field kTileMode{0, 0, 2}, kFmt{0, 22, 8}, kWidth{1, 0, 15}, kHeight{1, 15, 15}, kFlag{3, 28, 1},
    kFlagPitch{10, 0, 7} /* 64-byte units */, kFlagLogH{10, 12, 4};
constexpr int kBase = 4;   // pixel address: low word, then 17 bits of the next
constexpr int kFlags = 7;  // compression metadata (flag buffer) address
constexpr uint32_t kTile6_3 = 3, kFmt10_10_10_2 = 0x36, kFmtTp10Y = 0x9e, kFmtTp10Uv = 0x9f;

uint32_t get(const uint32_t* d, Field f) { return (d[f.word] >> f.shift) & ((1u << f.bits) - 1); }
void set(uint32_t* d, Field f, uint32_t v) {
  uint32_t mask = ((1u << f.bits) - 1) << f.shift;
  d[f.word] = (d[f.word] & ~mask) | ((v << f.shift) & mask);
}
uint64_t address(const uint32_t* d, int w) { return d[w] | uint64_t(d[w + 1] & 0x1ffff) << 32; }
void setAddress(uint32_t* d, int w, uint64_t a) {
  d[w] = uint32_t(a);
  d[w + 1] = (d[w + 1] & ~0x1ffffu) | (uint32_t(a >> 32) & 0x1ffff);
}
}  // namespace tex

size_t alignUp(size_t v, size_t a) { return (v + a - 1) / a * a; }
size_t cdiv(size_t a, size_t b) { return (a + b - 1) / b; }

// Where a Q10C picture's planes are in its buffer.
struct Geometry {
  uint32_t width = 0, height = 0;  // visible
  uint32_t stride = 0;             // bytes a row, both planes
  uint32_t rows = 0;               // luma rows of the buffer
  size_t uvOffset = 0;             // UV metadata
  size_t size = 0;
  bool operator==(const Geometry&) const = default;
  uint32_t texels() const { return stride / 4; }
  uint32_t chromaWidth() const { return (width + 1) / 2; }
  uint32_t chromaHeight() const { return (height + 1) / 2; }
};

// From the capture format: Y metadata, Y, UV metadata and UV, each aligned
// to 4096, as Qualcomm lays out NV12_BPP10_UBWC. The driver reports only
// the stride and the total, so the total must match.
bool layoutOf(const MtQ10cFrame& f, Geometry& g) {
  size_t w = f.fmt_width, h = f.fmt_height, stride = f.stride;
  size_t wantStride = alignUp(alignUp(w, 192) * 4 / 3, 256);
  size_t yMeta = alignUp(alignUp(cdiv(w, 48), 64) * alignUp(cdiv(h, 4), 16), 4096);
  size_t y = alignUp(stride * alignUp(h, 16), 4096);
  size_t uvMeta = alignUp(alignUp(cdiv(cdiv(w, 2), 24), 64) * alignUp(cdiv(cdiv(h, 2), 4), 16), 4096);
  size_t uv = alignUp(stride * alignUp(cdiv(h, 2), 16), 4096);
  g.width = f.width;
  g.height = f.height;
  g.stride = f.stride;
  g.rows = f.fmt_height;
  g.uvOffset = yMeta + y;
  g.size = yMeta + y + uvMeta + uv;
  return f.width && f.height && f.width <= w && f.height <= h && stride == wantStride && g.size == f.sizeimage &&
         g.size <= f.length;
}

// Bands (first row, rows) that read a plane of `height` rows of `perRow`
// samples, each under the sample limit.
std::vector<std::pair<uint32_t, uint32_t>> bandsOf(uint32_t perRow, uint32_t height) {
  uint32_t fit = uint32_t(kMaxBandSamples / (perRow ? perRow : 1));
  uint32_t step = std::max(fit / kBandAlign * kBandAlign, kBandAlign);
  std::vector<std::pair<uint32_t, uint32_t>> out;
  for (uint32_t r = 0; r < height; r += step) out.push_back({r, std::min(step, height - r)});
  return out;
}

// The descriptor of rows row0..row0+rows of a TP10 plane `width` samples (UV
// pairs for the UV plane) wide, made from its carrier's descriptor (texels x
// carrierRows). False when the carrier's descriptor is not as expected.
bool tp10Band(const uint32_t* carrier, uint32_t texels, uint32_t carrierRows, uint32_t fmt, uint32_t width,
              uint32_t row0, uint32_t rows, uint64_t stride, uint32_t* d) {
  using namespace tex;
  bool expected = get(carrier, kFmt) == kFmt10_10_10_2 && get(carrier, kTileMode) == kTile6_3 &&
                  get(carrier, kWidth) == texels && get(carrier, kHeight) == carrierRows && get(carrier, kFlag) == 1 &&
                  get(carrier, kFlagPitch) != 0;
  if (!expected || row0 % kBandAlign || !rows) return false;
  memcpy(d, carrier, kWords * 4);
  set(d, kFmt, fmt);
  set(d, kWidth, width);
  set(d, kHeight, rows);
  // Blocks are 4 rows; block columns stay the carrier's.
  uint32_t blocks = uint32_t(cdiv(rows, 4)), logh = 0;
  while ((1u << logh) < blocks) ++logh;
  set(d, kFlagLogH, logh);
  uint64_t metaPitch = uint64_t(get(d, kFlagPitch)) * 64;
  uint64_t base = address(d, kBase), flags = address(d, kFlags);
  setAddress(d, kBase, base + row0 * stride);
  setAddress(d, kFlags, flags + (row0 / 4) * metaPitch);
  return true;
}

struct Slot {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  uint8_t* map = nullptr;
  VkDeviceAddress address = 0;
  size_t size = 0;
  bool busy = false;
};

struct Band {
  bool chroma;
  uint32_t row0, rows;
  VkDeviceSize offset;  // in the descriptor buffer
};

// A capture buffer imported once: its memory, carriers and band descriptors.
struct Import {
  Geometry g;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImage images[2] = {};
  VkImageView views[2] = {};
  VkBuffer descriptors = VK_NULL_HANDLE;
  VkDeviceMemory descriptorMemory = VK_NULL_HANDLE;
  VkDeviceAddress descriptorAddress = 0;
  std::vector<Band> bands;
};

struct Session {
  std::map<unsigned, Import> imports;
  int frames = 0;
  double gpuMs = 0;
};

class Converter {
 public:
  bool available() {
    std::call_once(once_, [this] {
      ok_ = init();
      if (!ok_) teardown();
    });
    std::lock_guard<std::mutex> lock(mutex_);
    return ok_ && !disabled_;
  }

  Session* open() { return available() ? new Session : nullptr; }

  void close(Session* s) {
    if (!s) return;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (device_) vkQueueWaitIdle(queue_);
      for (auto& [i, im] : s->imports) destroy(im);
      if (s->frames)
        say("%d pictures converted, %.2f ms each on the GPU", s->frames, s->gpuMs / s->frames);
    }
    delete s;
  }

  int convert(Session* s, MtQ10cFrame* f) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!ok_ || disabled_ || !s) return -1;
    Geometry g;
    if (!layoutOf(*f, g)) {
      fail("capture buffer %ux%u (stride %u, %u bytes) is not laid out as expected", f->fmt_width, f->fmt_height,
           f->stride, f->sizeimage);
      return -1;
    }
    auto it = s->imports.find(f->index);
    if (it != s->imports.end() && !(it->second.g == g)) {
      vkQueueWaitIdle(queue_);
      destroy(it->second);
      s->imports.erase(it);
      it = s->imports.end();
    }
    if (it == s->imports.end()) {
      Import im;
      im.g = g;
      if (!importBuffer(*f, im)) {
        destroy(im);
        return -1;
      }
      it = s->imports.emplace(f->index, std::move(im)).first;
    }
    Import& im = it->second;
    size_t pitch = alignUp(size_t(g.width) * 2, 64);
    size_t uvAt = alignUp(pitch * g.height, 64);
    size_t bytes = uvAt + pitch * g.chromaHeight() + 64;
    Slot* slot = acquire(bytes);
    if (!slot) return -1;
    auto t0 = std::chrono::steady_clock::now();
    if (!run(im, *slot, pitch, uvAt)) {
      release(slot);
      return -1;
    }
    s->gpuMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (s->frames < kChecked && !looksLikePicture(slot->map, pitch, uvAt, g)) {
      release(slot);
      fail("picture %d of %ux%u does not look like a picture", s->frames, g.width, g.height);
      return -1;
    }
    if (s->frames++ == 0) say("%ux%u Q10C to P010 on %s", g.width, g.height, driver_.c_str());
    f->buffer = slot;
    f->buffer_data = slot->map;
    f->buffer_size = slot->size;
    f->data[0] = slot->map;
    f->data[1] = slot->map + uvAt;
    f->linesize[0] = f->linesize[1] = int(pitch);
    return 0;
  }

  void release(void* p) {
    std::lock_guard<std::mutex> lock(poolMutex_);
    static_cast<Slot*>(p)->busy = false;
  }

 private:
  std::once_flag once_;
  std::mutex mutex_;      // the device and queue
  std::mutex poolMutex_;  // output slots (released from other threads)
  bool ok_ = false, disabled_ = false;
  std::string driver_;

  VkInstance instance_ = VK_NULL_HANDLE;
  VkPhysicalDevice pdev_ = VK_NULL_HANDLE;
  VkDevice device_ = VK_NULL_HANDLE;
  VkQueue queue_ = VK_NULL_HANDLE;
  uint32_t family_ = 0, foreign_ = VK_QUEUE_FAMILY_EXTERNAL;
  VkPhysicalDeviceMemoryProperties memProps_{};
  VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkPipeline luma_ = VK_NULL_HANDLE, chroma_ = VK_NULL_HANDLE;
  VkCommandPool pool_ = VK_NULL_HANDLE;
  VkCommandBuffer cmd_ = VK_NULL_HANDLE;
  VkFence fence_ = VK_NULL_HANDLE;
  VkDeviceSize setSize_ = 0, bindingOffset_ = 0;
  size_t sampledSize_ = 0;
  std::vector<std::unique_ptr<Slot>> slots_;

  PFN_vkGetDescriptorEXT getDescriptor_ = nullptr;
  PFN_vkGetDescriptorSetLayoutSizeEXT setLayoutSize_ = nullptr;
  PFN_vkGetDescriptorSetLayoutBindingOffsetEXT bindingOffsetOf_ = nullptr;
  PFN_vkCmdBindDescriptorBuffersEXT bindDescriptorBuffers_ = nullptr;
  PFN_vkCmdSetDescriptorBufferOffsetsEXT setDescriptorOffsets_ = nullptr;
  PFN_vkGetMemoryFdPropertiesKHR memoryFdProperties_ = nullptr;

  // Logs why, turns the converter off for the process. Always false.
  bool fail(const char* fmt, ...) {
    char why[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(why, sizeof why, fmt, ap);
    va_end(ap);
    say("10-bit hardware decoding off: %s", why);
    disabled_ = true;
    return false;
  }

  bool refuse(const char* why) {
    say("10-bit hardware decoding unavailable: %s", why);
    return false;
  }

  int memoryType(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags prefer = 0) {
    for (int pass = 0; pass < 2; ++pass)
      for (uint32_t i = 0; i < memProps_.memoryTypeCount; ++i) {
        VkMemoryPropertyFlags f = memProps_.memoryTypes[i].propertyFlags;
        VkMemoryPropertyFlags need = pass == 0 ? want | prefer : want;
        if ((bits & (1u << i)) && (f & need) == need) return int(i);
      }
    return -1;
  }

  VkDeviceMemory allocate(VkDeviceSize size, uint32_t bits, VkMemoryPropertyFlags prefer, bool address) {
    int type = memoryType(bits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, prefer);
    if (type < 0) return VK_NULL_HANDLE;
    VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, address ? &flags : nullptr, size, uint32_t(type)};
    VkDeviceMemory m = VK_NULL_HANDLE;
    return vkAllocateMemory(device_, &info, nullptr, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
  }

  bool init() {
    if (const char* e = std::getenv("MANATEE_Q10C"); e && !strcmp(e, "0")) return refuse("MANATEE_Q10C=0");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "manatee-q10c";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    if (vkCreateInstance(&ici, nullptr, &instance_) != VK_SUCCESS) return refuse("no Vulkan");
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(instance_, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(instance_, &n, devs.data());
    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &driver};
    for (VkPhysicalDevice d : devs) {
      vkGetPhysicalDeviceProperties2(d, &props);
      if (driver.driverID == VK_DRIVER_ID_MESA_TURNIP) {
        pdev_ = d;
        break;
      }
    }
    if (!pdev_) return refuse("no Turnip GPU");
    if (props.properties.apiVersion < VK_API_VERSION_1_3) return refuse("Vulkan 1.3 needed");
    driver_ = std::string(props.properties.deviceName) + ", " + driver.driverInfo;
    // The descriptor fields come from Mesa's a6xx/a7xx descriptions and were
    // measured with Mesa 26.3; older Turnip lays out UBWC differently.
    int major = 0, minor = 0;
    if (sscanf(driver.driverInfo, "Mesa %d.%d", &major, &minor) != 2 || major < 25)
      return refuse(("untested driver: " + driver_).c_str());

    uint32_t ne = 0;
    vkEnumerateDeviceExtensionProperties(pdev_, nullptr, &ne, nullptr);
    std::vector<VkExtensionProperties> exts(ne);
    vkEnumerateDeviceExtensionProperties(pdev_, nullptr, &ne, exts.data());
    auto has = [&](const char* name) {
      for (auto& e : exts)
        if (!strcmp(e.extensionName, name)) return true;
      return false;
    };
    std::vector<const char*> want = {VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME,
                                     VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
                                     VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
                                     VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME};
    for (const char* e : want)
      if (!has(e)) return refuse((std::string("no ") + e).c_str());
    if (has(VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME)) {
      want.push_back(VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME);
      foreign_ = VK_QUEUE_FAMILY_FOREIGN_EXT;
    }

    VkPhysicalDeviceDescriptorBufferFeaturesEXT dbf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT};
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &dbf};
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12};
    vkGetPhysicalDeviceFeatures2(pdev_, &f2);
    if (!f12.bufferDeviceAddress || !dbf.descriptorBuffer) return refuse("no descriptor buffers");
    VkPhysicalDeviceDescriptorBufferPropertiesEXT dbp{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &dbp};
    vkGetPhysicalDeviceProperties2(pdev_, &p2);
    if (dbp.sampledImageDescriptorSize != tex::kWords * 4) return refuse("texture descriptors of another size");
    sampledSize_ = dbp.sampledImageDescriptorSize;

    // Compressed 32-bit images to carry TP10.
    VkDrmFormatModifierPropertiesListEXT list{VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT};
    VkFormatProperties2 fp{VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, &list};
    vkGetPhysicalDeviceFormatProperties2(pdev_, kCarrier, &fp);
    std::vector<VkDrmFormatModifierPropertiesEXT> mods(list.drmFormatModifierCount);
    list.pDrmFormatModifierProperties = mods.data();
    vkGetPhysicalDeviceFormatProperties2(pdev_, kCarrier, &fp);
    bool ubwc = false;
    for (auto& m : mods)
      if (m.drmFormatModifier == kQcomCompressed && (m.drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
        ubwc = true;
    if (!ubwc) return refuse("no compressed 32-bit images");

    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pdev_, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq);
    vkGetPhysicalDeviceQueueFamilyProperties(pdev_, &nq, qf.data());
    family_ = nq;
    for (uint32_t i = 0; i < nq; ++i)
      if (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
        family_ = i;
        break;
      }
    if (family_ == nq) return refuse("no compute queue");
    float prio = 1;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family_, 1, &prio};
    VkPhysicalDeviceDescriptorBufferFeaturesEXT dbOn{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT};
    dbOn.descriptorBuffer = VK_TRUE;
    VkPhysicalDeviceVulkan12Features on12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &dbOn};
    on12.bufferDeviceAddress = VK_TRUE;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &on12};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = uint32_t(want.size());
    dci.ppEnabledExtensionNames = want.data();
    if (vkCreateDevice(pdev_, &dci, nullptr, &device_) != VK_SUCCESS) return refuse("device creation failed");
    vkGetDeviceQueue(device_, family_, 0, &queue_);
    vkGetPhysicalDeviceMemoryProperties(pdev_, &memProps_);

#define LOAD(var, name) var = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device_, #name))
    LOAD(getDescriptor_, vkGetDescriptorEXT);
    LOAD(setLayoutSize_, vkGetDescriptorSetLayoutSizeEXT);
    LOAD(bindingOffsetOf_, vkGetDescriptorSetLayoutBindingOffsetEXT);
    LOAD(bindDescriptorBuffers_, vkCmdBindDescriptorBuffersEXT);
    LOAD(setDescriptorOffsets_, vkCmdSetDescriptorBufferOffsetsEXT);
    LOAD(memoryFdProperties_, vkGetMemoryFdPropertiesKHR);
#undef LOAD
    if (!getDescriptor_ || !setLayoutSize_ || !bindingOffsetOf_ || !bindDescriptorBuffers_ || !setDescriptorOffsets_ ||
        !memoryFdProperties_)
      return refuse("missing extension entry points");

    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo sli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sli.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT;
    sli.bindingCount = 1;
    sli.pBindings = &b;
    if (vkCreateDescriptorSetLayout(device_, &sli, nullptr, &setLayout_) != VK_SUCCESS)
      return refuse("descriptor set layout");
    setLayoutSize_(device_, setLayout_, &setSize_);
    VkDeviceSize a = dbp.descriptorBufferOffsetAlignment ? dbp.descriptorBufferOffsetAlignment : 1;
    setSize_ = alignUp(setSize_, a);
    bindingOffsetOf_(device_, setLayout_, 0, &bindingOffset_);
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 24};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &setLayout_;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(device_, &pli, nullptr, &layout_) != VK_SUCCESS) return refuse("pipeline layout");
    VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = sizeof q10c_spv;
    smi.pCode = q10c_spv;
    VkShaderModule module;
    if (vkCreateShaderModule(device_, &smi, nullptr, &module) != VK_SUCCESS) return refuse("shader");
    VkBool32 chroma[2] = {VK_FALSE, VK_TRUE};
    VkSpecializationMapEntry entry{0, 0, sizeof(VkBool32)};
    VkSpecializationInfo spec[2] = {{1, &entry, sizeof(VkBool32), &chroma[0]}, {1, &entry, sizeof(VkBool32), &chroma[1]}};
    VkComputePipelineCreateInfo cpi[2];
    for (int i = 0; i < 2; ++i) {
      cpi[i] = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
      cpi[i].flags = VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT;
      cpi[i].stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
      cpi[i].stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
      cpi[i].stage.module = module;
      cpi[i].stage.pName = "main";
      cpi[i].stage.pSpecializationInfo = &spec[i];
      cpi[i].layout = layout_;
    }
    VkPipeline pipes[2] = {};
    VkResult r = vkCreateComputePipelines(device_, VK_NULL_HANDLE, 2, cpi, nullptr, pipes);
    vkDestroyShaderModule(device_, module, nullptr);
    luma_ = pipes[0];
    chroma_ = pipes[1];
    if (r != VK_SUCCESS) return refuse("compute pipelines");

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = family_;
    if (vkCreateCommandPool(device_, &cpci, nullptr, &pool_) != VK_SUCCESS) return refuse("command pool");
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool_,
                                     VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    if (vkAllocateCommandBuffers(device_, &cbai, &cmd_) != VK_SUCCESS) return refuse("command buffer");
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(device_, &fci, nullptr, &fence_) != VK_SUCCESS) return refuse("fence");
    return selfCheck();
  }

  // Lays out the 1920x1080 picture the decoder writes, as measured on the
  // Frame, in plain memory and reads its descriptors: the driver must agree
  // with the decoder's layout and with tp10Band.
  bool selfCheck() {
    MtQ10cFrame f{};
    f.fmt_width = 1920;
    f.fmt_height = 1088;
    f.stride = 2560;
    f.sizeimage = f.length = 4210688;
    f.width = 1920;
    f.height = 1080;
    Import im;
    if (!layoutOf(f, im.g) || im.g.uvOffset != 2805760) return refuse("Q10C layout arithmetic");
    bool good = carriers(im, -1, f.length) && descriptors(im);
    destroy(im);
    return good;
  }

  // Creates the carriers of im.g over the dmabuf `fd` (or plain memory when
  // fd < 0), checks they need the memory the decoder's layout has, binds them
  // and makes their views.
  bool carriers(Import& im, int fd, VkDeviceSize length) {
    const Geometry& g = im.g;
    uint32_t heights[2] = {g.rows, uint32_t(cdiv(g.rows, 2))};
    VkMemoryRequirements reqs[2];
    for (int i = 0; i < 2; ++i) {
      VkSubresourceLayout plane{};
      plane.rowPitch = g.stride;
      VkImageDrmFormatModifierExplicitCreateInfoEXT explicitMod{
          VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT};
      explicitMod.drmFormatModifier = kQcomCompressed;
      explicitMod.drmFormatModifierPlaneCount = 1;
      explicitMod.pPlaneLayouts = &plane;
      VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &explicitMod,
                                          VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
      VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, fd >= 0 ? (void*)&ext : (void*)&explicitMod};
      ici.imageType = VK_IMAGE_TYPE_2D;
      ici.format = kCarrier;
      ici.extent = {g.texels(), heights[i], 1};
      ici.mipLevels = ici.arrayLayers = 1;
      ici.samples = VK_SAMPLE_COUNT_1_BIT;
      ici.tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
      ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
      ici.initialLayout = fd >= 0 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_PREINITIALIZED;
      if (vkCreateImage(device_, &ici, nullptr, &im.images[i]) != VK_SUCCESS)
        return fd >= 0 ? fail("Q10C carrier image") : refuse("Q10C carrier image");
      vkGetImageMemoryRequirements(device_, im.images[i], &reqs[i]);
    }
    if (reqs[0].size != g.uvOffset || g.uvOffset + reqs[1].size > g.size || g.uvOffset % (reqs[1].alignment ? reqs[1].alignment : 1)) {
      char why[200];
      snprintf(why, sizeof why, "the GPU lays out %ux%u in %llu + %llu bytes, the decoder in %zu + %zu", g.width,
               g.height, (unsigned long long)reqs[0].size, (unsigned long long)reqs[1].size, g.uvOffset,
               g.size - g.uvOffset);
      return fd >= 0 ? fail("%s", why) : refuse(why);
    }
    uint32_t bits = reqs[0].memoryTypeBits & reqs[1].memoryTypeBits;
    if (fd < 0) {
      im.memory = allocate(length, bits, 0, false);
      if (!im.memory) return refuse("memory for the check");
    } else {
      VkMemoryFdPropertiesKHR fdp{VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
      if (memoryFdProperties_(device_, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd, &fdp) != VK_SUCCESS)
        return fail("vkGetMemoryFdPropertiesKHR");
      uint32_t usable = bits & fdp.memoryTypeBits;
      if (!usable) return fail("no memory type both takes the carriers and imports the decoder's buffer");
      int copy = fcntl(fd, F_DUPFD_CLOEXEC, 0);
      if (copy < 0) return fail("dup");
      VkImportMemoryFdInfoKHR from{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, nullptr,
                                   VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, copy};
      VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &from, length, uint32_t(__builtin_ctz(usable))};
      if (vkAllocateMemory(device_, &info, nullptr, &im.memory) != VK_SUCCESS) {
        ::close(copy);  // a failed import leaves the descriptor with the caller
        return fail("importing the decoder's buffer");
      }
    }
    VkDeviceSize offsets[2] = {0, g.uvOffset};
    for (int i = 0; i < 2; ++i) {
      if (vkBindImageMemory(device_, im.images[i], im.memory, offsets[i]) != VK_SUCCESS)
        return fd >= 0 ? fail("binding a carrier") : refuse("binding a carrier");
      VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      vci.image = im.images[i];
      vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
      vci.format = kCarrier;
      vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      if (vkCreateImageView(device_, &vci, nullptr, &im.views[i]) != VK_SUCCESS)
        return fd >= 0 ? fail("carrier view") : refuse("carrier view");
    }
    return true;
  }

  // The band list and a descriptor buffer with each band's TP10 descriptor.
  bool descriptors(Import& im) {
    const Geometry& g = im.g;
    im.bands.clear();
    VkDeviceSize at = 0;
    for (auto [r0, n] : bandsOf(g.width, g.height)) {
      im.bands.push_back({false, r0, n, at});
      at += setSize_;
    }
    for (auto [r0, n] : bandsOf(g.chromaWidth() * 2, g.chromaHeight())) {
      im.bands.push_back({true, r0, n, at});
      at += setSize_;
    }
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = at;
    bci.usage = VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    if (vkCreateBuffer(device_, &bci, nullptr, &im.descriptors) != VK_SUCCESS) return fail("descriptor buffer");
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device_, im.descriptors, &req);
    im.descriptorMemory = allocate(req.size, req.memoryTypeBits, 0, true);
    if (!im.descriptorMemory || vkBindBufferMemory(device_, im.descriptors, im.descriptorMemory, 0) != VK_SUCCESS)
      return fail("descriptor memory");
    VkBufferDeviceAddressInfo bai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, im.descriptors};
    im.descriptorAddress = vkGetBufferDeviceAddress(device_, &bai);
    uint8_t* map = nullptr;
    if (vkMapMemory(device_, im.descriptorMemory, 0, at, 0, reinterpret_cast<void**>(&map)) != VK_SUCCESS)
      return fail("mapping descriptors");
    bool good = true;
    for (const Band& b : im.bands) {
      int i = b.chroma ? 1 : 0;
      uint32_t carrier[tex::kWords] = {}, d[tex::kWords];
      VkDescriptorImageInfo info{VK_NULL_HANDLE, im.views[i], VK_IMAGE_LAYOUT_GENERAL};
      VkDescriptorGetInfoEXT get{VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT};
      get.type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      get.data.pSampledImage = &info;
      getDescriptor_(device_, &get, sampledSize_, carrier);
      uint32_t carrierRows = b.chroma ? uint32_t(cdiv(g.rows, 2)) : g.rows;
      if (!tp10Band(carrier, g.texels(), carrierRows, b.chroma ? tex::kFmtTp10Uv : tex::kFmtTp10Y,
                    b.chroma ? g.chromaWidth() : g.width, b.row0, b.rows, g.stride, d)) {
        char words[200];
        int k = 0;
        for (int w = 0; w < 11; ++w) k += snprintf(words + k, sizeof words - k, "%08x ", carrier[w]);
        say("unexpected descriptor for a compressed 32-bit image: %s", words);
        good = false;
        break;
      }
      memcpy(map + b.offset + bindingOffset_, d, sizeof d);
    }
    vkUnmapMemory(device_, im.descriptorMemory);
    if (!good) {
      disabled_ = true;
      return false;
    }
    return true;
  }

  bool importBuffer(const MtQ10cFrame& f, Import& im) {
    v4l2_exportbuffer e{};
    e.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    e.index = f.index;
    e.plane = 0;
    e.flags = O_RDONLY | O_CLOEXEC;
    if (ioctl(f.v4l2_fd, VIDIOC_EXPBUF, &e)) return fail("VIDIOC_EXPBUF on buffer %u: %s", f.index, strerror(errno));
    bool good = carriers(im, e.fd, f.length) && descriptors(im);
    ::close(e.fd);  // Vulkan holds its own copy
    return good;
  }

  void destroy(Import& im) {
    for (auto& v : im.views) vkDestroyImageView(device_, v, nullptr), v = VK_NULL_HANDLE;
    for (auto& i : im.images) vkDestroyImage(device_, i, nullptr), i = VK_NULL_HANDLE;
    vkDestroyBuffer(device_, im.descriptors, nullptr);
    vkFreeMemory(device_, im.descriptorMemory, nullptr);
    vkFreeMemory(device_, im.memory, nullptr);
    im.descriptors = VK_NULL_HANDLE;
    im.descriptorMemory = im.memory = VK_NULL_HANDLE;
  }

  // A free output buffer of `size` bytes. Free ones of other sizes go first.
  Slot* acquire(size_t size) {
    std::lock_guard<std::mutex> lock(poolMutex_);
    for (auto& s : slots_)
      if (!s->busy && s->size == size) {
        s->busy = true;
        return s.get();
      }
    for (auto it = slots_.begin(); it != slots_.end();) {
      if (!(*it)->busy && (*it)->size != size) {
        freeSlot(**it);
        it = slots_.erase(it);
      } else {
        ++it;
      }
    }
    if (slots_.size() >= 32) {
      fail("all %zu output buffers in use", slots_.size());
      return nullptr;
    }
    auto s = std::make_unique<Slot>();
    s->size = size;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkMemoryRequirements req;
    if (vkCreateBuffer(device_, &bci, nullptr, &s->buffer) == VK_SUCCESS) {
      vkGetBufferMemoryRequirements(device_, s->buffer, &req);
      // Cached: the CPU reads every sample when mpv uploads the picture.
      s->memory = allocate(req.size, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_CACHED_BIT, true);
    }
    if (!s->memory || vkBindBufferMemory(device_, s->buffer, s->memory, 0) != VK_SUCCESS ||
        vkMapMemory(device_, s->memory, 0, size, 0, reinterpret_cast<void**>(&s->map)) != VK_SUCCESS) {
      freeSlot(*s);
      fail("no memory for a %zu-byte picture", size);
      return nullptr;
    }
    VkBufferDeviceAddressInfo bai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, s->buffer};
    s->address = vkGetBufferDeviceAddress(device_, &bai);
    s->busy = true;
    slots_.push_back(std::move(s));
    return slots_.back().get();
  }

  void freeSlot(Slot& s) {
    vkDestroyBuffer(device_, s.buffer, nullptr);
    vkFreeMemory(device_, s.memory, nullptr);  // unmaps
  }

  void barrier(VkImage image, uint32_t from, uint32_t to, VkAccessFlags srcAccess, VkAccessFlags dstAccess,
               VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    // The decoder left the compressed data as it is read in GENERAL.
    b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = from;
    b.dstQueueFamilyIndex = to;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd_, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
  }

  bool run(const Import& im, const Slot& out, size_t pitch, size_t uvAt) {
    const Geometry& g = im.g;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(cmd_, 0);
    vkBeginCommandBuffer(cmd_, &begin);
    // From the decoder, then back to it once read.
    for (VkImage i : im.images)
      barrier(i, foreign_, family_, 0, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    VkDescriptorBufferBindingInfoEXT bind{VK_STRUCTURE_TYPE_DESCRIPTOR_BUFFER_BINDING_INFO_EXT};
    bind.address = im.descriptorAddress;
    bind.usage = VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT;
    bindDescriptorBuffers_(cmd_, 1, &bind);
    struct {
      VkDeviceAddress dst;
      uint32_t pitch, words, rows, width;
    } pc;
    static_assert(sizeof pc == 24);
    uint32_t zero = 0;
    for (const Band& b : im.bands) {
      uint32_t width = b.chroma ? g.chromaWidth() : g.width;
      vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, b.chroma ? chroma_ : luma_);
      setDescriptorOffsets_(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &zero, &b.offset);
      pc.dst = out.address + (b.chroma ? uvAt : 0) + b.row0 * pitch;
      pc.pitch = uint32_t(pitch / 4);
      pc.words = b.chroma ? width : (width + 1) / 2;
      pc.rows = b.rows;
      pc.width = width;
      vkCmdPushConstants(cmd_, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
      vkCmdDispatch(cmd_, (pc.words + 7) / 8, (pc.rows + 7) / 8, 1);
    }
    for (VkImage i : im.images)
      barrier(i, family_, foreign_, VK_ACCESS_SHADER_READ_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
              VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                         nullptr, 0, nullptr);
    if (vkEndCommandBuffer(cmd_) != VK_SUCCESS) return fail("recording the conversion");
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    VkResult r = vkQueueSubmit(queue_, 1, &si, fence_);
    if (r != VK_SUCCESS) return fail("submit: VkResult %d", int(r));
    r = vkWaitForFences(device_, 1, &fence_, VK_TRUE, 2000000000ull);
    if (r != VK_SUCCESS) return fail("waiting for the conversion: VkResult %d", int(r));
    vkResetFences(device_, 1, &fence_);
    return true;
  }

  // A cheap look at a converted picture: neighbouring samples of a real
  // picture are close, while a misread compressed buffer comes out as noise
  // (mean step between neighbours near a third of the range).
  static bool looksLikePicture(const uint8_t* p, size_t pitch, size_t uvAt, const Geometry& g) {
    // Chroma compares U with U and V with V.
    auto meanStep = [&](const uint8_t* plane, uint32_t rows, uint32_t samples, uint32_t step) {
      uint64_t sum = 0, n = 0;
      for (uint32_t k = 0; k < 16; ++k) {
        const uint16_t* row = reinterpret_cast<const uint16_t*>(plane + size_t(rows - 1) * k / 15 * pitch);
        for (uint32_t x = 0; x + step < samples; x += 3) {
          int a = row[x] >> 6, b = row[x + step] >> 6;
          sum += a > b ? a - b : b - a;
          ++n;
        }
      }
      return n ? double(sum) / n : 0.0;
    };
    double y = meanStep(p, g.height, g.width, 1);
    double uv = meanStep(p + uvAt, g.chromaHeight(), g.chromaWidth() * 2, 2);
    return y < 120 && uv < 120;
  }

  void teardown() {
    if (device_) {
      vkDeviceWaitIdle(device_);
      vkDestroyFence(device_, fence_, nullptr);
      vkDestroyCommandPool(device_, pool_, nullptr);
      vkDestroyPipeline(device_, luma_, nullptr);
      vkDestroyPipeline(device_, chroma_, nullptr);
      vkDestroyPipelineLayout(device_, layout_, nullptr);
      vkDestroyDescriptorSetLayout(device_, setLayout_, nullptr);
      vkDestroyDevice(device_, nullptr);
      device_ = VK_NULL_HANDLE;
    }
    if (instance_) vkDestroyInstance(instance_, nullptr);
    instance_ = VK_NULL_HANDLE;
  }
};

// Never destroyed: frames may give buffers back after their decoder closed.
Converter& converter() {
  static Converter* c = new Converter;
  return *c;
}

int apiAvailable() { return converter().available() ? 1 : 0; }
void* apiOpen() { return converter().open(); }
int apiConvert(void* s, MtQ10cFrame* f) { return converter().convert(static_cast<Session*>(s), f); }
void apiRelease(void* b) { converter().release(b); }
void apiClose(void* s) { converter().close(static_cast<Session*>(s)); }

const MtQ10cApi kApi = {MT_Q10C_API_VERSION, apiAvailable, apiOpen, apiConvert, apiRelease, apiClose};

}  // namespace

extern "C" __attribute__((visibility("default"))) const MtQ10cApi* mt_q10c_api(void) { return &kApi; }
