#include "media/airplay.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "core/log.h"
#include "core/process.h"
#include "media/dnssd_shim.h"
#include "media/mdns.h"

namespace fs = std::filesystem;

namespace mt::media {

namespace airplay {

std::vector<std::string> uxplayArgs(const std::string& program, const std::string& name, const Ports& p) {
  // The -vrtp text follows "rtph264pay " in UxPlay's pipeline, the -artp
  // text "rtpL16pay ". Neither stream has times worth waiting for, so the
  // sinks send at once.
  return {program,
          "-n",
          name,
          "-nh",
          "-nohold",
          "-fps",
          "60",
          "-vrtp",
          "config-interval=-1 pt=" + std::to_string(kVideoPayload) + " ! udpsink host=127.0.0.1 port=" +
              std::to_string(p.videoIn) + " sync=false",
          "-artp",
          "pt=" + std::to_string(kAudioPayload) + " ! udpsink host=127.0.0.1 port=" + std::to_string(p.audioIn) +
              " sync=false"};
}

std::string sdp(const Ports& p) {
  std::string v = std::to_string(kVideoPayload), a = std::to_string(kAudioPayload);
  return "v=0\n"
         "o=- 0 0 IN IP4 127.0.0.1\n"
         "s=AirPlay\n"
         "c=IN IP4 127.0.0.1\n"
         "t=0 0\n"
         "m=video " + std::to_string(p.videoOut) + " RTP/AVP " + v + "\n"
         "a=rtpmap:" + v + " H264/90000\n"
         "a=fmtp:" + v + " packetization-mode=1\n"
         "m=audio " + std::to_string(p.audioOut) + " RTP/AVP " + a + "\n"
         "a=rtpmap:" + a + " L16/44100/2\n";
}

static bool has(std::string_view s, std::string_view part) { return s.find(part) != std::string_view::npos; }

Event parseLine(std::string_view line) {
  Event e;
  if (line.rfind("UxPlay ", 0) == 0 && has(line, ":")) {
    e.kind = Kind::Version;
    e.text = std::string(line.substr(7, line.find(':') - 7));
  } else if (has(line, "Initialized server socket(s)")) {
    e.kind = Kind::Ready;
  } else if (size_t at = line.find("connection request from "); at != std::string_view::npos) {
    // "connection request from NAME (MODEL) with deviceID = ID"; the name
    // may hold brackets of its own, the model is the last pair.
    std::string_view rest = line.substr(at + 24);
    size_t with = rest.rfind(" with deviceID");
    if (with != std::string_view::npos) rest = rest.substr(0, with);
    size_t open = rest.rfind(" (");
    if (open != std::string_view::npos && rest.size() > open + 2 && rest.back() == ')') {
      e.model = std::string(rest.substr(open + 2, rest.size() - open - 3));
      rest = rest.substr(0, open);
    }
    e.kind = Kind::Client;
    e.phone = std::string(rest);
  } else if (has(line, "raop_rtp_mirror starting mirroring")) {
    e.kind = Kind::MirrorStart;
  } else if (has(line, "Begin streaming to GStreamer video pipeline")) {
    e.kind = Kind::Picture;
  } else if (has(line, "raop_rtp_mirror->running is no longer true")) {
    e.kind = Kind::MirrorStop;
  } else if (has(line, "lost connection with client")) {
    e.kind = Kind::Lost;
  } else if (line.rfind("*** ERROR: ", 0) == 0 || has(line, "Required gstreamer") || line.rfind("unknown option", 0) == 0 ||
             has(line, "gst_parse_launch failed")) {
    e.kind = Kind::Failed;
    e.text = std::string(line.substr(0, 200));
  }
  return e;
}

// The payload after the RTP header (CSRCs and an extension skipped).
static const uint8_t* payload(const uint8_t* pkt, size_t n, size_t& len) {
  if (n < 12 || (pkt[0] >> 6) != 2) return nullptr;
  size_t off = 12 + 4 * (pkt[0] & 0x0f);
  if (pkt[0] & 0x10) {
    if (n < off + 4) return nullptr;
    off += 4 + 4 * ((size_t(pkt[off + 2]) << 8) | pkt[off + 3]);
  }
  if (n <= off) return nullptr;
  len = n - off;
  if (pkt[0] & 0x20) {  // padding
    size_t pad = pkt[n - 1];
    if (pad >= len) return nullptr;
    len -= pad;
  }
  return pkt + off;
}

int h264NalType(const uint8_t* pkt, size_t n) {
  size_t len = 0;
  const uint8_t* p = payload(pkt, n, len);
  if (!p || len < 1) return -1;
  int type = p[0] & 0x1f;
  if (type >= 1 && type <= 23) return type;
  if (type == 24) return len >= 4 ? p[3] & 0x1f : -1;                          // STAP-A
  if (type == 28) return len >= 2 && (p[1] & 0x80) ? p[1] & 0x1f : -1;          // FU-A start
  return -1;
}

bool h264HasSps(const uint8_t* pkt, size_t n) {
  size_t len = 0;
  const uint8_t* p = payload(pkt, n, len);
  if (!p || len < 1) return false;
  int type = p[0] & 0x1f;
  if (type == 24) {  // STAP-A: every unit
    for (size_t at = 1; at + 2 < len;) {
      size_t size = (size_t(p[at]) << 8) | p[at + 1];
      if (size == 0 || at + 2 + size > len) break;
      if ((p[at + 2] & 0x1f) == 7) return true;
      at += 2 + size;
    }
    return false;
  }
  return h264NalType(pkt, n) == 7;
}

bool rtpMarker(const uint8_t* pkt, size_t n) { return n >= 12 && (pkt[1] & 0x80); }

void setRtpTimestamp(uint8_t* pkt, size_t n, uint32_t ts) {
  if (n < 12) return;
  pkt[4] = uint8_t(ts >> 24);
  pkt[5] = uint8_t(ts >> 16);
  pkt[6] = uint8_t(ts >> 8);
  pkt[7] = uint8_t(ts);
}

void SoundFill::start(int64_t nowNs) {
  lastNs_ = nowNs - kGapNs;
  silent_ = false;
}

std::vector<uint8_t> SoundFill::header(size_t payloadBytes) {
  std::vector<uint8_t> h(12 + payloadBytes, 0);
  h[0] = 0x80;
  h[1] = uint8_t(kAudioPayload);
  h[2] = uint8_t(seq_ >> 8);
  h[3] = uint8_t(seq_);
  setRtpTimestamp(h.data(), h.size(), ts_);
  h[8] = 'm', h[9] = 't', h[10] = 'n', h[11] = 'e';
  ++seq_;
  ts_ += uint32_t(payloadBytes / 4);
  return h;
}

void SoundFill::restamp(uint8_t* pkt, size_t n, int64_t nowNs) {
  size_t len = 0;
  const uint8_t* p = payload(pkt, n, len);
  if (!p) return;
  pkt[2] = uint8_t(seq_ >> 8);
  pkt[3] = uint8_t(seq_);
  setRtpTimestamp(pkt, n, ts_);
  pkt[8] = 'm', pkt[9] = 't', pkt[10] = 'n', pkt[11] = 'e';
  ++seq_;
  ts_ += uint32_t(len / 4);  // 16-bit stereo
  lastNs_ = nowNs;
  silent_ = false;
}

std::vector<std::vector<uint8_t>> SoundFill::silence(int64_t nowNs) {
  std::vector<std::vector<uint8_t>> out;
  if (!silent_) {
    if (nowNs - lastNs_ < kGapNs) return out;
    silent_ = true;
    nextNs_ = nowNs;
  }
  // At most a second at once: after a stall, skip ahead instead.
  if (nowNs - nextNs_ > 1'000'000'000) nextNs_ = nowNs;
  while (nextNs_ <= nowNs) {
    out.push_back(header(size_t(kStepFrames) * 4));
    nextNs_ += kStepNs;
  }
  return out;
}

static bool executable(const std::string& p) {
  std::error_code ec;
  return !p.empty() && fs::is_regular_file(p, ec) && ::access(p.c_str(), X_OK) == 0;
}

std::string findUxplay(const std::string& override, const std::string& exeDir, const std::string& path) {
  if (!override.empty()) return executable(override) ? override : std::string();
  if (!exeDir.empty()) {
    for (const std::string& c : {exeDir + "/../libexec/uxplay", exeDir + "/uxplay"})
      if (executable(c)) return fs::path(c).lexically_normal().string();
  }
  size_t start = 0;
  while (start <= path.size()) {
    size_t end = path.find(':', start);
    if (end == std::string::npos) end = path.size();
    std::string dir = path.substr(start, end - start);
    if (!dir.empty() && executable(dir + "/uxplay")) return dir + "/uxplay";
    start = end + 1;
  }
  return {};
}

std::vector<std::string> bundleEnv(const std::string& program, const std::string& cacheDir) {
  std::error_code ec;
  fs::path lib = (fs::path(program).parent_path() / ".." / "lib").lexically_normal();
  if (!fs::is_directory(lib / "gstreamer-1.0", ec)) return {};
  std::string ld = lib.string();
  if (const char* cur = std::getenv("LD_LIBRARY_PATH"); cur && *cur) ld += std::string(":") + cur;
  return {"GST_PLUGIN_SYSTEM_PATH_1_0=" + (lib / "gstreamer-1.0").string(),
          "GST_PLUGIN_PATH_1_0=",
          "GST_REGISTRY_1_0=" + cacheDir + "/gstreamer-registry.bin",
          "GST_REGISTRY_FORK=no",
          "LD_LIBRARY_PATH=" + ld};
}

Session::Do Session::event(const Event& e) {
  switch (e.kind) {
    case Kind::Started:
      phase_ = Phase::Starting;
      mirrors_ = 0;
      return Do::Nothing;
    case Kind::Ready:
      if (phase_ == Phase::Starting) phase_ = Phase::Ready;
      return Do::Nothing;
    case Kind::Client:
      phone_ = e.phone;
      model_ = e.model;
      return Do::Nothing;
    case Kind::MirrorStart:
      ++mirrors_;
      phase_ = Phase::Mirroring;
      return Do::Open;
    case Kind::MirrorStop:
      if (mirrors_ > 0) --mirrors_;
      if (mirrors_ > 0 || phase_ != Phase::Mirroring) return Do::Nothing;
      phase_ = Phase::Ready;
      return Do::Close;
    case Kind::Lost:
      mirrors_ = 0;
      if (phase_ != Phase::Mirroring) return Do::Nothing;
      phase_ = Phase::Ready;
      return Do::Close;
    case Kind::Exited: {
      bool was = phase_ == Phase::Mirroring;
      phase_ = Phase::Off;
      mirrors_ = 0;
      return was ? Do::Close : Do::Nothing;
    }
    default:
      return Do::Nothing;
  }
}

Session::Do Session::dropped() {
  mirrors_ = 0;
  if (phase_ == Phase::Mirroring) phase_ = Phase::Ready;
  return Do::Nothing;
}

std::string Session::connectedNotice() const {
  std::string name = phone_;
  if (name.size() > 32) {
    // Cut on a character boundary.
    size_t cut = 30;
    while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0) == 0x80) --cut;
    name = name.substr(0, cut) + "\xE2\x80\xA6";
  }
  if (name.empty()) {
    name = model_.rfind("iPad", 0) == 0 ? "iPad" : model_.rfind("Mac", 0) == 0 ? "Mac" : "iPhone";
  }
  return name + " connected";
}

const char* phaseName(Session::Phase p) {
  switch (p) {
    case Session::Phase::Off: return "off";
    case Session::Phase::Starting: return "starting";
    case Session::Phase::Ready: return "ready";
    case Session::Phase::Mirroring: return "mirroring";
  }
  return "?";
}

}  // namespace airplay

