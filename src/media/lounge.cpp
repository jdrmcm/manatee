#include "media/lounge.h"

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "media/innertube.h"
#include "media/session.h"

namespace mt::media {

using nlohmann::json;

namespace lounge {

namespace {

std::string text(const json& v) {
  if (v.is_string()) return v.get<std::string>();
  if (v.is_null()) return {};
  return v.dump();
}

// Seconds as the YouTube TV app sends them: "12.345", "0".
std::string secs(double t) {
  if (!(t > 0)) return "0";
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.3f", t);
  std::string s = buf;
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}

const char* boolText(bool b) { return b ? "true" : "false"; }

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (c == sep) {
      if (!cur.empty()) out.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

// The end of the JSON array starting at `at` (its closing bracket), or npos.
size_t arrayEnd(const std::string& s, size_t at) {
  int depth = 0;
  bool str = false, esc = false;
  for (size_t i = at; i < s.size(); ++i) {
    char c = s[i];
    if (str) {
      if (esc) esc = false;
      else if (c == '\\') esc = true;
      else if (c == '"') str = false;
      continue;
    }
    if (c == '"') str = true;
    else if (c == '[') ++depth;
    else if (c == ']' && --depth == 0) return i;
  }
  return std::string::npos;
}

}  // namespace

std::vector<Message> parseChunk(const std::string& body) {
  std::vector<Message> out;
  json j = json::parse(body, nullptr, false);
  if (!j.is_array()) return out;
  for (const json& e : j) {
    if (!e.is_array() || e.size() < 2 || !e[0].is_number_integer() || !e[1].is_array() || e[1].empty() ||
        !e[1][0].is_string())
      continue;
    Message m;
    m.index = e[0].get<int64_t>();
    m.name = e[1][0].get<std::string>();
    const json& p = e[1];
    if (p.size() == 2 && p[1].is_object()) {
      for (auto it = p[1].begin(); it != p[1].end(); ++it) m.args[it.key()] = text(it.value());
    } else {
      for (size_t i = 1; i < p.size(); ++i) m.list.push_back(text(p[i]));
    }
    out.push_back(std::move(m));
  }
  return out;
}

void ChunkParser::feed(const char* data, size_t n) {
  buf_.append(data, n);
  scan();
}

void ChunkParser::scan() {
  size_t i = 0;
  while (i < buf_.size()) {
    char c = buf_[i];
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == ',') {
      ++i;
      continue;
    }
    if (c == '[') {
      size_t end = arrayEnd(buf_, i);
      if (end == std::string::npos) break;  // the rest comes later
      std::string chunk = buf_.substr(i, end + 1 - i);
      std::vector<Message> msgs = parseChunk(chunk);
      if (msgs.empty() && !json::accept(chunk)) {
        ++bad_;
        LOGW("cast: a bind chunk was not JSON (%zu bytes)", chunk.size());
      }
      for (auto& m : msgs) ready_.push_back(std::move(m));
      i = end + 1;
      continue;
    }
    // A length line (the count is not needed: the brackets end a chunk),
    // or anything else up to the end of its line.
    size_t nl = buf_.find('\n', i);
    if (nl == std::string::npos) break;
    i = nl + 1;
  }
  buf_.erase(0, i);
}

std::vector<Message> ChunkParser::take() {
  std::vector<Message> out;
  out.swap(ready_);
  return out;
}

std::string formatPairingCode(const std::string& raw) {
  std::string d;
  for (char c : raw)
    if (c >= '0' && c <= '9') d += c;
  std::string out;
  size_t i = 0;
  while (i < d.size()) {
    size_t left = d.size() - i;
    size_t n = left == 4 ? 4 : std::min<size_t>(3, left);
    if (!out.empty()) out += ' ';
    out += d.substr(i, n);
    i += n;
  }
  return out;
}

bool parseScreenId(const std::string& body, std::string& out) {
  std::string s = body;
  while (!s.empty() && std::isspace(uint8_t(s.back()))) s.pop_back();
  size_t a = 0;
  while (a < s.size() && std::isspace(uint8_t(s[a]))) ++a;
  s = s.substr(a);
  if (s.empty() || s.size() > 200) return false;
  for (char c : s)
    if (!(std::isalnum(uint8_t(c)) || c == '-' || c == '_')) return false;
  out = s;
  return true;
}

bool parseTokenBatch(const std::string& body, int64_t nowMs, Token& out) {
  json j = json::parse(body, nullptr, false);
  if (!j.is_object() || !j.contains("screens") || !j["screens"].is_array() || j["screens"].empty()) return false;
  const json& s = j["screens"][0];
  if (!s.is_object()) return false;
  out = {};
  out.screenId = s.value("screenId", "");
  out.token = s.value("loungeToken", "");
  if (out.token.empty()) return false;
  auto num = [&](const char* k, int64_t def) -> int64_t {
    auto it = s.find(k);
    if (it == s.end()) return def;
    if (it->is_number()) return it->get<int64_t>();
    if (it->is_string()) return std::atoll(it->get<std::string>().c_str());
    return def;
  };
  const int64_t day = 24 * 3600 * 1000LL;
  out.expiresMs = num("expiration", nowMs + 14 * day);
  int64_t every = num("refreshIntervalInMillis", num("refreshIntervalMs", 0));
  if (every <= 0) every = 13 * day;
  // A day before the end at the latest.
  out.refreshMs = std::min(nowMs + every, out.expiresMs - day);
  if (out.refreshMs <= nowMs) out.refreshMs = nowMs + std::max<int64_t>(60000, (out.expiresMs - nowMs) / 2);
  return true;
}

bool parsePairingCode(const std::string& body, std::string& out) {
  std::string d;
  for (char c : body) {
    if (c >= '0' && c <= '9') d += c;
    else if (!std::isspace(uint8_t(c))) return false;
  }
  if (d.size() < 8 || d.size() > 16) return false;
  out = d;
  return true;
}

std::string form(const std::vector<std::pair<std::string, std::string>>& fields) {
  std::string out;
  for (auto& [k, v] : fields) {
    if (!out.empty()) out += '&';
    out += net::urlEncode(k) + '=' + net::urlEncode(v);
  }
  return out;
}

std::string sendBody(int64_t ofs, const std::vector<Out>& msgs) {
  std::vector<std::pair<std::string, std::string>> f;
  f.push_back({"count", std::to_string(msgs.size())});
  f.push_back({"ofs", std::to_string(ofs)});
  for (size_t i = 0; i < msgs.size(); ++i) {
    std::string p = "req" + std::to_string(i) + "_";
    f.push_back({p + "_sc", msgs[i].name});
    for (auto& [k, v] : msgs[i].args) f.push_back({p + k, v});
  }
  return form(f);
}

std::string bindQuery(BindKind kind, const ScreenInfo& s, const std::string& token, const BindState& b,
                      const std::string& zx) {
  std::vector<std::pair<std::string, std::string>> f = {
      {"device", "LOUNGE_SCREEN"}, {"id", s.deviceId},  {"obfuscatedGaiaId", ""},
      {"name", s.name},            {"app", s.app},      {"theme", "cl"},
      {"capabilities", "dsp,mic,dpa,ntb,que"},
      {"cst", "m"},                {"mdxVersion", "2"}, {"loungeIdToken", token},
      {"VER", "8"},                {"v", "2"},          {"zx", zx},
      {"t", "1"}};
  // The phone matches the screen by this; without it some phones drop
  // the session right after it opens.
  std::string info = json{{"brand", s.brand},
                          {"model", s.model},
                          {"year", 0},
                          {"os", "Linux"},
                          {"osVersion", ""},
                          {"chipset", ""},
                          {"clientName", "TVHTML5"},
                          {"dialAdditionalDataSupportLevel", "unsupported"},
                          {"mdxDialServerType", "MDX_DIAL_SERVER_TYPE_UNKNOWN"}}
                         .dump();
  std::string aid = std::to_string(std::max<int64_t>(b.aid, 0));
  switch (kind) {
    case BindKind::Open:
      f.push_back({"deviceInfo", info});
      f.push_back({"RID", std::to_string(b.rid)});
      f.push_back({"CVER", "1"});
      break;
    case BindKind::Send:
      f.push_back({"deviceInfo", info});
      f.push_back({"SID", b.sid});
      f.push_back({"RID", std::to_string(b.rid)});
      f.push_back({"AID", aid});
      f.push_back({"gsessionid", b.gsessionid});
      break;
    case BindKind::Poll:
      f.push_back({"RID", "rpc"});
      f.push_back({"SID", b.sid});
      f.push_back({"CI", "0"});
      f.push_back({"AID", aid});
      f.push_back({"gsessionid", b.gsessionid});
      f.push_back({"TYPE", "xmlhttp"});
      break;
  }
  return form(f);
}

int stateCode(const PlayerView& v) {
  if (v.videoId.empty()) return kIdle;
  if (v.ended) return kEnded;
  if (v.loading) return kBuffering;
  return v.paused ? kPaused : kPlaying;
}

// ---------------------------------------------------------------- Cast

Out Cast::nowPlaying(const PlayerView& v) const {
  Out o{"nowPlaying", {}};
  if (v.videoId.empty()) return o;  // nothing: the phone shows no video
  int st = stateCode(v);
  o.args = {{"videoId", v.videoId},
            {"currentTime", secs(v.position)},
            {"duration", secs(v.duration)},
            {"cpn", ""},
            {"loadedTime", secs(st == kPlaying || st == kPaused ? v.duration : 0)},
            {"state", std::to_string(st)},
            {"seekableStartTime", "0"},
            {"seekableEndTime", secs(v.duration)}};
  // The list only while the video is the queue's.
  if (index_ >= 0 && index_ < int(queue_.size()) && queue_[index_] == v.videoId) {
    if (!listId_.empty()) o.args.push_back({"listId", listId_});
    o.args.push_back({"currentIndex", std::to_string(index_)});
    if (!ctt_.empty()) o.args.push_back({"ctt", ctt_});
    if (!params_.empty()) o.args.push_back({"params", params_});
  }
  return o;
}

Out Cast::stateChange(const PlayerView& v) {
  int st = stateCode(v);
  return {"onStateChange",
          {{"state", std::to_string(st)},
           {"currentTime", secs(v.position)},
           {"duration", secs(v.duration)},
           {"loadedTime", secs(st == kPlaying || st == kPaused ? v.duration : 0)},
           {"seekableStartTime", "0"},
           {"seekableEndTime", secs(v.duration)},
           {"cpn", ""}}};
}

Out Cast::volumeChanged(const PlayerView& v) {
  return {"onVolumeChanged", {{"volume", std::to_string(std::clamp(v.volume, 0, 100))}, {"muted", boolText(v.muted)}}};
}

Out Cast::prevNext() const {
  bool inQueue = index_ >= 0 && index_ < int(queue_.size());
  return {"onHasPreviousNextChanged",
          {{"hasPrevious", boolText(inQueue && index_ > 0)},
           {"hasNext", boolText(inQueue && index_ + 1 < int(queue_.size()))}}};
}

namespace {

Out adNone() {
  // Streams come from yt-dlp, so no ad ever plays here.
  return {"onAdStateChange", {{"adState", "0"}, {"currentTime", "0"}, {"isSkipEnabled", "false"}}};
}

Out autoplayOff() { return {"onAutoplayModeChanged", {{"autoplayMode", "UNSUPPORTED"}}}; }

}  // namespace

std::vector<Out> Cast::fullState(const PlayerView& now) const {
  std::vector<Out> out = {prevNext(), nowPlaying(now)};
  if (!now.videoId.empty()) out.push_back(stateChange(now));
  out.push_back(volumeChanged(now));
  out.push_back(autoplayOff());
  out.push_back(adNone());
  return out;
}

void Cast::sessionStarted() {
  remotes_.clear();
  sentVideo_.clear();
  sentState_ = -100;
  reported_ = false;
}

void Cast::addRemote(const Remote& r) {
  for (auto& x : remotes_)
    if (x.id == r.id) {
      if (!r.name.empty()) x.name = r.name;
      return;
    }
  remotes_.push_back(r);
}

void Cast::removeRemote(const std::string& id) {
  remotes_.erase(std::remove_if(remotes_.begin(), remotes_.end(), [&](const Remote& r) { return r.id == id; }),
                 remotes_.end());
}

void Cast::setQueue(const Message& m, const std::string& videoId) {
  std::vector<std::string> ids = split(m.arg("videoIds"), ',');
  int idx = -1;
  std::string ci = m.arg("currentIndex");
  if (!ci.empty()) idx = std::atoi(ci.c_str());
  if (idx < 0 || idx >= int(ids.size()) || ids[idx] != videoId) {
    auto it = std::find(ids.begin(), ids.end(), videoId);
    idx = it == ids.end() ? -1 : int(it - ids.begin());
  }
  if (idx < 0) {
    ids = {videoId};
    idx = 0;
  }
  queue_ = ids;
  index_ = idx;
  listId_ = m.arg("listId");
  ctt_ = m.arg("ctt");
  params_ = m.arg("params");
}

void Cast::handle(const Message& m, const PlayerView& now, std::vector<Action>& act, std::vector<Out>& out) {
  const std::string& n = m.name;
  auto loadingView = [&](const std::string& id, double t) {
    PlayerView v = now;
    v.videoId = id;
    v.loading = true;
    v.paused = v.ended = false;
    v.position = t;
    v.duration = 0;
    return v;
  };
  if (n == "loungeStatus") {
    json devices = json::parse(m.arg("devices"), nullptr, false);
    std::vector<Remote> was = remotes_;
    remotes_.clear();
    if (devices.is_array())
      for (const json& d : devices)
        if (d.is_object() && d.value("type", "") == "REMOTE_CONTROL")
          addRemote({text(d.value("id", json())), text(d.value("name", json()))});
    bool joined = false;
    for (auto& r : remotes_)
      if (std::none_of(was.begin(), was.end(), [&](const Remote& w) { return w.id == r.id; })) joined = true;
    if (!remotes_.empty() && (joined || !reported_)) {
      for (auto& o : fullState(now)) out.push_back(o);
      told(now);
    }
  } else if (n == "remoteConnected") {
    addRemote({m.arg("id"), m.arg("name")});
    for (auto& o : fullState(now)) out.push_back(o);
    told(now);
  } else if (n == "remoteDisconnected") {
    removeRemote(m.arg("id"));
  } else if (n == "getNowPlaying") {
    out.push_back(nowPlaying(now));
  } else if (n == "getVolume") {
    out.push_back(volumeChanged(now));
  } else if (n == "getSubtitlesTrack") {
    out.push_back({"onSubtitlesTrackChanged", {{"videoId", now.videoId}}});
  } else if (n == "setAutoplayMode" || n == "getAutoplayMode") {
    out.push_back(autoplayOff());
  } else if (n == "setPlaylist" || n == "setVideo") {
    std::string id = m.arg("videoId");
    if (id.empty()) return;
    int oldIndex = index_;
    std::vector<std::string> oldQueue = queue_;
    setQueue(m, id);
    double t = std::atof(m.arg("currentTime").c_str());
    bool same = now.videoId == id && !now.ended && index_ == oldIndex && queue_ == oldQueue;
    if (same) {
      out.push_back(nowPlaying(now));
    } else {
      act.push_back({Action::Load, id, t});
      out.push_back(nowPlaying(loadingView(id, t)));
      out.push_back(adNone());
      loading(id, t);
    }
    out.push_back(prevNext());
  } else if (n == "updatePlaylist") {
    std::vector<std::string> ids = split(m.arg("videoIds"), ',');
    listId_ = m.arg("listId");
    std::string cur = index_ >= 0 && index_ < int(queue_.size()) ? queue_[index_] : now.videoId;
    queue_ = ids;
    auto it = std::find(queue_.begin(), queue_.end(), cur);
    index_ = it == queue_.end() ? -1 : int(it - queue_.begin());
    if (queue_.empty() && !now.videoId.empty()) act.push_back({Action::Stop});
    out.push_back(nowPlaying(now));
    out.push_back(prevNext());
  } else if (n == "play") {
    act.push_back({Action::Play});
  } else if (n == "pause") {
    act.push_back({Action::Pause});
  } else if (n == "seekTo") {
    act.push_back({Action::Seek, {}, std::max(0.0, std::atof(m.arg("newTime").c_str()))});
  } else if (n == "setVolume") {
    Action a{Action::Volume};
    std::string v = m.arg("volume");
    a.volume = v.empty() ? now.volume : std::clamp(std::atoi(v.c_str()), 0, 100);
    std::string mu = m.arg("muted");
    a.muted = mu.empty() ? now.muted : mu == "true";
    act.push_back(a);
    PlayerView pv = now;
    pv.volume = a.volume;
    pv.muted = a.muted;
    out.push_back(volumeChanged(pv));
  } else if (n == "next" || n == "previous") {
    bool fwd = n == "next";
    int to = index_ + (fwd ? 1 : -1);
    if (index_ >= 0 && to >= 0 && to < int(queue_.size())) {
      index_ = to;
      act.push_back({Action::Load, queue_[to], 0});
      out.push_back(nowPlaying(loadingView(queue_[to], 0)));
      out.push_back(prevNext());
      out.push_back(adNone());
      loading(queue_[to], 0);
    } else if (!fwd && !now.videoId.empty()) {
      act.push_back({Action::Seek, {}, 0});  // the first: back to its start
    }
  } else if (n == "stopVideo") {
    act.push_back({Action::Stop});
  }
}

void Cast::tick(const PlayerView& now, double t, std::vector<Out>& out) {
  lastTick_ = t;
  if (remotes_.empty()) return;
  int st = stateCode(now);
  // Keep the queue honest: a video played here that is not the queue's
  // ends the phone's list.
  if (!now.videoId.empty() && !now.loading &&
      (index_ < 0 || index_ >= int(queue_.size()) || queue_[index_] != now.videoId)) {
    if (std::find(queue_.begin(), queue_.end(), now.videoId) == queue_.end()) {
      queue_ = {now.videoId};
      listId_.clear();
      ctt_.clear();
      params_.clear();
    }
    index_ = int(std::find(queue_.begin(), queue_.end(), now.videoId) - queue_.begin());
    sentVideo_.clear();
  }
  bool video = now.videoId != sentVideo_;
  bool state = st != sentState_;
  double expected = sentPos_ + (sentState_ == kPlaying ? t - sentAt_ : 0);
  bool jump = st != kBuffering && std::fabs(now.position - expected) > 1.5;
  bool due = st == kPlaying && t - sentAt_ >= kReportEvery;
  if (video) {
    out.push_back(nowPlaying(now));
    out.push_back(prevNext());
    if (!now.videoId.empty()) out.push_back(adNone());
  }
  if (video || state || jump || due) out.push_back(stateChange(now));
  if (video || state || jump || due) {
    sentVideo_ = now.videoId;
    sentState_ = st;
    sentPos_ = now.position;
    sentAt_ = t;
  }
}

void Cast::told(const PlayerView& v) {
  reported_ = true;
  sentVideo_ = v.videoId;
  sentState_ = stateCode(v);
  sentPos_ = v.position;
  sentAt_ = lastTick_;
}

void Cast::loading(const std::string& videoId, double t) {
  // The phone was just told; tick() need not say it again.
  sentVideo_ = videoId;
  sentState_ = kBuffering;
  sentPos_ = t;
}

bool Cast::ended(Action& next) {
  if (index_ < 0 || index_ + 1 >= int(queue_.size())) return false;
  ++index_;
  next = {Action::Load, queue_[index_], 0};
  return true;
}

}  // namespace lounge

// ---------------------------------------------------------------- Lounge

namespace {

std::string uuid4() {
  std::random_device rd;
  std::mt19937_64 g((uint64_t(rd()) << 32) ^ rd());
  uint64_t a = g(), b = g();
  a = (a & 0xFFFFFFFFFFFF0FFFull) | 0x4000;
  b = (b & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;
  char buf[40];
  std::snprintf(buf, sizeof buf, "%08x-%04x-%04x-%04x-%012llx", unsigned(a >> 32), unsigned((a >> 16) & 0xFFFF),
                unsigned(a & 0xFFFF), unsigned(b >> 48), (unsigned long long)(b & 0xFFFFFFFFFFFFull));
  return buf;
}

std::string zx() {
  static const char* digits = "abcdefghijklmnopqrstuvwxyz0123456789";
  std::random_device rd;
  std::string s;
  for (int i = 0; i < 12; ++i) s += digits[rd() % 36];
  return s;
}

std::string loungeBase() {
  const char* e = std::getenv("MATINEE_LOUNGE_URL");
  std::string s = e && *e ? e : innertube::base();
  while (!s.empty() && s.back() == '/') s.pop_back();
  return s + "/api/lounge";
}

}  // namespace

Lounge::Lounge(std::string path, net::Transport* transport, bool networkAllowed)
    : path_(std::move(path)), transport_(transport), network_(networkAllowed), base_(loungeBase()) {
  std::ifstream f(path_);
  if (f) {
    std::stringstream ss;
    ss << f.rdbuf();
    json j = json::parse(ss.str(), nullptr, false);
    if (j.is_object()) {
      saved_.screenId = j.value("screen_id", "");
      saved_.token = j.value("lounge_token", "");
      saved_.deviceId = j.value("device_id", "");
      saved_.expiresMs = j.value("expires_ms", int64_t(0));
      saved_.refreshMs = j.value("refresh_ms", int64_t(0));
      saved_.linked = j.value("linked", false) && !saved_.screenId.empty();
    }
  }
  if (saved_.deviceId.empty()) saved_.deviceId = uuid4();
  screen_.deviceId = saved_.deviceId;
  if (const char* s = std::getenv("MATINEE_CAST_HIDDEN_S"); s && *s) hiddenStop = std::atof(s);
  thread_ = std::thread([this] { run(); });
  timer_ = std::thread([this] {
    std::unique_lock<std::mutex> lk(mu_);
    while (!stop_) {
      if (hidden_ && !hiddenFired_) {
        auto due = hiddenAt_ + std::chrono::milliseconds(int64_t(hiddenStop * 1000));
        if (cv_.wait_until(lk, due, [this] { return stop_ || !hidden_; })) continue;
        hiddenFired_ = true;
        if (bound_) LOGI("cast: hidden for %.0f s, closing the session", hiddenStop);
        if (cancel_) cancel_->store(true);
        cv_.notify_all();
      } else {
        cv_.wait(lk);
      }
    }
  });
}

Lounge::~Lounge() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    stop_ = true;
    if (cancel_) cancel_->store(true);
  }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
  if (timer_.joinable()) timer_.join();
  sendPool_.clear();
  sendPool_.waitIdle(3000);
}

