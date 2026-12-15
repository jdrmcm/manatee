#include "video/still_maker.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
#include <libavutil/stereo3d.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>

namespace mt {

namespace {

constexpr int kMaxWidth = 640, kMaxHeight = 480;
// The work for one still is bounded: in time (per try), in packets and in
// bytes read.
constexpr double kTrySeconds = 6;
constexpr int kMaxPackets = 20000;
constexpr int64_t kMaxBytes = 192ll << 20;
// Keyframes tried one by one before decoding everything in order.
constexpr int kMaxKeyframes = 3;
// Larger than any video for a headset (12288x6144), so that a broken file
// cannot ask for all of the memory.
constexpr int64_t kMaxPixels = 100'000'000;
// Nits of SDR white in HDR video (BT.2408).
constexpr float kSdrWhite = 203;

using Clock = std::chrono::steady_clock;

struct Interrupt {
  const std::atomic<bool>* cancel;
  Clock::time_point deadline;
  bool stop() const { return cancel->load() || Clock::now() > deadline; }
  static int check(void* p) { return static_cast<Interrupt*>(p)->stop() ? 1 : 0; }
};

struct CloseInput {
  void operator()(AVFormatContext* f) const { avformat_close_input(&f); }
};
struct FreeCodec {
  void operator()(AVCodecContext* c) const { avcodec_free_context(&c); }
};
struct FreeFrame {
  void operator()(AVFrame* f) const { av_frame_free(&f); }
};
struct FreePacket {
  void operator()(AVPacket* p) const { av_packet_free(&p); }
};
struct FreeSws {
  void operator()(SwsContext* s) const { sws_freeContext(s); }
};
using Frame = std::unique_ptr<AVFrame, FreeFrame>;

// Only decoders that run on the CPU. The Steam Frame's hardware decoder
// (the *_v4l2m2m ones) is fragile and the player may need it at any moment,
// so a still must never open it. FFmpeg's own decoders have no wrapper
// name; of the wrapped ones only those named here are let in, so a new
// hardware wrapper stays out too.
bool software(const AVCodec* c) {
  if (c->capabilities & (AV_CODEC_CAP_HARDWARE | AV_CODEC_CAP_HYBRID | AV_CODEC_CAP_EXPERIMENTAL)) return false;
  if (c->type != AVMEDIA_TYPE_VIDEO) return true;
  // FFmpeg's own AV1 decoder only drives hardware.
  if (!c->wrapper_name) return c->id != AV_CODEC_ID_AV1;
  for (const char* ok : {"libdav1d", "libvpx", "libaom"})
    if (std::strcmp(c->wrapper_name, ok) == 0) return true;
  return false;
}

const AVCodec* findDecoder(AVCodecID id) {
  void* it = nullptr;
  while (const AVCodec* c = av_codec_iterate(&it))
    if (av_codec_is_decoder(c) && c->id == id && software(c)) return c;
  return nullptr;
}

// The names of every decoder let in, for FFmpeg's own check: looking for
// the streams opens decoders too, and those must be software as well.
const std::string& whitelist() {
  static const std::string& list = *new std::string([] {
    std::string s;
    void* it = nullptr;
    while (const AVCodec* c = av_codec_iterate(&it))
      if (av_codec_is_decoder(c) && software(c)) s += (s.empty() ? "" : ",") + std::string(c->name);
    return s;
  }());
  return list;
}

// A software pixel format, whatever hardware ones the decoder offers.
AVPixelFormat softwareFormat(AVCodecContext*, const AVPixelFormat* f) {
  for (; *f != AV_PIX_FMT_NONE; ++f) {
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*f);
    if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *f;
  }
  return AV_PIX_FMT_NONE;
}

const void* sideData(const AVStream* st, AVPacketSideDataType type, size_t size) {
  const AVCodecParameters* par = st->codecpar;
  const AVPacketSideData* d = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, type);
  return d && d->size >= size ? d->data : nullptr;
}

// The file's 3D mark in mpv's words, as the layout code takes it.
std::string stereoMode(const AVStream* st) {
  auto* s = static_cast<const AVStereo3D*>(sideData(st, AV_PKT_DATA_STEREO3D, sizeof(AVStereo3D)));
  if (!s) return {};
  bool rightFirst = s->flags & AV_STEREO3D_FLAG_INVERT;
  if (s->type == AV_STEREO3D_SIDEBYSIDE) return rightFirst ? "sbs2r" : "sbs2l";
  if (s->type == AV_STEREO3D_TOPBOTTOM) return rightFirst ? "ab2r" : "ab2l";
  return {};
}