// ---------------------------------------------------------------- relay

namespace {

int64_t monoNs() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

int udpSocket() { return ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0); }

// Binds 127.0.0.1:port (0: any free one); returns the port, or -1.
int bindLocal(int s, int port, bool anyAddress = false) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(uint16_t(port));
  a.sin_addr.s_addr = htonl(anyAddress ? INADDR_ANY : INADDR_LOOPBACK);
  if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return -1;
  socklen_t len = sizeof a;
  if (::getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) != 0) return -1;
  return ntohs(a.sin_port);
}

// An even port that is free with the one above it (RTP and RTCP), for
// mpv. A race with another program is possible but unlikely.
int freePortPair() {
  for (int tries = 0; tries < 64; ++tries) {
    int s = udpSocket();
    int p = bindLocal(s, 0, true);
    ::close(s);
    if (p <= 0) continue;
    p &= ~1;
    if (p < 1024) continue;
    int a = udpSocket(), b = udpSocket();
    bool ok = bindLocal(a, p, true) == p && bindLocal(b, p + 1, true) == p + 1;
    ::close(a);
    ::close(b);
    if (ok) return p;
  }
  return -1;
}

}  // namespace

AirplayRelay::AirplayRelay() = default;

AirplayRelay::~AirplayRelay() {
  quit_ = true;
  if (wake_ >= 0) {
    uint64_t one = 1;
    (void)!::write(wake_, &one, sizeof one);
  }
  if (thread_.joinable()) thread_.join();
  for (int fd : {videoSock_, audioSock_, outSock_, wake_})
    if (fd >= 0) ::close(fd);
}