int64_t Lounge::nowMs() const {
  if (clock) return clock();
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void Lounge::changed() {
  ++version_;
  if (onChange) onChange();
}

void Lounge::setError(const std::string& e) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (error_ == e) return;
    error_ = e;
  }
  changed();
}

std::string Lounge::error() const {
  std::lock_guard<std::mutex> lock(mu_);
  return error_;
}

bool Lounge::linked() const {
  std::lock_guard<std::mutex> lock(mu_);
  return saved_.linked;
}

void Lounge::markLinked() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (saved_.linked || saved_.screenId.empty()) return;
    saved_.linked = true;
  }
  save();
  LOGI("cast: a phone linked");
  changed();
}

bool Lounge::save() {
  Saved s;
  {
    std::lock_guard<std::mutex> lock(mu_);
    s = saved_;
  }
  if (s.screenId.empty()) return true;
  bool ok = writePrivate(path_, json{{"screen_id", s.screenId},
                                     {"lounge_token", s.token},
                                     {"device_id", s.deviceId},
                                     {"expires_ms", s.expiresMs},
                                     {"refresh_ms", s.refreshMs},
                                     {"linked", s.linked}}
                                    .dump(1));
  if (!ok) LOGW("cast: could not save the screen");
  return ok;
}

void Lounge::setWanted(bool on) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (wanted_ == on) return;
    wanted_ = on;
    if (!on && cancel_) cancel_->store(true);
  }
  LOGI("cast: %s", on ? "on" : "off");
  cv_.notify_all();
}

