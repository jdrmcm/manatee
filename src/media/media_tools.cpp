#include "media/media_tools.h"

#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "core/process.h"

namespace fs = std::filesystem;

namespace mt::media {

using nlohmann::json;

namespace tools {

std::string arch() {
#if defined(__aarch64__)
  return "aarch64";
#else
  return "x86_64";
#endif
}

std::string ytdlpAsset(const std::string& a) { return a == "aarch64" ? "yt-dlp_linux_aarch64" : "yt-dlp_linux"; }

std::string denoAsset(const std::string& a) { return "deno-" + a + "-unknown-linux-gnu.zip"; }

namespace {

std::string firstLine(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  size_t e = s.find('\n', a);
  std::string l = s.substr(a, e == std::string::npos ? std::string::npos : e - a);
  while (!l.empty() && std::isspace(static_cast<unsigned char>(l.back()))) l.pop_back();
  return l;
}

bool dotted(const std::string& v) {
  if (v.empty() || !std::isdigit(static_cast<unsigned char>(v[0]))) return false;
  for (char c : v)
    if (!std::isdigit(static_cast<unsigned char>(c)) && c != '.') return false;
  return true;
}

uint32_t rd16(const std::string& s, size_t at) {
  return uint32_t(uint8_t(s[at])) | uint32_t(uint8_t(s[at + 1])) << 8;
}
uint32_t rd32(const std::string& s, size_t at) { return rd16(s, at) | rd16(s, at + 2) << 16; }

}  // namespace

std::string parseYtdlpVersion(const std::string& out) {
  std::string l = firstLine(out);
  return dotted(l) ? l : std::string();
}

std::string parseDenoVersion(const std::string& out) {
  std::string l = firstLine(out);
  if (l.rfind("deno ", 0) != 0) return {};
  std::string v = l.substr(5, l.find(' ', 5) == std::string::npos ? std::string::npos : l.find(' ', 5) - 5);
  return dotted(v) ? v : std::string();
}

bool versionAtLeast(const std::string& have, const std::string& want) {
  size_t a = 0, b = 0;
  while (a < have.size() || b < want.size()) {
    long x = 0, y = 0;
    while (a < have.size() && have[a] != '.') x = x * 10 + (have[a++] - '0');
    while (b < want.size() && want[b] != '.') y = y * 10 + (want[b++] - '0');
    if (x != y) return x > y;
    ++a, ++b;
  }
  return true;
}

std::string sumFor(const std::string& sums, const std::string& file) {
  std::istringstream in(sums);
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream ls(line);
    std::string hash, name;
    if (!(ls >> hash >> name)) continue;
    if (!name.empty() && name[0] == '*') name = name.substr(1);
    if (name != file || hash.size() != 64) continue;
    for (char& c : hash) c = char(std::tolower(static_cast<unsigned char>(c)));
    return hash;
  }
  return {};
}

bool unzipFile(const std::string& zip, const std::string& name, std::string& out) {
  // The central directory lists every file with its real sizes (a local
  // header may leave them to a trailing descriptor).
  if (zip.size() < 22) return false;
  size_t eocd = std::string::npos;
  for (size_t i = zip.size() - 22 + 1; i-- > 0 && zip.size() - i < 22 + 65536;)
    if (rd32(zip, i) == 0x06054b50) {
      eocd = i;
      break;
    }
  if (eocd == std::string::npos) return false;
  uint32_t entries = rd16(zip, eocd + 10), cdOff = rd32(zip, eocd + 16);
  size_t p = cdOff;
  for (uint32_t e = 0; e < entries; ++e) {
    if (p + 46 > zip.size() || rd32(zip, p) != 0x02014b50) return false;
    uint32_t method = rd16(zip, p + 10), csize = rd32(zip, p + 20), usize = rd32(zip, p + 24);
    uint32_t nlen = rd16(zip, p + 28), xlen = rd16(zip, p + 30), clen = rd16(zip, p + 32);
    uint32_t local = rd32(zip, p + 42);
    if (p + 46 + nlen > zip.size()) return false;
    std::string n = zip.substr(p + 46, nlen);
    p += 46 + nlen + xlen + clen;
    if (n != name) continue;
    if (local + 30 > zip.size() || rd32(zip, local) != 0x04034b50) return false;
    size_t data = local + 30 + rd16(zip, local + 26) + rd16(zip, local + 28);
    if (data + csize > zip.size()) return false;
    if (method == 0) {
      out = zip.substr(data, csize);
      return out.size() == usize;
    }
    if (method != 8) return false;
    out.assign(usize, '\0');
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(zip.data() + data));
    zs.avail_in = csize;
    zs.next_out = reinterpret_cast<Bytef*>(out.data());
    zs.avail_out = usize;
    int rc = inflate(&zs, Z_FINISH);
    inflateEnd(&zs);
    return rc == Z_STREAM_END && zs.total_out == usize;
  }
  return false;
}