bool AirplayRelay::open(std::string* error) {
  auto fail = [&](const char* what) {
    if (error) *error = std::string(what) + ": " + std::strerror(errno);
    return false;
  };
  videoSock_ = udpSocket();
  audioSock_ = udpSocket();
  outSock_ = udpSocket();
  wake_ = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (videoSock_ < 0 || audioSock_ < 0 || outSock_ < 0 || wake_ < 0) return fail("socket");
  // Room for a burst while the relay hands kept pictures to mpv.
  int big = 4 << 20;
  ::setsockopt(videoSock_, SOL_SOCKET, SO_RCVBUF, &big, sizeof big);
  ::setsockopt(outSock_, SOL_SOCKET, SO_SNDBUF, &big, sizeof big);
  ports_.videoIn = bindLocal(videoSock_, 0);
  ports_.audioIn = bindLocal(audioSock_, 0);
  if (ports_.videoIn <= 0 || ports_.audioIn <= 0) return fail("bind");
  ports_.videoOut = freePortPair();
  ports_.audioOut = freePortPair();
  while (ports_.audioOut == ports_.videoOut) ports_.audioOut = freePortPair();
  if (ports_.videoOut <= 0 || ports_.audioOut <= 0) return fail("no free ports");
  thread_ = std::thread([this] { run(); });
  return true;
}

