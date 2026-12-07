// "Play on" from the Jellyfin apps: the app as a session the server lets
// other clients control, as jellyfin-web and the Jellyfin TV apps are.
//
// Two things make a session show in a phone's cast list: its capabilities
// (POST /Sessions/Capabilities/Full with SupportsMediaControl and the
// commands it obeys) and an open websocket (/socket?api_key=&deviceId=).
// The server sends commands over the socket as JSON
// {"MessageType": ..., "Data": ...}:
//   Play            ItemIds, PlayCommand, StartPositionTicks, StartIndex,
//                   MediaSourceId, AudioStreamIndex, SubtitleStreamIndex
//   Playstate       Command (Stop, Pause, Unpause, PlayPause, Seek, ...),
//                   SeekPositionTicks
//   GeneralCommand  Name and Arguments (all values as text)
//   ForceKeepAlive  Data: seconds; the client sends KeepAlive every half
// The phone learns what plays from the usual playback reports
// (/Sessions/Playing...), which carry the volume, the tracks and the queue.
//
// JellyfinRemote (network, a thread) and the parts below it (messages, the
// queue, track numbers; no network) are apart, so tests can drive both.
#pragma once

#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "media/model.h"
#include "media/server_address.h"
#include "media/session.h"
#include "net/http.h"
#include "net/websocket.h"

namespace mt::media {

namespace jfremote {

constexpr int kUnset = INT_MIN;

struct PlayRequest {
  std::vector<std::string> itemIds;
  std::string command = "PlayNow";  // PlayNow, PlayNext, PlayLast, PlayInstantMix, PlayShuffle
  int64_t startTicks = -1;          // -1: not given
  int startIndex = 0;
  std::string mediaSourceId;
  int audioIndex = kUnset, subtitleIndex = kUnset;  // Jellyfin stream indexes; subtitles -1: off
};

struct Message {
  enum Kind { Other, ForceKeepAlive, KeepAlive, Play, Playstate, General } kind = Other;
  std::string type;  // MessageType as sent
  int keepAliveSeconds = 0;
  PlayRequest play;
  std::string command;     // Playstate: Command; GeneralCommand: Name
  int64_t seekTicks = -1;  // Playstate Seek
  std::map<std::string, std::string> args;  // GeneralCommand Arguments, as text
  std::string arg(const std::string& k) const {
    auto it = args.find(k);
    return it == args.end() ? std::string() : it->second;
  }
};
bool parseMessage(const std::string& text, Message& out);
// One line for the log: the command and its numbers, never ids of users.
std::string describe(const Message& m);

// The commands this app obeys, as GeneralCommandType names.
const std::vector<std::string>& supportedCommands();
// The body of POST /Sessions/Capabilities/Full.
std::string capabilitiesBody(bool mediaControl = true);
// ws(s)://host/socket?api_key=...&deviceId=... from the server address.
std::string socketUrl(const std::string& base, const std::string& token, const std::string& deviceId);

// The list the phone sent, and where playback is in it. Each entry has
// its own playlist item id, so the same item twice stays two entries.
class Queue {
 public:
  // Applies a Play request. True: play current() now (PlayNow, or
  // PlayNext and PlayLast with nothing playing).
  bool apply(const PlayRequest& r, bool playing);
  bool hasNext() const { return index_ >= 0 && index_ + 1 < int(entries_.size()); }
  bool hasPrevious() const { return index_ > 0; }
  bool next();
  bool previous();
  void clear();
  bool empty() const { return entries_.empty(); }
  int index() const { return index_; }
  int size() const { return int(entries_.size()); }
  std::string current() const;
  std::vector<std::string> items() const;
  std::string playlistItemId(int i) const;
  // The entry for `itemId`: the current one if it matches, else the first
  // with it; -1 if none.
  int find(const std::string& itemId) const;
  // True while `itemId` is the entry the queue points at.
  bool follows(const std::string& itemId) const { return !itemId.empty() && current() == itemId; }

 private:
  struct Entry {
    std::string id;
    int serial;
  };
  std::vector<Entry> entries_;
  int index_ = -1;
  int serial_ = 0;
};

// The player's tracks of one kind, in its own order.
struct TrackRef {
  int64_t id = 0;
  bool external = false;
};
// Jellyfin numbers a file's streams by their place in the container,
// external subtitles after them; the player numbers each kind from 1, the
// file's own tracks first, then those it was handed. So the n-th embedded
// stream of a kind is the n-th embedded track, and likewise for external
// ones. -1 (subtitles off) gives 0; no match gives -1.
int64_t playerTrack(const MediaSource& src, int streamIndex, bool audio, const std::vector<TrackRef>& tracks);
// The other way, for the reports: -1 when off or unknown.
int jellyfinStream(const MediaSource& src, int64_t trackId, bool audio, const std::vector<TrackRef>& tracks);

}  // namespace jfremote

// The capabilities and the socket. Owned by the app, started and stopped
// with setWanted() and setTarget().
class JellyfinRemote {
 public:
  using SocketFactory = std::function<std::unique_ptr<net::WebSocket>()>;
  // `transport` must outlive it. `networkAllowed` false: never connects.
  JellyfinRemote(net::Transport* transport, SocketFactory sockets, bool networkAllowed);
  ~JellyfinRemote();
  JellyfinRemote(const JellyfinRemote&) = delete;
  JellyfinRemote& operator=(const JellyfinRemote&) = delete;

  // The session and its addresses (shared with the repository, so an
  // address switch is seen here). An invalid session drops the socket.
  void setTarget(const Session& s, std::shared_ptr<ServerBase> base);
  // Connected while on (and a target is set).
  void setWanted(bool on);
  // While hidden for longer than `hiddenStop`, the socket closes; it opens
  // again when shown (if still wanted).
  void setHidden(bool hidden);
  double hiddenStop = 300;

  bool connected() const { return connected_; }
  std::string error() const;
  // Goes up when connected or the error change.
  uint64_t version() const { return version_; }
  // Any thread: something above changed.
  std::function<void()> onChange;
  // Socket thread: a command from a phone (keep-alive messages left out).
  std::function<void(const jfremote::Message&)> onMessage;

  // Seconds between tries after a failure: 2, 4, 8 ... up to this.
  static constexpr int kMaxBackoffS = 60;
  // Tests: shorter waits.
  int backoffStartMs = 2000;
  int tickMs = 250;

 private:
  void run();
  bool wantedNow() const;  // under mu_
  void setError(const std::string& e);
  void setConnected(bool on);
  bool waitFor(std::unique_lock<std::mutex>& lk, int ms, uint64_t gen);

  net::Transport* transport_;
  SocketFactory sockets_;
  bool network_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  Session session_;                    // under mu_
  std::shared_ptr<ServerBase> base_;   // under mu_
  uint64_t gen_ = 0;                   // under mu_: goes up with each change worth a reconnect
  bool wanted_ = false, hidden_ = false, stop_ = false;  // under mu_
  std::chrono::steady_clock::time_point hiddenAt_;       // under mu_
  std::string error_;                  // under mu_
  // Set when quitting: gives up on a request or a socket opening.
  std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
  std::atomic<bool> connected_{false};
  std::atomic<uint64_t> version_{1};
  std::thread thread_;
};

}  // namespace mt::media