std::string findOnPath(const std::string& name, const std::string& path) {
  size_t pos = 0;
  while (pos <= path.size()) {
    size_t colon = path.find(':', pos);
    std::string dir = path.substr(pos, colon == std::string::npos ? std::string::npos : colon - pos);
    if (!dir.empty()) {
      std::string f = dir + "/" + name;
      struct stat sb;
      if (::stat(f.c_str(), &sb) == 0 && S_ISREG(sb.st_mode) && ::access(f.c_str(), X_OK) == 0) return f;
    }
    if (colon == std::string::npos) break;
    pos = colon + 1;
  }
  return {};
}

// ---------------------------------------------------------------- SHA-256

namespace {
constexpr uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
}  // namespace

Sha256::Sha256()
    : h_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19} {}

void Sha256::block(const uint8_t* p) {
  uint32_t w[64];
  for (int i = 0; i < 16; ++i)
    w[i] = uint32_t(p[i * 4]) << 24 | uint32_t(p[i * 4 + 1]) << 16 | uint32_t(p[i * 4 + 2]) << 8 | p[i * 4 + 3];
  for (int i = 16; i < 64; ++i) {
    uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
  for (int i = 0; i < 64; ++i) {
    uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
    uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
    h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
  }
  h_[0] += a, h_[1] += b, h_[2] += c, h_[3] += d, h_[4] += e, h_[5] += f, h_[6] += g, h_[7] += h;
}

void Sha256::add(const void* data, size_t n) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  bits_ += uint64_t(n) * 8;
  while (n > 0) {
    size_t take = std::min(n, sizeof buf_ - used_);
    std::memcpy(buf_ + used_, p, take);
    used_ += take, p += take, n -= take;
    if (used_ == 64) {
      block(buf_);
      used_ = 0;
    }
  }
}

std::string Sha256::hex() {
  uint64_t bits = bits_;
  uint8_t pad = 0x80;
  add(&pad, 1);
  uint8_t zero = 0;
  while (used_ != 56) add(&zero, 1);
  uint8_t len[8];
  for (int i = 0; i < 8; ++i) len[i] = uint8_t(bits >> (56 - 8 * i));
  add(len, 8);
  char out[65];
  for (int i = 0; i < 8; ++i) std::snprintf(out + i * 8, 9, "%08x", h_[i]);
  return std::string(out, 64);
}

std::string sha256(const std::string& data) {
  Sha256 s;
  s.add(data.data(), data.size());
  return s.hex();
}

}  // namespace tools

// ---------------------------------------------------------------- MediaTools

namespace {

constexpr const char* kMinDeno = "2.3.0";

std::string ask(const std::string& path) {
  if (path.empty()) return {};
  ProcessOptions o;
  o.timeoutMs = 20000;  // a PyInstaller build unpacks itself on each start
  ProcessResult r = runProcess({path, "--version"}, o);
  return r.ok() ? r.out : std::string();
}

bool executable(const std::string& p) { return ::access(p.c_str(), X_OK) == 0; }

}  // namespace

MediaTools::MediaTools(std::string dir, net::Transport* transport, bool networkAllowed)
    : dir_(std::move(dir)), transport_(transport), network_(networkAllowed) {}

MediaTools::~MediaTools() {
  *cancel_ = true;
  pool_.clear();
}

void MediaTools::changed() {
  ++version_;
  if (onChange) onChange();
}

void MediaTools::setMessage(const std::string& m) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    st_.message = m;
  }
  changed();
}

void MediaTools::refresh() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (st_.checking) return;
    st_.checking = true;
  }
  changed();
  pool_.post([this] {
    find();
    {
      std::lock_guard<std::mutex> lock(mu_);
      st_.checking = false;
    }
    changed();
  });
}

void MediaTools::find() {
  const char* envPath = std::getenv("PATH");
  std::string path = envPath ? envPath : "/usr/local/bin:/usr/bin:/bin";
  ToolInfo y, d;
  std::string own = dir_ + "/yt-dlp";
  if (executable(own)) {
    y.path = own;
    y.managed = true;
  } else {
    y.path = tools::findOnPath("yt-dlp", path);
  }
  y.version = tools::parseYtdlpVersion(ask(y.path));
  if (y.version.empty()) y.path.clear();  // there, but it does not run
  own = dir_ + "/deno";
  if (executable(own)) {
    d.path = own;
    d.managed = true;
  } else {
    d.path = tools::findOnPath("deno", path);
  }
  d.version = tools::parseDenoVersion(ask(d.path));
  if (d.version.empty()) d.path.clear();
  LOGI("tools: yt-dlp %s%s, deno %s%s", y.found() ? y.version.c_str() : "missing", y.managed ? " (own)" : "",
       d.found() ? d.version.c_str() : "missing", d.managed ? " (own)" : "");
  std::lock_guard<std::mutex> lock(mu_);
  st_.ytdlp = y;
  st_.deno = d;
  st_.denoUsable = d.found() && tools::versionAtLeast(d.version, kMinDeno);
}