void Lounge::setHidden(bool hidden) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (hidden_ == hidden) return;
    hidden_ = hidden;
    hiddenFired_ = false;
    hiddenAt_ = std::chrono::steady_clock::now();
  }
  cv_.notify_all();
}

bool Lounge::wantedNow() const { return wanted_ && network_ && !stop_ && !(hidden_ && hiddenFired_); }

bool Lounge::waitIdle(int ms) {
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < end) {
    if (sendPool_.idle()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

net::Response Lounge::request(const std::string& method, const std::string& url, const std::string& body,
                              int timeoutMs) {
  net::Request r;
  r.method = method;
  r.url = url;
  r.body = body;
  r.headers = {std::string("User-Agent: ") + innertube::kTvClient.userAgent};
  if (method == "POST") r.headers.push_back("Content-Type: application/x-www-form-urlencoded");
  r.connectTimeoutMs = 8000;
  r.timeoutMs = timeoutMs;
  {
    std::lock_guard<std::mutex> lock(mu_);
    r.cancel = cancel_;
  }
  return transport_->send(r);
}

bool Lounge::ensureScreen(std::string& error) {
  std::lock_guard<std::mutex> one(screenMu_);
  Saved s;
  uint64_t forgets;
  {
    std::lock_guard<std::mutex> lock(mu_);
    s = saved_;
    forgets = forgets_;
  }
  bool dirty = false;
  if (s.screenId.empty()) {
    net::Response r = request("GET", base_ + "/pairing/generate_screen_id", "", 15000);
    if (r.status == 0) {
      error = "Can't reach YouTube";
      return false;
    }
    std::string id;
    if (!r.ok() || !lounge::parseScreenId(r.body, id)) {
      LOGW("cast: screen id answered %d", r.status);
      error = "YouTube sent no screen id";
      return false;
    }
    s.screenId = id;
    s.token.clear();
    s.linked = false;
    dirty = true;
    LOGI("cast: new screen made");
  }
  int64_t now = nowMs();
  if (s.token.empty() || now >= s.refreshMs || now >= s.expiresMs) {
    net::Response r = request("POST", base_ + "/pairing/get_lounge_token_batch",
                              lounge::form({{"screen_ids", s.screenId}}), 15000);
    if (r.status == 0) {
      error = "Can't reach YouTube";
      return false;
    }
    lounge::Token t;
    if (!r.ok() || !lounge::parseTokenBatch(r.body, now, t)) {
      LOGW("cast: lounge token answered %d", r.status);
      error = "YouTube refused the screen";
      if (r.ok()) {
        // YouTube no longer knows the screen: the next try makes a new one.
        std::lock_guard<std::mutex> lock(mu_);
        if (forgets_ == forgets) {
          saved_.screenId.clear();
          saved_.token.clear();
          saved_.linked = false;
        }
      }
      return false;
    }
    s.token = t.token;
    s.expiresMs = t.expiresMs;
    s.refreshMs = t.refreshMs;
    dirty = true;
    LOGI("cast: lounge token, good for %lld days", (long long)((t.expiresMs - now + 43200000) / 86400000));
  }
  if (dirty) {
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (forgets_ != forgets) {
        error = "Forgotten";
        return false;
      }
      saved_ = s;
    }
    save();
  }
  return true;
}

void Lounge::deliver(std::vector<lounge::Message> msgs) {
  std::vector<lounge::Message> out;
  {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& m : msgs) {
      bind_.aid = std::max(bind_.aid, m.index);
      if (m.name == "c" || m.name == "S" || m.name == "noop") continue;
      out.push_back(std::move(m));
    }
  }
  if (!out.empty() && onMessages) onMessages(std::move(out));
}