// How the picture must be turned: x' = a x + c y, y' = b x + d y, each -1,
// 0 or 1. Anything but quarter turns and mirrors is left as it is.
struct Turn {
  int a = 1, b = 0, c = 0, d = 1;
  bool none() const { return a == 1 && d == 1; }
  bool sideways() const { return a == 0; }
};

Turn turnOf(const AVStream* st) {
  auto* m = static_cast<const int32_t*>(sideData(st, AV_PKT_DATA_DISPLAYMATRIX, 9 * sizeof(int32_t)));
  if (!m) return {};
  auto unit = [](int32_t v) { return v > 0x8000 ? 1 : v < -0x8000 ? -1 : 0; };
  Turn t{unit(m[0]), unit(m[1]), unit(m[3]), unit(m[4])};
  bool straight = t.a && t.d && !t.b && !t.c, sideways = !t.a && !t.d && t.b && t.c;
  return straight || sideways ? t : Turn{};
}

void turnPicture(VideoStill& s, const Turn& t) {
  if (t.none()) return;
  int w = t.sideways() ? s.height : s.width, h = t.sideways() ? s.width : s.height;
  std::vector<uint8_t> out(size_t(w) * h * 3);
  for (int y = 0; y < s.height; ++y)
    for (int x = 0; x < s.width; ++x) {
      int nx = t.a * x + t.c * y, ny = t.b * x + t.d * y;
      if (t.a + t.c < 0) nx += w - 1;
      if (t.b + t.d < 0) ny += h - 1;
      std::memcpy(&out[(size_t(ny) * w + nx) * 3], &s.rgb[(size_t(y) * s.width + x) * 3], 3);
    }
  s.rgb = std::move(out);
  s.width = w;
  s.height = h;
}

// ---------------------------------------------------------------- color

float pqToNits(float e) {
  float p = std::pow(e, 1 / 78.84375f);
  return 10000 * std::pow(std::max(p - 0.8359375f, 0.f) / (18.8515625f - 18.6875f * p), 1 / 0.1593017578125f);
}

float hlgToScene(float e) {
  return e <= 0.5f ? e * e / 3 : (std::exp((e - 0.55991073f) / 0.17883277f) + 0.28466892f) / 12;
}

float toSrgb(float x) { return x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f; }

// 16-bit BT.2020 pixels to 8-bit sRGB: to linear light, brightness down to
// what SDR shows, BT.2020 to BT.709 colors. Simple, and close to the
// player's picture rather than the same.
void wideToSrgb(const std::vector<uint16_t>& in, AVColorTransferCharacteristic trc, std::vector<uint8_t>& out) {
  bool pq = trc == AVCOL_TRC_SMPTE2084, hlg = trc == AVCOL_TRC_ARIB_STD_B67;
  constexpr int kSteps = 4096;
  std::vector<float> linear(kSteps);
  for (int i = 0; i < kSteps; ++i) {
    float e = float(i) / (kSteps - 1);
    linear[size_t(i)] = pq ? pqToNits(e) / kSdrWhite : hlg ? hlgToScene(e) : std::pow(e, 2.4f);
  }
  std::array<uint8_t, kSteps> srgb;
  for (int i = 0; i < kSteps; ++i) srgb[size_t(i)] = uint8_t(std::lround(255 * toSrgb(float(i) / (kSteps - 1))));

  size_t n = in.size() / 3;
  std::vector<float> light(in.size());
  std::vector<float> brightest(n);
  for (size_t i = 0; i < n; ++i) {
    float* p = &light[i * 3];
    for (int k = 0; k < 3; ++k) p[k] = linear[in[i * 3 + k] >> 4];
    if (hlg) {
      // The system gamma of a 1000 nit screen.
      float y = 0.2627f * p[0] + 0.678f * p[1] + 0.0593f * p[2];
      float g = 1000 / kSdrWhite * std::pow(std::max(y, 1e-6f), 0.2f);
      for (int k = 0; k < 3; ++k) p[k] *= g;
    }
    brightest[i] = std::max({p[0], p[1], p[2]});
  }
  // The picture's own peak, less a few stray pixels.
  float peak = 1;
  if ((pq || hlg) && n) {
    std::vector<float> order = brightest;
    size_t at = n - 1 - n / 1000;
    std::nth_element(order.begin(), order.begin() + long(at), order.end());
    peak = order[at];
  }
  out.resize(in.size());
  for (size_t i = 0; i < n; ++i) {
    const float* p = &light[i * 3];
    float k = brightest[i] > 0 ? toneMap(brightest[i], peak) / brightest[i] : 1;
    float r = p[0] * k, g = p[1] * k, b = p[2] * k;
    float o[3] = {1.6605f * r - 0.5876f * g - 0.0728f * b, -0.1246f * r + 1.1329f * g - 0.0083f * b,
                  -0.0182f * r - 0.1006f * g + 1.1187f * b};
    // Dark steps in linear light are coarse for a table of this size.
    for (int c = 0; c < 3; ++c)
      out[i * 3 + c] = o[c] < 0.05f ? uint8_t(std::lround(255 * toSrgb(std::max(o[c], 0.f))))
                                    : srgb[size_t(std::min(o[c], 1.f) * (kSteps - 1) + 0.5f)];
  }
}