ToolsStatus MediaTools::status() const {
  std::lock_guard<std::mutex> lock(mu_);
  return st_;
}

bool MediaTools::ready() const {
  std::lock_guard<std::mutex> lock(mu_);
  return st_.ytdlp.found();
}

std::vector<std::string> MediaTools::ytdlpCommand() const {
  std::lock_guard<std::mutex> lock(mu_);
  if (!st_.ytdlp.found()) return {};
  std::vector<std::string> v = {st_.ytdlp.path, "--ignore-config", "--no-warnings", "--cache-dir", dir_ + "/cache"};
  if (st_.denoUsable) {
    v.push_back("--js-runtimes");
    v.push_back("deno:" + st_.deno.path);
  }
  return v;
}

void MediaTools::update() {
  if (!network_) {
    setMessage("Network is off");
    return;
  }
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (st_.updating) return;
    st_.updating = true;
  }
  changed();
  pool_.post([this] { doUpdate(); });
}

namespace {

struct Release {
  std::string tag;
  std::map<std::string, std::string> assets;  // name -> download URL
};

bool latestRelease(net::Transport& t, const std::string& repo, const std::shared_ptr<std::atomic<bool>>& cancel,
                   Release& out) {
  net::Request r;
  r.url = "https://api.github.com/repos/" + repo + "/releases/latest";
  r.headers = {"Accept: application/vnd.github+json", "User-Agent: matinee"};
  r.connectTimeoutMs = 8000;
  r.timeoutMs = 20000;
  r.cancel = cancel;
  net::Response res = t.send(r);
  if (!res.ok()) {
    LOGW("tools: %s release list failed (%d %s)", repo.c_str(), res.status, res.error.c_str());
    return false;
  }
  json j = json::parse(res.body, nullptr, false);
  if (!j.is_object()) return false;
  out.tag = j.value("tag_name", "");
  if (auto a = j.find("assets"); a != j.end() && a->is_array())
    for (auto& x : *a) out.assets[x.value("name", "")] = x.value("browser_download_url", "");
  return !out.tag.empty();
}

// Small text file (sums) into memory.
bool fetchText(net::Transport& t, const std::string& url, const std::shared_ptr<std::atomic<bool>>& cancel,
               std::string& out) {
  net::Request r;
  r.url = url;
  r.headers = {"User-Agent: matinee"};
  r.connectTimeoutMs = 8000;
  r.timeoutMs = 30000;
  r.cancel = cancel;
  net::Response res = t.send(r);
  if (!res.ok()) return false;
  out = std::move(res.body);
  return true;
}

// A release file straight to disk, hashed on the way.
bool fetchFile(net::Transport& t, const std::string& url, const std::string& path,
               const std::shared_ptr<std::atomic<bool>>& cancel, std::string& sha) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) return false;
  tools::Sha256 h;
  net::Request r;
  r.url = url;
  r.headers = {"User-Agent: matinee"};
  r.connectTimeoutMs = 8000;
  r.timeoutMs = 0;
  r.lowSpeedBytes = 1;
  r.lowSpeedSeconds = 30;
  r.cancel = cancel;
  r.onData = [&](const char* d, size_t n) {
    h.add(d, n);
    f.write(d, std::streamsize(n));
    return bool(f);
  };
  net::Response res = t.send(r);
  f.close();
  if (!res.ok() || !f) return false;
  sha = h.hex();
  return true;
}

bool install(const std::string& tmp, const std::string& dest) {
  ::chmod(tmp.c_str(), 0755);
  return std::rename(tmp.c_str(), dest.c_str()) == 0;
}

}  // namespace

