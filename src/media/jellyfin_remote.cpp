#include "media/jellyfin_remote.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "media/jellyfin_api.h"
#include "media/jellyfin_repository.h"

namespace mt::media {

using nlohmann::json;

namespace jfremote {

namespace {

// Numbers come as numbers, or as text in GeneralCommand arguments; null
// means not given.
bool number(const json& j, const char* k, int64_t& out) {
  auto it = j.find(k);
  if (it == j.end() || it->is_null()) return false;
  if (it->is_number_integer()) {
    out = it->get<int64_t>();
    return true;
  }
  if (it->is_number()) {
    out = int64_t(it->get<double>());
    return true;
  }
  if (it->is_string()) {
    const std::string& s = it->get_ref<const std::string&>();
    char* end = nullptr;
    long long v = std::strtoll(s.c_str(), &end, 10);
    if (s.empty() || !end || *end) return false;
    out = v;
    return true;
  }
  return false;
}

std::string text(const json& j, const char* k) {
  auto it = j.find(k);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

}  // namespace

bool parseMessage(const std::string& raw, Message& out) {
  out = Message{};
  json j = json::parse(raw, nullptr, false);
  if (!j.is_object()) return false;
  out.type = text(j, "MessageType");
  if (out.type.empty()) return false;
  const json empty = json::object();
  auto d = j.find("Data");
  const json& data = d != j.end() && d->is_object() ? *d : empty;
  if (out.type == "ForceKeepAlive") {
    out.kind = Message::ForceKeepAlive;
    if (d != j.end() && d->is_number()) out.keepAliveSeconds = int(d->get<double>());
  } else if (out.type == "KeepAlive") {
    out.kind = Message::KeepAlive;
  } else if (out.type == "Play") {
    out.kind = Message::Play;
    PlayRequest& p = out.play;
    if (auto ids = data.find("ItemIds"); ids != data.end() && ids->is_array())
      for (auto& id : *ids)
        if (id.is_string() && !id.get_ref<const std::string&>().empty()) p.itemIds.push_back(id.get<std::string>());
    std::string cmd = text(data, "PlayCommand");
    if (!cmd.empty()) p.command = cmd;
    int64_t v;
    if (number(data, "StartPositionTicks", v)) p.startTicks = std::max<int64_t>(0, v);
    if (number(data, "StartIndex", v)) p.startIndex = int(v);
    if (number(data, "AudioStreamIndex", v)) p.audioIndex = int(v);
    if (number(data, "SubtitleStreamIndex", v)) p.subtitleIndex = int(v);
    p.mediaSourceId = text(data, "MediaSourceId");
    if (p.itemIds.empty()) return false;
  } else if (out.type == "Playstate") {
    out.kind = Message::Playstate;
    out.command = text(data, "Command");
    int64_t v;
    if (number(data, "SeekPositionTicks", v)) out.seekTicks = std::max<int64_t>(0, v);
    if (out.command.empty()) return false;
  } else if (out.type == "GeneralCommand") {
    out.kind = Message::General;
    out.command = text(data, "Name");
    if (auto a = data.find("Arguments"); a != data.end() && a->is_object())
      for (auto& [k, v] : a->items()) {
        if (v.is_string())
          out.args[k] = v.get<std::string>();
        else if (!v.is_null())
          out.args[k] = v.dump();
      }
    if (out.command.empty()) return false;
  }
  return true;
}

std::string describe(const Message& m) {
  char buf[160];
  switch (m.kind) {
    case Message::Play: {
      const PlayRequest& p = m.play;
      std::string s = "Play " + p.command + " " + std::to_string(p.itemIds.size()) + " item" +
                      (p.itemIds.size() == 1 ? "" : "s");
      if (p.startIndex) s += " from " + std::to_string(p.startIndex + 1);
      if (p.startTicks >= 0) {
        std::snprintf(buf, sizeof buf, " at %.0f s", jf::ticksToSeconds(p.startTicks));
        s += buf;
      }
      if (p.audioIndex != kUnset) s += " audio " + std::to_string(p.audioIndex);
      if (p.subtitleIndex != kUnset) s += " subtitles " + std::to_string(p.subtitleIndex);
      if (!p.mediaSourceId.empty()) s += " (a chosen source)";
      return s;
    }
    case Message::Playstate:
      if (m.seekTicks >= 0) {
        std::snprintf(buf, sizeof buf, "Playstate %s to %.1f s", m.command.c_str(), jf::ticksToSeconds(m.seekTicks));
        return buf;
      }
      return "Playstate " + m.command;
    case Message::General: {
      std::string s = "GeneralCommand " + m.command;
      // Text the phone typed stays out of the log.
      for (auto& [k, v] : m.args)
        if (k != "Text" && k != "Header" && k != "String") s += " " + k + "=" + v;
      return s;
    }
    default: return m.type;
  }
}

const std::vector<std::string>& supportedCommands() {
  static const std::vector<std::string> c = {
      "Play",        "PlayState",     "PlayNext",   "PlayMediaSource",     "SetVolume",
      "VolumeUp",    "VolumeDown",    "Mute",       "Unmute",              "ToggleMute",
      "SetAudioStreamIndex", "SetSubtitleStreamIndex", "DisplayMessage", "GoHome", "Back",
      "Select",      "MoveUp",        "MoveDown",   "MoveLeft",            "MoveRight"};
  return c;
}

std::string capabilitiesBody(bool mediaControl) {
  json j = {{"PlayableMediaTypes", mediaControl ? json{"Video", "Audio"} : json::array()},
            {"SupportedCommands", mediaControl ? json(supportedCommands()) : json::array()},
            {"SupportsMediaControl", mediaControl},
            {"SupportsPersistentIdentifier", true}};
  return j.dump();
}

std::string socketUrl(const std::string& base, const std::string& token, const std::string& deviceId) {
  std::string b = base;
  while (!b.empty() && b.back() == '/') b.pop_back();
  if (b.rfind("https://", 0) == 0)
    b = "wss://" + b.substr(8);
  else if (b.rfind("http://", 0) == 0)
    b = "ws://" + b.substr(7);
  return b + "/socket?api_key=" + net::urlEncode(token) + "&deviceId=" + net::urlEncode(deviceId);
}

// ---------------------------------------------------------------- queue

bool Queue::apply(const PlayRequest& r, bool playing) {
  std::vector<Entry> add;
  for (auto& id : r.itemIds) add.push_back({id, serial_++});
  if (add.empty()) return false;
  std::string cmd = r.command;
  if (cmd == "PlayShuffle") {
    // The server shuffles before sending; this is for older ones.
    std::shuffle(add.begin(), add.end(), std::mt19937(std::random_device{}()));
    cmd = "PlayNow";
  }
  if ((cmd == "PlayNext" || cmd == "PlayLast") && playing && index_ >= 0 && !entries_.empty()) {
    auto at = cmd == "PlayNext" ? entries_.begin() + index_ + 1 : entries_.end();
    entries_.insert(at, add.begin(), add.end());
    return false;
  }
  // PlayNow, PlayInstantMix (the server already made the mix), or a
  // PlayNext or PlayLast with nothing playing: a new list.
  entries_ = std::move(add);
  index_ = cmd == "PlayNow" || cmd == "PlayInstantMix" ? std::clamp(r.startIndex, 0, int(entries_.size()) - 1) : 0;
  return true;
}

bool Queue::next() {
  if (!hasNext()) return false;
  ++index_;
  return true;
}

bool Queue::previous() {
  if (!hasPrevious()) return false;
  --index_;
  return true;
}

void Queue::clear() {
  entries_.clear();
  index_ = -1;
}

std::string Queue::current() const {
  return index_ >= 0 && index_ < int(entries_.size()) ? entries_[size_t(index_)].id : std::string();
}

int Queue::find(const std::string& itemId) const {
  if (follows(itemId)) return index_;
  for (int i = 0; i < int(entries_.size()); ++i)
    if (entries_[size_t(i)].id == itemId) return i;
  return -1;
}

std::vector<std::string> Queue::items() const {
  std::vector<std::string> out;
  for (auto& e : entries_) out.push_back(e.id);
  return out;
}

std::string Queue::playlistItemId(int i) const {
  if (i < 0 || i >= int(entries_.size())) return {};
  return "playlistItem" + std::to_string(entries_[size_t(i)].serial);
}

// ---------------------------------------------------------------- tracks

namespace {

// A kind's streams, the file's own and external apart, each in index order.
void split(const MediaSource& src, bool audio, std::vector<int>& own, std::vector<int>& ext) {
  std::vector<const MediaStream*> s;
  for (auto& m : src.streams)
    if (m.type == (audio ? "Audio" : "Subtitle")) s.push_back(&m);
  std::sort(s.begin(), s.end(), [](auto* a, auto* b) { return a->index < b->index; });
  for (auto* m : s) (m->external ? ext : own).push_back(m->index);
}

void split(const std::vector<TrackRef>& tracks, std::vector<int64_t>& own, std::vector<int64_t>& ext) {
  std::vector<TrackRef> t = tracks;
  std::sort(t.begin(), t.end(), [](auto& a, auto& b) { return a.id < b.id; });
  for (auto& x : t) (x.external ? ext : own).push_back(x.id);
}

}  // namespace

int64_t playerTrack(const MediaSource& src, int streamIndex, bool audio, const std::vector<TrackRef>& tracks) {
  if (!audio && streamIndex < 0) return 0;
  std::vector<int> own, ext;
  std::vector<int64_t> tOwn, tExt;
  split(src, audio, own, ext);
  split(tracks, tOwn, tExt);
  for (size_t i = 0; i < own.size(); ++i)
    if (own[i] == streamIndex) return i < tOwn.size() ? tOwn[i] : -1;
  for (size_t i = 0; i < ext.size(); ++i)
    if (ext[i] == streamIndex) return i < tExt.size() ? tExt[i] : -1;
  return -1;
}

int jellyfinStream(const MediaSource& src, int64_t trackId, bool audio, const std::vector<TrackRef>& tracks) {
  if (trackId <= 0) return -1;
  std::vector<int> own, ext;
  std::vector<int64_t> tOwn, tExt;
  split(src, audio, own, ext);
  split(tracks, tOwn, tExt);
  for (size_t i = 0; i < tOwn.size(); ++i)
    if (tOwn[i] == trackId) return i < own.size() ? own[i] : -1;
  for (size_t i = 0; i < tExt.size(); ++i)
    if (tExt[i] == trackId) return i < ext.size() ? ext[i] : -1;
  return -1;
}

}  // namespace jfremote

// ---------------------------------------------------------------- remote

JellyfinRemote::JellyfinRemote(net::Transport* transport, SocketFactory sockets, bool networkAllowed)
    : transport_(transport), sockets_(std::move(sockets)), network_(networkAllowed) {
  if (const char* s = std::getenv("MANATEE_CAST_HIDDEN_S"); s && *s) hiddenStop = std::atof(s);
  thread_ = std::thread([this] { run(); });
}

JellyfinRemote::~JellyfinRemote() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    stop_ = true;
  }
  *cancel_ = true;
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void JellyfinRemote::setTarget(const Session& s, std::shared_ptr<ServerBase> base) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    bool same = base_ == base && session_.accessToken == s.accessToken && session_.deviceId == s.deviceId &&
                session_.serverUrl == s.serverUrl;
    if (same) return;
    session_ = s;
    base_ = s.valid() ? std::move(base) : nullptr;
    ++gen_;
  }
  cv_.notify_all();
}

