#include "scene/environments.h"

#include <turbojpeg.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "core/log.h"

namespace mt {

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxInfoBytes = 64 * 1024;
constexpr size_t kMaxText = 120;

bool readFile(const fs::path& p, std::string& out, size_t limit) {
  std::error_code ec;
  if (!fs::is_regular_file(p, ec)) return false;
  auto size = fs::file_size(p, ec);
  if (ec || size > limit) return false;
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

// Printable text only, cut to a sane length.
std::string cleanText(const std::string& s) {
  std::string out;
  bool cut = false;
  for (unsigned char c : s) {
    if (c < 0x20 || c == 0x7F) continue;
    if (out.size() >= kMaxText) {
      cut = true;
      break;
    }
    out += char(c);
  }
  // Cut short: do not leave half a UTF-8 character at the end.
  if (cut) {
    size_t i = out.size();
    while (i > 0 && (static_cast<unsigned char>(out[i - 1]) & 0xC0) == 0x80) --i;
    if (i > 0 && (static_cast<unsigned char>(out[i - 1]) & 0x80)) out.resize(i - 1);
  }
  return out;
}

}  // namespace

void parseEnvironmentInfo(const std::string& text, EnvironmentInfo& out) {
  nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
  if (!j.is_object()) return;
  auto str = [&](const char* k, std::string& field) {
    auto it = j.find(k);
    if (it != j.end() && it->is_string()) {
      std::string s = cleanText(it->get<std::string>());
      if (!s.empty()) field = s;
    }
  };
  auto num = [&](const char* k, float lo, float hi, float& field) {
    auto it = j.find(k);
    if (it == j.end() || !it->is_number()) return false;
    double v = it->get<double>();
    if (!std::isfinite(v)) return false;
    field = float(std::clamp(v, double(lo), double(hi)));
    return true;
  };
  str("name", out.name);
  str("author", out.author);
  str("source", out.source);
  str("license", out.license);
  num("dim", 0.2f, 1.0f, out.dim);
  float deg = 0;
  if (num("yaw", -360, 360, deg)) out.yaw = deg * 3.14159265f / 180.f;
  float order = float(out.order);
  if (num("order", 0, 100000, order)) out.order = int(order);
}

bool readEnvironment(const std::string& dir, bool bundled, EnvironmentInfo& out) {
  fs::path d(dir);
  std::error_code ec;
  fs::path pano = d / "panorama.jpg";
  if (!fs::is_regular_file(pano, ec)) return false;
  auto size = fs::file_size(pano, ec);
  if (ec || size < 4 || (long long)size > kMaxPanoramaBytes) return false;
  {
    std::ifstream f(pano, std::ios::binary);
    unsigned char magic[3] = {};
    if (!f.read(reinterpret_cast<char*>(magic), 3) || magic[0] != 0xFF || magic[1] != 0xD8 || magic[2] != 0xFF)
      return false;
  }
  EnvironmentInfo e;
  e.id = d.filename().string();
  if (e.id.empty() || e.id == kVoidEnvironment) return false;
  e.name = cleanText(e.id);
  e.dir = d.string();
  e.panorama = pano.string();
  e.bundled = bundled;
  if (fs::is_regular_file(d / "thumb.jpg", ec)) e.thumb = (d / "thumb.jpg").string();
  std::string info;
  if (readFile(d / "info.json", info, kMaxInfoBytes)) parseEnvironmentInfo(info, e);
  out = std::move(e);
  return true;
}

std::vector<EnvironmentInfo> listEnvironments(const std::string& bundledDir, const std::string& userDir) {
  std::vector<EnvironmentInfo> bundled, user;
  auto scan = [](const std::string& root, bool isBundled, std::vector<EnvironmentInfo>& into) {
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return;
    for (auto it = fs::directory_iterator(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
      if (!it->is_directory(ec)) continue;
      EnvironmentInfo e;
      if (readEnvironment(it->path().string(), isBundled, e)) into.push_back(std::move(e));
      if (into.size() >= 200) break;  // a folder of thousands is a mistake
    }
  };
  scan(bundledDir, true, bundled);
  scan(userDir, false, user);
  for (auto& u : user)
    std::erase_if(bundled, [&](const EnvironmentInfo& b) { return b.id == u.id; });
  std::sort(bundled.begin(), bundled.end(), [](const EnvironmentInfo& a, const EnvironmentInfo& b) {
    return a.order != b.order ? a.order < b.order : a.id < b.id;
  });
  auto lower = [](std::string t) {
    for (char& c : t) c = char(std::tolower(static_cast<unsigned char>(c)));
    return t;
  };
  std::sort(user.begin(), user.end(), [&](const EnvironmentInfo& a, const EnvironmentInfo& b) {
    std::string la = lower(a.name), lb = lower(b.name);
    return la != lb ? la < lb : a.id < b.id;
  });
  std::vector<EnvironmentInfo> out;
  EnvironmentInfo v;
  v.id = kVoidEnvironment;
  v.name = "Void";
  v.dim = 0;
  out.push_back(v);
  for (auto& e : bundled) out.push_back(std::move(e));
  for (auto& e : user) out.push_back(std::move(e));
  return out;
}

const EnvironmentInfo& findEnvironment(const std::vector<EnvironmentInfo>& list, const std::string& id) {
  for (auto& e : list)
    if (e.id == id) return e;
  static const EnvironmentInfo voidEnv = [] {
    EnvironmentInfo v;
    v.id = kVoidEnvironment;
    v.name = "Void";
    v.dim = 0;
    return v;
  }();
  return list.empty() || !list.front().isVoid() ? voidEnv : list.front();
}

bool makeEnvironmentThumb(const std::string& panorama, const std::string& outPath) {
  std::string bytes;
  if (!readFile(panorama, bytes, size_t(kMaxPanoramaBytes))) return false;
  tjhandle h = tjInitDecompress();
  if (!h) return false;
  int w = 0, hh = 0, sub = 0, cs = 0;
  bool ok = tjDecompressHeader3(h, reinterpret_cast<const unsigned char*>(bytes.data()), (unsigned long)bytes.size(),
                                &w, &hh, &sub, &cs) == 0 &&
            w >= 64 && hh >= 32 && w <= 32768 && hh <= 16384;
  std::vector<unsigned char> px;
  int sw = 0, sh = 0;
  if (ok) {
    sw = (w + 7) / 8;
    sh = (hh + 7) / 8;
    px.resize(size_t(sw) * sh * 3);
    ok = tjDecompress2(h, reinterpret_cast<const unsigned char*>(bytes.data()), (unsigned long)bytes.size(), px.data(),
                       sw, 0, sh, TJPF_RGB, TJFLAG_FASTDCT) == 0;
  }
  tjDestroy(h);
  if (!ok) return false;
  // The middle half across and down, scaled to 384x192 (box filter).
  constexpr int kW = 384, kH = 192;
  int cx = sw / 4, cy = sh / 4, cw = std::max(1, sw / 2), ch = std::max(1, sh / 2);
  std::vector<unsigned char> out(size_t(kW) * kH * 3);
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x) {
      int x0 = cx + x * cw / kW, x1 = std::max(x0 + 1, cx + (x + 1) * cw / kW);
      int y0 = cy + y * ch / kH, y1 = std::max(y0 + 1, cy + (y + 1) * ch / kH);
      int sum[3] = {}, n = 0;
      for (int yy = y0; yy < y1 && yy < sh; ++yy)
        for (int xx = x0; xx < x1 && xx < sw; ++xx, ++n)
          for (int c = 0; c < 3; ++c) sum[c] += px[(size_t(yy) * sw + xx) * 3 + c];
      for (int c = 0; c < 3; ++c) out[(size_t(y) * kW + x) * 3 + c] = (unsigned char)(n ? sum[c] / n : 0);
    }
  tjhandle e = tjInitCompress();
  if (!e) return false;
  unsigned char* jpeg = nullptr;
  unsigned long jpegSize = 0;
  ok = tjCompress2(e, out.data(), kW, 0, kH, TJPF_RGB, &jpeg, &jpegSize, TJSAMP_420, 85, 0) == 0;
  if (ok) {
    std::error_code ec;
    fs::create_directories(fs::path(outPath).parent_path(), ec);
    std::string tmp = outPath + ".part";
    {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      f.write(reinterpret_cast<const char*>(jpeg), std::streamsize(jpegSize));
      ok = bool(f);
    }
    if (ok) fs::rename(tmp, outPath, ec);
    ok = ok && !ec;
  }
  tjFree(jpeg);
  tjDestroy(e);
  return ok;
}

}  // namespace mt