bool Lounge::openSession(std::string& error) {
  lounge::BindState b;
  std::random_device rd;
  b.rid = 10000 + rd() % 80000;
  std::string query, token;
  {
    std::lock_guard<std::mutex> lock(mu_);
    token = saved_.token;
    query = lounge::bindQuery(lounge::BindKind::Open, screen_, token, b, zx());
  }
  ++b.rid;
  net::Response r = request("POST", base_ + "/bc/bind?" + query, "count=0", 20000);
  if (r.status == 0) {
    error = "Can't reach YouTube";
    return false;
  }
  if (r.status == 400 || r.status == 401 || r.status == 404) {
    // The token is no good (expired, or the screen went): get another.
    LOGW("cast: session refused (%d), asking for a new token", r.status);
    std::lock_guard<std::mutex> lock(mu_);
    saved_.refreshMs = 0;
    error = "YouTube refused the session";
    return false;
  }
  if (!r.ok()) {
    LOGW("cast: session answered %d", r.status);
    error = "YouTube refused the session";
    return false;
  }
  lounge::ChunkParser p;
  p.feed(r.body);
  std::vector<lounge::Message> msgs = p.take();
  for (auto& m : msgs) {
    if (m.name == "c" && !m.list.empty()) b.sid = m.list[0];
    if (m.name == "S" && !m.list.empty()) b.gsessionid = m.list[0];
  }
  if (b.sid.empty() || b.gsessionid.empty()) {
    LOGW("cast: session answer had no session id");
    error = "YouTube sent no session";
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(mu_);
    bind_ = b;  // a new session numbers its messages from the start
    ofs_ = 0;
    ++session_;
  }
  if (onSession) onSession();
  deliver(std::move(msgs));
  return true;
}