void JellyfinRemote::setWanted(bool on) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (wanted_ == on) return;
    wanted_ = on;
    ++gen_;
  }
  LOGI("jellyfin cast: %s", on ? "on" : "off");
  cv_.notify_all();
}

void JellyfinRemote::setHidden(bool hidden) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (hidden_ == hidden) return;
    hidden_ = hidden;
    hiddenAt_ = std::chrono::steady_clock::now();
    if (!hidden) ++gen_;  // shown: try again now
  }
  cv_.notify_all();
}

bool JellyfinRemote::wantedNow() const {
  if (!wanted_ || !network_ || stop_ || !base_ || !session_.valid()) return false;
  if (hidden_ && std::chrono::steady_clock::now() - hiddenAt_ > std::chrono::milliseconds(int64_t(hiddenStop * 1000)))
    return false;
  return true;
}

std::string JellyfinRemote::error() const {
  std::lock_guard<std::mutex> lock(mu_);
  return error_;
}

void JellyfinRemote::setError(const std::string& e) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (error_ == e) return;
    error_ = e;
  }
  ++version_;
  if (onChange) onChange();
}

void JellyfinRemote::setConnected(bool on) {
  if (connected_.exchange(on) == on) return;
  ++version_;
  if (onChange) onChange();
}

bool JellyfinRemote::waitFor(std::unique_lock<std::mutex>& lk, int ms, uint64_t gen) {
  return cv_.wait_for(lk, std::chrono::milliseconds(ms), [&] { return stop_ || gen_ != gen; });
}