void AirplayRelay::attach() {
  std::lock_guard<std::mutex> lock(mu_);
  wantAttach_ = true;
  wantDetach_ = false;
  uint64_t one = 1;
  if (wake_ >= 0) (void)!::write(wake_, &one, sizeof one);
}

void AirplayRelay::detach() {
  std::lock_guard<std::mutex> lock(mu_);
  wantDetach_ = true;
  wantAttach_ = false;
  uint64_t one = 1;
  if (wake_ >= 0) (void)!::write(wake_, &one, sizeof one);
}

AirplayRelay::Stats AirplayRelay::stats() const {
  std::lock_guard<std::mutex> lock(mu_);
  Stats s = stats_;
  s.attached = attached_;
  s.kept = keptBytes_;
  s.streaming = keeping_ || attached_;
  return s;
}

void AirplayRelay::send(int port, const uint8_t* pkt, size_t n) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(uint16_t(port));
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  for (int tries = 0; tries < 50; ++tries) {
    if (::sendto(outSock_, pkt, n, 0, reinterpret_cast<sockaddr*>(&a), sizeof a) >= 0) {
      ++stats_.sent;
      return;
    }
    if (errno != EAGAIN && errno != ENOBUFS) return;
    std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
}

void AirplayRelay::onVideo(uint8_t* pkt, size_t n, int64_t nowNs) {
  ++stats_.videoPackets;
  if (n < 12) return;
  if (baseNs_ < 0) baseNs_ = nowNs, auTsSet_ = false;
  if (auStart_) {
    // Every packet of a picture gets the arrival time of its first, at
    // 90 kHz, from one second on (lavf takes a timestamp of 0 for "none").
    // Pictures often come in bursts over Wi-Fi, several in the same tick;
    // mpv drops a picture whose time is not after the one before
    // ("Invalid video timestamp"), so each is at least 1 ms after the last.
    uint32_t ts = uint32_t(90000 + uint64_t(nowNs - baseNs_) * 9 / 100000);
    if (auTsSet_ && int32_t(ts - auTs_) < 90) ts = auTs_ + 90;
    auTs_ = ts;
    auTsSet_ = true;
    auSps_ = false;
    if (!attached_) {
      if (!keeping_) clearKept();  // only the picture in progress is kept
      auKeptStart_ = kept_.size();
    }
  }
  airplay::setRtpTimestamp(pkt, n, auTs_);
  // Numbered by the relay too: UxPlay starts its numbers again when it
  // builds a new pipeline, and lavf would wait for the missing ones.
  pkt[2] = uint8_t(videoSeq_ >> 8);
  pkt[3] = uint8_t(videoSeq_);
  ++videoSeq_;
  auStart_ = airplay::rtpMarker(pkt, n);
  bool sps = airplay::h264HasSps(pkt, n);
  if (attached_) {
    send(ports_.videoOut, pkt, n);
    return;
  }
  // A picture that carries a sequence parameter set begins a stream:
  // UxPlay sends one when mirroring starts and when the size changes, with
  // a key picture. Keep from that picture on.
  if (sps && !auSps_) {
    kept_.erase(kept_.begin(), kept_.begin() + std::ptrdiff_t(auKeptStart_));
    auKeptStart_ = 0;
    keptBytes_ = 0;
    for (auto& k : kept_) keptBytes_ += k.size();
    keeping_ = true;
  }
  auSps_ |= sps;
  if (keeping_ && keptBytes_ + n > kKeepLimit) {
    LOGW("airplay: more than %zu MB came before the player was ready; waiting for the next key picture",
         kKeepLimit >> 20);
    clearKept();
    keeping_ = false;
    return;
  }
  kept_.emplace_back(pkt, pkt + n);
  keptBytes_ += n;
}