Lounge::Poll Lounge::poll() {
  std::string query;
  std::shared_ptr<std::atomic<bool>> cancel;
  {
    std::lock_guard<std::mutex> lock(mu_);
    query = lounge::bindQuery(lounge::BindKind::Poll, screen_, saved_.token, bind_, zx());
    cancel = cancel_;
  }
  lounge::ChunkParser parser;
  net::Request r;
  r.url = base_ + "/bc/bind?" + query;
  r.headers = {std::string("User-Agent: ") + innertube::kTvClient.userAgent};
  r.connectTimeoutMs = 8000;
  r.timeoutMs = 15 * 60 * 1000;
  // YouTube sends a noop about every 30 s; nothing for 100 s is a dead link.
  r.lowSpeedBytes = 1;
  r.lowSpeedSeconds = 100;
  r.cancel = cancel;
  r.onData = [&](const char* d, size_t n) {
    parser.feed(d, n);
    std::vector<lounge::Message> msgs = parser.take();
    if (!msgs.empty()) deliver(std::move(msgs));
    return true;
  };
  net::Response res = transport_->send(r);
  if (cancel && cancel->load()) return Poll::Cancelled;
  if (res.status >= 200 && res.status < 300) return Poll::Ended;  // also a timeout after data
  if (res.status == 400 || res.status == 410) {
    LOGI("cast: session gone (%d)", res.status);
    return Poll::Gone;
  }
  if (res.status == 401) return Poll::Expired;
  LOGW("cast: poll answered %d%s", res.status, res.status == 0 ? " (no answer)" : "");
  return Poll::Failed;
}