bool MediaTools::updateYtdlp(std::string& note) {
  Release rel;
  if (!latestRelease(*transport_, "yt-dlp/yt-dlp", cancel_, rel)) {
    note = "Could not reach GitHub";
    return false;
  }
  ToolInfo cur = status().ytdlp;
  if (cur.managed && cur.version == rel.tag) {
    note = "yt-dlp is up to date";
    return true;
  }
  std::string asset = tools::ytdlpAsset(tools::arch());
  if (!rel.assets.count(asset) || !rel.assets.count("SHA2-256SUMS")) {
    note = "No yt-dlp build for this device";
    return false;
  }
  std::string sums;
  if (!fetchText(*transport_, rel.assets["SHA2-256SUMS"], cancel_, sums)) {
    note = "Download failed";
    return false;
  }
  std::string want = tools::sumFor(sums, asset);
  setMessage("Downloading yt-dlp " + rel.tag + "\xE2\x80\xA6");
  std::string tmp = dir_ + "/yt-dlp.new", sha;
  if (!fetchFile(*transport_, rel.assets[asset], tmp, cancel_, sha)) {
    ::unlink(tmp.c_str());
    note = "Download failed";
    return false;
  }
  if (want.empty() || sha != want) {
    LOGW("tools: yt-dlp checksum mismatch");
    ::unlink(tmp.c_str());
    note = "yt-dlp download was damaged";
    return false;
  }
  ::chmod(tmp.c_str(), 0755);
  if (tools::parseYtdlpVersion(ask(tmp)).empty()) {
    ::unlink(tmp.c_str());
    note = "The new yt-dlp does not run here";
    return false;
  }
  if (!install(tmp, dir_ + "/yt-dlp")) {
    note = "Could not write the tools folder";
    return false;
  }
  LOGI("tools: yt-dlp %s installed", rel.tag.c_str());
  note = "yt-dlp " + rel.tag;
  return true;
}

bool MediaTools::updateDeno(std::string& note) {
  Release rel;
  if (!latestRelease(*transport_, "denoland/deno", cancel_, rel)) {
    note = "Could not reach GitHub";
    return false;
  }
  std::string version = rel.tag.rfind('v', 0) == 0 ? rel.tag.substr(1) : rel.tag;
  ToolInfo cur = status().deno;
  if (cur.managed && cur.version == version) {
    note = "Deno is up to date";
    return true;
  }
  std::string a = tools::arch();
  std::string asset = tools::denoAsset(a);
  std::string binSums = "deno-" + a + "-unknown-linux-gnu.sha256sum";
  if (!rel.assets.count(asset) || !rel.assets.count(asset + ".sha256sum")) {
    note = "No Deno build for this device";
    return false;
  }
  std::string zipSum, binSum;
  if (!fetchText(*transport_, rel.assets[asset + ".sha256sum"], cancel_, zipSum)) {
    note = "Download failed";
    return false;
  }
  if (rel.assets.count(binSums)) fetchText(*transport_, rel.assets[binSums], cancel_, binSum);
  setMessage("Downloading Deno " + version + "\xE2\x80\xA6");
  std::string zipPath = dir_ + "/deno.zip.part", sha;
  if (!fetchFile(*transport_, rel.assets[asset], zipPath, cancel_, sha)) {
    ::unlink(zipPath.c_str());
    note = "Download failed";
    return false;
  }
  std::string want = tools::sumFor(zipSum, asset);
  std::string zip;
  {
    std::ifstream f(zipPath, std::ios::binary);
    zip.assign(std::istreambuf_iterator<char>(f), {});
  }
  ::unlink(zipPath.c_str());
  std::string bin;
  if (want.empty() || sha != want || !tools::unzipFile(zip, "deno", bin)) {
    LOGW("tools: deno checksum or archive bad");
    note = "Deno download was damaged";
    return false;
  }
  zip.clear();
  if (std::string w = tools::sumFor(binSum, "deno"); !w.empty() && tools::sha256(bin) != w) {
    note = "Deno download was damaged";
    return false;
  }
  std::string tmp = dir_ + "/deno.new";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f.write(bin.data(), std::streamsize(bin.size()));
    if (!f) {
      note = "Could not write the tools folder";
      return false;
    }
  }
  ::chmod(tmp.c_str(), 0755);
  if (tools::parseDenoVersion(ask(tmp)).empty()) {
    ::unlink(tmp.c_str());
    note = "The new Deno does not run here";
    return false;
  }
  if (!install(tmp, dir_ + "/deno")) {
    note = "Could not write the tools folder";
    return false;
  }
  LOGI("tools: deno %s installed", version.c_str());
  note = "Deno " + version;
  return true;
}

void MediaTools::doUpdate() {
  std::error_code ec;
  fs::create_directories(dir_, ec);
  setMessage("Checking for updates\xE2\x80\xA6");
  std::string a, b;
  bool okA = updateYtdlp(a);
  bool okB = !*cancel_ && updateDeno(b);
  find();
  std::string msg;
  if (okA && okB)
    msg = (a.find("up to date") != std::string::npos && b.find("up to date") != std::string::npos)
              ? "Up to date"
              : "Updated";
  else
    msg = !okA ? a : b;
  {
    std::lock_guard<std::mutex> lock(mu_);
    st_.updating = false;
    st_.message = msg;
  }
  changed();
}

}  // namespace mt::media