void AirplayRelay::clearKept() {
  kept_.clear();
  keptBytes_ = 0;
  auKeptStart_ = 0;
}

void AirplayRelay::replay() {
  // Paced, so the burst fits through mpv's socket buffer.
  if (!keeping_) clearKept();  // no stream began: nothing worth sending
  size_t burst = 0, count = kept_.size(), bytes = keptBytes_;
  for (auto& p : kept_) {
    send(ports_.videoOut, p.data(), p.size());
    burst += p.size();
    if (burst >= (96u << 10)) {
      burst = 0;
      mu_.unlock();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      mu_.lock();
    }
  }
  if (count) LOGI("airplay: handed the player %zu packets (%zu KB) kept since the stream began", count, bytes >> 10);
  clearKept();
}

void AirplayRelay::run() {
  std::vector<uint8_t> buf(65536);
  while (!quit_) {
    pollfd fds[3] = {{videoSock_, POLLIN, 0}, {audioSock_, POLLIN, 0}, {wake_, POLLIN, 0}};
    int r;
    {
      std::lock_guard<std::mutex> lock(mu_);
      r = attached_ ? 10 : 500;  // attached: silence may be due every 10 ms
    }
    r = ::poll(fds, 3, r);
    if (r < 0 && errno != EINTR) break;
    if (fds[2].revents & POLLIN) {
      uint64_t v;
      (void)!::read(wake_, &v, sizeof v);
    }
    std::unique_lock<std::mutex> lock(mu_);
    if (wantDetach_) {
      wantDetach_ = false;
      attached_ = false;
      keeping_ = false;
      clearKept();
      baseNs_ = -1;
    }
    if (wantAttach_) {
      wantAttach_ = false;
      sound_.start(monoNs());
      replay();
      attached_ = true;
      keeping_ = false;
    }
    for (int i = 0; i < 256; ++i) {
      ssize_t n = ::recv(videoSock_, buf.data(), buf.size(), 0);
      if (n <= 0) break;
      onVideo(buf.data(), size_t(n), monoNs());
    }
    for (int i = 0; i < 256; ++i) {
      ssize_t n = ::recv(audioSock_, buf.data(), buf.size(), 0);
      if (n <= 0) break;
      ++stats_.audioPackets;
      // Sound has no key frames: it goes straight through, or nowhere.
      if (!attached_) continue;
      sound_.restamp(buf.data(), size_t(n), monoNs());
      send(ports_.audioOut, buf.data(), size_t(n));
    }
    if (attached_)
      for (auto& p : sound_.silence(monoNs())) send(ports_.audioOut, p.data(), p.size());
  }
}