void Lounge::endSession(bool tellPhone) {
  lounge::BindState b;
  std::string token;
  int64_t ofs;
  {
    std::lock_guard<std::mutex> lock(mu_);
    b = bind_;
    token = saved_.token;
    ofs = ofs_;
    bind_ = {};
    ++session_;
  }
  if (!tellPhone || b.sid.empty() || !network_) return;
  // Best effort, with a fresh cancel flag: the old one may be set.
  {
    std::lock_guard<std::mutex> lock(mu_);
    cancel_ = std::make_shared<std::atomic<bool>>(false);
  }
  std::string q = lounge::bindQuery(lounge::BindKind::Send, screen_, token, b, zx());
  net::Response r = request("POST", base_ + "/bc/bind?" + q, lounge::sendBody(ofs, {{"loungeScreenDisconnected", {}}}),
                            3000);
  LOGI("cast: told the phone the screen is going (%d)", r.status);
}

void Lounge::run() {
  int failures = 0;
  auto retryAt = std::chrono::steady_clock::now();
  while (true) {
    {
      std::unique_lock<std::mutex> lk(mu_);
      while (!stop_) {
        auto now = std::chrono::steady_clock::now();
        if (wantedNow() && now >= retryAt) break;
        if (wantedNow()) cv_.wait_until(lk, retryAt);
        else cv_.wait(lk);
      }
      if (stop_) break;
      cancel_ = std::make_shared<std::atomic<bool>>(false);
    }
    std::string err;
    if (!ensureScreen(err) || !openSession(err)) {
      bool cancelled;
      {
        std::lock_guard<std::mutex> lock(mu_);
        cancelled = cancel_ && cancel_->load();
      }
      if (!cancelled) {
        ++failures;
        int wait = std::min(120, 1 << std::min(failures, 7));
        LOGW("cast: could not connect (%s), again in %d s", err.c_str(), wait);
        setError(err);
        retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(wait);
      }
      continue;
    }
    failures = 0;
    setError("");
    bound_ = true;
    LOGI("cast: connected");
    changed();
    int quick = 0;
    bool tell = false;
    while (true) {
      {
        std::lock_guard<std::mutex> lock(mu_);
        if (!wantedNow() || forgot_) {
          tell = true;
          forgot_ = false;
          break;
        }
      }
      auto t0 = std::chrono::steady_clock::now();
      Poll p = poll();
      if (p == Poll::Ended) {
        // The server ends each poll after a while; a poll that ends at
        // once again and again means something is wrong.
        if (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2)) {
          if (++quick >= 3) {
            retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            break;
          }
        } else {
          quick = 0;
        }
        continue;
      }
      if (p == Poll::Expired) {
        std::lock_guard<std::mutex> lock(mu_);
        saved_.refreshMs = 0;
        break;
      }
      if (p == Poll::Failed) {
        ++failures;
        retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(std::min(120, 1 << std::min(failures, 7)));
        setError("Lost the connection to YouTube");
        break;
      }
      if (p == Poll::Cancelled) {
        std::lock_guard<std::mutex> lock(mu_);
        tell = !restart_ && (!wantedNow() || forgot_ || stop_);
        forgot_ = restart_ = false;
        break;
      }
      break;  // Gone: a new session at once
    }
    endSession(tell);
    bound_ = false;
    LOGI("cast: disconnected");
    changed();
  }
}