int matrixFor(const AVFrame* f) {
  switch (f->colorspace) {
    case AVCOL_SPC_BT709: return SWS_CS_ITU709;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: return SWS_CS_BT2020;
    case AVCOL_SPC_SMPTE240M: return SWS_CS_SMPTE240M;
    case AVCOL_SPC_FCC: return SWS_CS_FCC;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: return SWS_CS_ITU601;
    // No mark: HD is BT.709, as players take it.
    default: return f->width >= 1280 || f->height > 576 ? SWS_CS_ITU709 : SWS_CS_ITU601;
  }
}

// Crops, scales and converts the decoded picture into `out`.
bool convert(AVFrame* f, const StillShape& shape, VideoStill& out) {
  f->crop_left = size_t(shape.crop.x);
  f->crop_top = size_t(shape.crop.y);
  f->crop_right = size_t(f->width - shape.crop.x - shape.crop.w);
  f->crop_bottom = size_t(f->height - shape.crop.y - shape.crop.h);
  if (av_frame_apply_cropping(f, AV_FRAME_CROP_UNALIGNED) < 0) return false;

  bool hdr = f->color_trc == AVCOL_TRC_SMPTE2084 || f->color_trc == AVCOL_TRC_ARIB_STD_B67;
  bool wide = hdr || f->color_primaries == AVCOL_PRI_BT2020;
  AVPixelFormat to = wide ? AV_PIX_FMT_RGB48 : AV_PIX_FMT_RGB24;
  std::unique_ptr<SwsContext, FreeSws> sws(sws_getContext(f->width, f->height, AVPixelFormat(f->format), shape.width,
                                                          shape.height, to, SWS_AREA | SWS_ACCURATE_RND, nullptr,
                                                          nullptr, nullptr));
  if (!sws) return false;
  int* ignored = nullptr;
  int srcRange = 0, dstRange = 0, brightness = 0, contrast = 0, saturation = 0;
  if (sws_getColorspaceDetails(sws.get(), &ignored, &srcRange, &ignored, &dstRange, &brightness, &contrast,
                               &saturation) >= 0) {
    if (f->color_range != AVCOL_RANGE_UNSPECIFIED) srcRange = f->color_range == AVCOL_RANGE_JPEG;
    sws_setColorspaceDetails(sws.get(), sws_getCoefficients(matrixFor(f)), srcRange,
                             sws_getCoefficients(SWS_CS_DEFAULT), 1, brightness, contrast, saturation);
  }
  size_t values = size_t(shape.width) * shape.height * 3;
  std::vector<uint16_t> deep(wide ? values : 0);
  out.rgb.assign(values, 0);
  uint8_t* planes[4] = {wide ? reinterpret_cast<uint8_t*>(deep.data()) : out.rgb.data()};
  int strides[4] = {shape.width * 3 * (wide ? 2 : 1)};
  if (sws_scale(sws.get(), f->data, f->linesize, 0, f->height, planes, strides) <= 0) return false;
  if (wide) wideToSrgb(deep, f->color_trc, out.rgb);
  out.width = shape.width;
  out.height = shape.height;
  return true;
}

// ---------------------------------------------------------------- file

// The video stream a player would show: the default one, else the first.
// Cover art kept as a video stream does not count.
AVStream* videoStream(AVFormatContext* fmt) {
  AVStream* first = nullptr;
  for (unsigned i = 0; i < fmt->nb_streams; ++i) {
    AVStream* st = fmt->streams[i];
    if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO) continue;
    if (st->disposition & (AV_DISPOSITION_ATTACHED_PIC | AV_DISPOSITION_TIMED_THUMBNAILS)) continue;
    if (st->disposition & AV_DISPOSITION_DEFAULT) return st;
    if (!first) first = st;
  }
  return first;
}