void JellyfinRemote::run() {
  using clock = std::chrono::steady_clock;
  int backoff = 0;  // ms before the next try, 0: at once
  std::unique_lock<std::mutex> lk(mu_);
  while (!stop_) {
    if (!wantedNow()) {
      cv_.wait_for(lk, std::chrono::seconds(1));
      continue;
    }
    if (backoff > 0) {
      uint64_t g = gen_;
      bool changed = waitFor(lk, backoff, g);
      if (stop_) break;
      if (changed) backoff = 0;  // shown again, or the settings or session changed
      if (!wantedNow()) continue;
    }
    Session s = session_;
    std::shared_ptr<ServerBase> base = base_;
    uint64_t gen = gen_;
    lk.unlock();

    auto fail = [&](const std::string& e) {
      setError(e);
      backoff = backoff == 0 ? backoffStartMs : std::min(backoff * 2, kMaxBackoffS * 1000);
      lk.lock();
    };
    std::string url = base->url();
    uint64_t baseVersion = base->version();
    std::string auth = jf::authHeader(jf::deviceName(), s.deviceId, JellyfinRepository::kVersion, s.accessToken);
    // The capabilities first: the server keeps them with the session the
    // socket joins.
    net::Request r;
    r.method = "POST";
    r.url = url + "/Sessions/Capabilities/Full";
    r.headers = {auth, "Content-Type: application/json"};
    r.body = jfremote::capabilitiesBody();
    r.connectTimeoutMs = 4000;
    r.timeoutMs = 8000;
    r.cancel = cancel_;
    net::Response res = transport_->send(r);
    if (!res.ok()) {
      std::string e = res.status == 401   ? "Signed out"
                      : res.status != 0   ? "Server error " + std::to_string(res.status)
                                          : "Server not reachable";
      std::string why = res.status ? "HTTP " + std::to_string(res.status) : res.error;
      LOGW("jellyfin cast: capabilities not taken (%s)", why.c_str());
      fail(e);
      continue;
    }
    std::unique_ptr<net::WebSocket> ws = sockets_ ? sockets_() : nullptr;
    std::string err;
    if (!ws || !ws->open(jfremote::socketUrl(url, s.accessToken, s.deviceId), {auth}, 8000, cancel_, err)) {
      LOGW("jellyfin cast: the socket did not open (%s)", ws ? err.c_str() : "no socket");
      fail(err.empty() ? "Could not connect" : err);
      continue;
    }
    LOGI("jellyfin cast: connected on the %s address, phones can play here", base->onLocal() ? "local" : "main");
    setError("");
    setConnected(true);
    backoff = 0;
    int keepMs = 30000;
    auto lastSent = clock::now(), lastHeard = clock::now();
    const char* why = "closed";
    for (;;) {
      {
        std::lock_guard<std::mutex> lock(mu_);
        if (stop_) {
          why = "quitting";
          break;
        }
        if (!wantedNow()) {
          why = hidden_ ? "hidden too long" : !session_.valid() ? "signed out" : "off";
          break;
        }
        if (gen_ != gen) {
          why = "the session changed";
          break;
        }
      }
      if (base->version() != baseVersion) {
        why = "the server address changed";
        break;
      }
      std::string msg;
      net::WebSocket::Got got = ws->receive(msg, tickMs);
      if (got == net::WebSocket::Got::Closed) {
        why = "closed by the server";
        backoff = backoffStartMs;
        break;
      }
      auto now = clock::now();
      if (got == net::WebSocket::Got::Message) {
        lastHeard = now;
        jfremote::Message m;
        if (!jfremote::parseMessage(msg, m)) continue;
        if (m.kind == jfremote::Message::ForceKeepAlive) {
          keepMs = std::max(1000, m.keepAliveSeconds * 1000 / 2);
          lastSent = now - std::chrono::milliseconds(keepMs);  // answer at once
        } else if (m.kind != jfremote::Message::KeepAlive && m.kind != jfremote::Message::Other && onMessage) {
          onMessage(m);
        }
      }
      if (now - lastSent >= std::chrono::milliseconds(keepMs)) {
        if (!ws->send(R"({"MessageType":"KeepAlive"})")) {
          why = "a send failed";
          backoff = backoffStartMs;
          break;
        }
        lastSent = now;
      }
      if (now - lastHeard > std::chrono::milliseconds(3 * keepMs + 10000)) {
        why = "the server went quiet";
        backoff = backoffStartMs;
        break;
      }
    }
    ws->close();
    setConnected(false);
    LOGI("jellyfin cast: disconnected (%s)", why);
    lk.lock();
  }
}

}  // namespace mt::media