// ---------------------------------------------------------------- receiver

namespace {

int64_t nowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

AirplayReceiver::AirplayReceiver(Options o) : opts_(std::move(o)) {
  status_.installed = !opts_.program.empty();
  if (const char* s = std::getenv("MANATEE_CAST_HIDDEN_S"); s && *s) opts_.hiddenStopS = std::atoi(s);
  thread_ = std::thread([this] { run(); });
}

AirplayReceiver::~AirplayReceiver() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    quit_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void AirplayReceiver::setWanted(bool on) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (wanted_ == on) return;
    wanted_ = on;
  }
  cv_.notify_all();
}

void AirplayReceiver::setHidden(bool hidden) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (hidden_ == hidden) return;
    hidden_ = hidden;
    hiddenSinceMs_ = nowMs();
  }
  cv_.notify_all();
}

void AirplayReceiver::drop() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    dropNow_ = true;
  }
  cv_.notify_all();
}

AirplayReceiver::Status AirplayReceiver::status() const {
  std::lock_guard<std::mutex> lock(mu_);
  return status_;
}

void AirplayReceiver::changed() {
  ++version_;
  if (opts_.onChange) opts_.onChange();
}

void AirplayReceiver::emit(const airplay::Event& e) {
  if (opts_.onEvent) opts_.onEvent(e);
}