// The first picture from here on. Each keyframe is decoded alone, then the
// decoder drained, so nothing after it is read or decoded. Files whose
// keyframes give nothing that way are decoded in order.
Frame firstPicture(AVFormatContext* fmt, AVStream* st, AVCodecContext* dec, const Interrupt& stop) {
  std::unique_ptr<AVPacket, FreePacket> pkt(av_packet_alloc());
  Frame frame(av_frame_alloc());
  int64_t bytes = 0;
  int keys = 0;
  auto receive = [&] { return avcodec_receive_frame(dec, frame.get()) >= 0 && frame->width > 0 && frame->data[0]; };
  for (int n = 0; n < kMaxPackets && bytes < kMaxBytes; ++n) {
    if (stop.stop()) return nullptr;
    if (av_read_frame(fmt, pkt.get()) < 0) break;
    bytes += pkt->size;
    bool ours = pkt->stream_index == st->index, key = pkt->flags & AV_PKT_FLAG_KEY;
    bool alone = keys < kMaxKeyframes;
    if (ours && (key || !alone)) {
      avcodec_send_packet(dec, pkt.get());
      if (alone) avcodec_send_packet(dec, nullptr);
      if (receive()) return frame;
      if (alone) {
        ++keys;
        avcodec_flush_buffers(dec);
      }
    }
    av_packet_unref(pkt.get());
  }
  // The end of the file: what the decoder still holds.
  if (stop.stop()) return nullptr;
  avcodec_send_packet(dec, nullptr);
  return receive() ? std::move(frame) : nullptr;
}

// `middle` false takes the first picture of the file.
bool tryStill(const std::string& path, const std::string& choice, const std::atomic<bool>& cancel, bool middle,
              VideoStill& out, std::string& error) {
  Interrupt stop{&cancel, Clock::now() + std::chrono::microseconds(int64_t(kTrySeconds * 1e6))};
  AVFormatContext* raw = avformat_alloc_context();
  if (!raw) return false;
  raw->interrupt_callback = {Interrupt::check, &stop};
  raw->max_analyze_duration = 2 * AV_TIME_BASE;
  AVDictionary* opts = nullptr;
  // A playlist named as a video must not reach the network.
  av_dict_set(&opts, "protocol_whitelist", "file", 0);
  av_dict_set(&opts, "codec_whitelist", whitelist().c_str(), 0);
  int rc = avformat_open_input(&raw, ("file:" + path).c_str(), nullptr, &opts);
  av_dict_free(&opts);
  if (rc < 0) {  // raw is freed
    error = "does not open";
    return false;
  }
  std::unique_ptr<AVFormatContext, CloseInput> fmt(raw);
  if (avformat_find_stream_info(fmt.get(), nullptr) < 0 || stop.stop()) {
    error = "no streams found";
    return false;
  }
  AVStream* st = videoStream(fmt.get());
  if (fmt->duration > 0) out.duration = double(fmt->duration) / AV_TIME_BASE;
  else if (st && st->duration > 0) out.duration = double(st->duration) * av_q2d(st->time_base);
  if (!st) {
    error = "no video stream";
    return false;
  }
  Turn turn = turnOf(st);
  out.videoWidth = turn.sideways() ? st->codecpar->height : st->codecpar->width;
  out.videoHeight = turn.sideways() ? st->codecpar->width : st->codecpar->height;
  for (unsigned i = 0; i < fmt->nb_streams; ++i)
    if (fmt->streams[i] != st) fmt->streams[i]->discard = AVDISCARD_ALL;

  const AVCodec* codec = findDecoder(st->codecpar->codec_id);
  std::unique_ptr<AVCodecContext, FreeCodec> dec(codec ? avcodec_alloc_context3(codec) : nullptr);
  if (!dec || avcodec_parameters_to_context(dec.get(), st->codecpar) < 0) {
    error = "no software decoder";
    return false;
  }
  dec->pkt_timebase = st->time_base;
  dec->get_format = softwareFormat;
  dec->max_pixels = kMaxPixels;
  // One picture: threads within it help, threads across pictures do not.
  dec->thread_count = 2;
  dec->thread_type = FF_THREAD_SLICE;
  AVDictionary* decOpts = nullptr;
  av_dict_set(&decOpts, "codec_whitelist", whitelist().c_str(), 0);
  rc = avcodec_open2(dec.get(), codec, &decOpts);
  av_dict_free(&decOpts);
  if (rc < 0) {
    error = "the decoder does not open";
    return false;
  }

  if (double t = middle ? stillTime(out.duration) : 0; t > 0) {
    int64_t at = int64_t(t * AV_TIME_BASE) + (fmt->start_time != AV_NOPTS_VALUE ? fmt->start_time : 0);
    at = av_rescale_q(at, AV_TIME_BASE_Q, st->time_base);
    if (av_seek_frame(fmt.get(), st->index, at, AVSEEK_FLAG_BACKWARD) < 0) {
      error = "does not seek";
      return false;
    }
  }
  Frame frame = firstPicture(fmt.get(), st, dec.get(), stop);
  if (!frame) {
    error = stop.stop() ? "stopped or took too long" : "no picture decoded";
    return false;
  }
  // What the picture leaves out about its colors, the file may say.
  const AVCodecParameters* par = st->codecpar;
  if (frame->color_trc == AVCOL_TRC_UNSPECIFIED) frame->color_trc = par->color_trc;
  if (frame->color_primaries == AVCOL_PRI_UNSPECIFIED) frame->color_primaries = par->color_primaries;
  if (frame->colorspace == AVCOL_SPC_UNSPECIFIED) frame->colorspace = par->color_space;
  if (frame->color_range == AVCOL_RANGE_UNSPECIFIED) frame->color_range = par->color_range;
  AVRational sar = av_guess_sample_aspect_ratio(fmt.get(), st, frame.get());
  double pixel = sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1;
  VideoLayout layout =
      resolveLayout(choice, stereoMode(st), path, float(frame->width * pixel / frame->height)).layout;
  bool side = turn.sideways();
  StillShape shape = stillShape(layout, frame->width, frame->height, pixel, side ? kMaxHeight : kMaxWidth,
                                side ? kMaxWidth : kMaxHeight);
  if (!convert(frame.get(), shape, out)) {
    error = "the picture does not convert";
    return false;
  }
  turnPicture(out, turn);
  return true;
}

}  // namespace