bool Lounge::pairingCode(std::string& code, std::string& error) {
  if (!network_) {
    error = "Network is off";
    return false;
  }
  if (!ensureScreen(error)) return false;
  std::vector<std::pair<std::string, std::string>> f;
  {
    std::lock_guard<std::mutex> lock(mu_);
    f = {{"access_type", "permanent"}, {"app", screen_.app},           {"lounge_token", saved_.token},
         {"screen_id", saved_.screenId}, {"screen_name", screen_.name}, {"device_id", saved_.deviceId}};
  }
  net::Response r = request("POST", base_ + "/pairing/get_pairing_code?ctx=pair", lounge::form(f), 15000);
  if (r.status == 0) {
    error = "Can't reach YouTube";
    return false;
  }
  if (!r.ok() || !lounge::parsePairingCode(r.body, code)) {
    LOGW("cast: pairing code answered %d", r.status);
    error = "YouTube sent no code";
    return false;
  }
  LOGI("cast: pairing code ready");
  return true;
}

void Lounge::send(std::vector<lounge::Out> msgs) {
  if (msgs.empty() || !network_) return;
  sendPool_.post([this, msgs = std::move(msgs)] {
    std::string q, body;
    uint64_t session;
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (bind_.sid.empty()) return;  // no session: the state goes out on the next
      q = lounge::bindQuery(lounge::BindKind::Send, screen_, saved_.token, bind_, zx());
      ++bind_.rid;
      body = lounge::sendBody(ofs_, msgs);
      ofs_ += int64_t(msgs.size());
      session = session_;
    }
    net::Request r;
    r.method = "POST";
    r.url = base_ + "/bc/bind?" + q;
    r.body = body;
    r.headers = {std::string("User-Agent: ") + innertube::kTvClient.userAgent,
                 "Content-Type: application/x-www-form-urlencoded"};
    r.connectTimeoutMs = 8000;
    r.timeoutMs = 10000;
    net::Response res = transport_->send(r);
    if (res.ok()) return;
    LOGW("cast: sending %s answered %d", msgs[0].name.c_str(), res.status);
    if (res.status == 400 || res.status == 410) {
      // The session is gone: end the poll so a new one opens.
      std::lock_guard<std::mutex> lock(mu_);
      if (session == session_ && cancel_) {
        restart_ = true;
        cancel_->store(true);
      }
    }
  });
}

void Lounge::forget() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    saved_ = Saved{};
    saved_.deviceId = uuid4();
    screen_.deviceId = saved_.deviceId;
    forgot_ = true;
    ++forgets_;
    if (cancel_) cancel_->store(true);
  }
  ::unlink(path_.c_str());
  LOGI("cast: screen forgotten");
  cv_.notify_all();
  changed();
}

}  // namespace mt::media