void AirplayReceiver::run() {
  ChildProcess child;
  SideLog log;
  // Announces what the bundled UxPlay registers through its libdns_sd
  // (mdns.h); a UxPlay that uses the system's Avahi never connects.
  std::unique_ptr<MdnsAnnouncer> mdns;
  std::vector<std::string> env = opts_.env;
  int backoffS = 1;
  int64_t retryAt = 0, startedAt = 0;
  std::string lastFailure;
  auto setStatus = [&](bool running, const std::string& error) {
    {
      std::lock_guard<std::mutex> lock(mu_);
      status_.running = running;
      status_.error = error;
    }
    changed();
  };
  auto ended = [&](int code, bool byUs) {
    airplay::Event e;
    e.kind = airplay::Kind::Exited;
    e.code = code;
    emit(e);
    if (mdns) mdns->withdrawAll();
    if (log.isOpen()) log.line(byUs ? "-- stopped by Manatee" : "-- exited with status " + std::to_string(code));
  };

  for (;;) {
    bool want, drop;
    {
      std::unique_lock<std::mutex> lock(mu_);
      if (quit_) break;
      bool hiddenLong = hidden_ && nowMs() - hiddenSinceMs_ >= int64_t(opts_.hiddenStopS) * 1000;
      want = wanted_ && !hiddenLong && status_.installed;
      drop = dropNow_;
      dropNow_ = false;
      if (!child.running() && !(want && nowMs() >= retryAt) && !drop) {
        // Nothing to read: sleep until something changes, the next try, or
        // the hidden limit.
        int64_t wait = 1000;
        if (want && retryAt > 0) wait = std::clamp<int64_t>(retryAt - nowMs(), 1, 1000);
        cv_.wait_for(lock, std::chrono::milliseconds(wait));
        continue;
      }
    }
    if (child.running() && (!want || drop)) {
      int code = child.stop();
      LOGI("airplay: UxPlay stopped (%s)", drop ? "dropping the phone" : "not wanted");
      ended(code, true);
      setStatus(false, {});
      retryAt = 0;
      backoffS = 1;
    }
    if (!child.running() && want && nowMs() >= retryAt) {
      if (!relayOpen_) {
        std::string err;
        relayOpen_ = relay_.open(&err);
        if (!relayOpen_) {
          LOGW("airplay: relay: %s", err.c_str());
          setStatus(false, "No free ports");
          retryAt = nowMs() + 60000;
          continue;
        }
        const airplay::Ports& p = relay_.ports();
        std::ofstream(opts_.sdpPath) << airplay::sdp(p);
        LOGI("airplay: ports %d and %d from UxPlay, %d and %d to the player", p.videoIn, p.audioIn, p.videoOut,
             p.audioOut);
      }
      if (!mdns) {
        mdns = std::make_unique<MdnsAnnouncer>();
        std::string err;
        if (mdns->open(&err)) {
          env.push_back(std::string(MANATEE_DNSSD_ENV) + "=" + mdns->socketName());
        } else {
          LOGW("airplay: %s", err.c_str());
          mdns.reset();
        }
      }
      if (!log.isOpen() && !opts_.logDir.empty()) log.open(opts_.logDir, "airplay");
      std::string err;
      lastFailure.clear();
      if (child.start(airplay::uxplayArgs(opts_.program, opts_.name, relay_.ports()), env, &err)) {
        startedAt = nowMs();
        LOGI("airplay: UxPlay started (%s), pid %d", opts_.program.c_str(), child.pid());
        if (log.isOpen()) log.line("-- started " + opts_.program);
        airplay::Event e;
        e.kind = airplay::Kind::Started;
        emit(e);
        setStatus(true, {});
      } else {
        LOGW("airplay: UxPlay did not start: %s", err.c_str());
        setStatus(false, "UxPlay did not start");
        retryAt = nowMs() + backoffS * 1000;
        backoffS = std::min(backoffS * 2, 60);
        continue;
      }
    }
    if (!child.running()) continue;

    pollfd pf{child.fd(), POLLIN, 0};
    ::poll(&pf, 1, 200);
    bool alive = child.read([&](const std::string& line) {
      if (log.isOpen()) log.line(line);
      airplay::Event e = airplay::parseLine(line);
      if (e.kind == airplay::Kind::None) return;
      if (e.kind == airplay::Kind::Failed) lastFailure = e.text;
      emit(e);
    });
    if (!alive) {
      int code = child.exitCode();
      // A run that lasted a while starts again quickly; one that keeps
      // failing waits longer each time.
      if (nowMs() - startedAt > 60000) backoffS = 1;
      retryAt = nowMs() + backoffS * 1000;
      LOGW("airplay: UxPlay exited (status %d), again in %d s%s%s", code, backoffS,
           lastFailure.empty() ? "" : ": ", lastFailure.c_str());
      backoffS = std::min(backoffS * 2, 60);
      ended(code, false);
      setStatus(false, lastFailure.empty() ? "UxPlay stopped" : lastFailure);
    }
  }
  if (child.running()) {
    int code = child.stop();
    LOGI("airplay: UxPlay stopped (app closing)");
    ended(code, true);
  }
}

}  // namespace mt::media