double stillTime(double duration) { return duration > 0 && std::isfinite(duration) ? duration / 2 : 0; }

StillShape stillShape(const VideoLayout& l, int w, int h, double sar, int maxW, int maxH) {
  StillShape s;
  s.crop = eyePixels(l, 0, w, h);
  s.crop.y = h - s.crop.y - s.crop.h;  // eyePixels counts from the bottom
  double aspect = eyeAspect(l, float(w * (sar > 0 ? sar : 1) / std::max(1, h)));
  aspect = std::clamp(aspect, 0.05, 20.0);
  double tw = std::max(double(s.crop.w), s.crop.h * aspect);
  double k = std::min({1.0, maxW / tw, maxH / (tw / aspect)});
  s.width = std::max(8, int(std::lround(tw * k)));
  s.height = std::max(8, int(std::lround(tw / aspect * k)));
  return s;
}

float toneMap(float x, float peak) {
  constexpr float knee = 0.5f;
  if (peak <= 1 || x <= knee) return std::min(x, 1.f);
  // A curve of the form (x + a) / (x + b): meets the straight part with the same slope.
  float a = -knee * knee * (peak - 1) / (knee * knee - 2 * knee + peak);
  float b = (knee * knee - 2 * knee * peak + peak) / (peak - 1);
  return std::min(1.f, (b * b + 2 * b * knee + knee * knee) / (b - a) * (x + a) / (x + b));
}

const std::vector<std::string>& stillDecoders() {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> v;
    void* it = nullptr;
    while (const AVCodec* c = av_codec_iterate(&it))
      if (av_codec_is_decoder(c) && c->type == AVMEDIA_TYPE_VIDEO && software(c)) v.push_back(c->name);
    return v;
  }();
  return names;
}

bool makeStill(const std::string& path, const std::string& layout, const std::atomic<bool>& cancel, VideoStill& out,
               std::string& error) {
  out = {};
  error.clear();
  if (tryStill(path, layout, cancel, true, out, error)) return true;
  // No picture from the middle (no index, cut short, broken there): the
  // start, with the file opened afresh.
  if (cancel || stillTime(out.duration) <= 0 || out.videoWidth <= 0) return false;
  return tryStill(path, layout, cancel, false, out, error);
}

}  // namespace mt
