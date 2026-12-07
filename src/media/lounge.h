// "Link with TV code": the app as a screen the phone's YouTube app can cast
// to, through YouTube's Lounge API (the protocol of the YouTube TV app,
// as yt-cast-receiver and SmartTube speak it).
//
// Pairing, all on www.youtube.com/api/lounge/pairing:
//   GET  generate_screen_id         a screen id, once per install
//   POST get_lounge_token_batch     a lounge token for it (lasts 14 days)
//   POST get_pairing_code?ctx=pair  a 12-digit code for the phone
// The phone enters the code (Settings, Watch on TV, Enter TV code) and
// keeps the screen in its list. The screen id, the token and a device id
// live in <config>/lounge.json, mode 0600, so the pairing survives
// restarts; Forget drops them, and the next code makes a new screen.
//
// The session is a long-poll channel, /api/lounge/bc/bind as device
// LOUNGE_SCREEN: a POST with count=0 opens it (answers "c" with the
// session id and "S" with the gsession id), a GET with RID=rpc streams the
// phone's messages until the server ends it, and the screen POSTs its own
// messages (count, ofs, req0__sc, req0_<field>). Messages come as chunks:
// a length line, then a JSON array of [index, [name, payload]].
//
// Lounge (network, threads) and Cast (what the messages mean, no network)
// are apart, so the tests can drive the state machine with no server.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/tasks.h"
#include "net/http.h"

namespace mt::media {

namespace lounge {

// One message from the bind channel. The payload is an object (most
// messages: `args`, every value as text) or a list ("c": `list`).
struct Message {
  int64_t index = -1;
  std::string name;
  std::map<std::string, std::string> args;
  std::vector<std::string> list;
  std::string arg(const std::string& k) const {
    auto it = args.find(k);
    return it == args.end() ? std::string() : it->second;
  }
};

// A message the screen sends.
struct Out {
  std::string name;
  std::vector<std::pair<std::string, std::string>> args;
};

// The bind answer arrives in pieces; this finds the messages in it.
class ChunkParser {
 public:
  void feed(const char* data, size_t n);
  void feed(const std::string& s) { feed(s.data(), s.size()); }
  // Messages complete so far, oldest first.
  std::vector<Message> take();
  // Chunks that were not JSON (logged, then skipped).
  int bad() const { return bad_; }

 private:
  void scan();
  std::string buf_;
  std::vector<Message> ready_;
  int bad_ = 0;
};

// The messages in one JSON array chunk.
std::vector<Message> parseChunk(const std::string& json);

// "123456789012" -> "123 456 789 012", the way the YouTube TV app shows
// it. Groups of three; a single digit left over joins the last group
// ("XXX XXX XXX XXXX"). Anything but digits is dropped.
std::string formatPairingCode(const std::string& raw);

// The pairing answers.
struct Token {
  std::string screenId, token;
  int64_t expiresMs = 0;    // Unix milliseconds
  int64_t refreshMs = 0;    // when to ask for a new one
};
// generate_screen_id answers with the id as plain text.
bool parseScreenId(const std::string& body, std::string& out);
// get_lounge_token_batch: {"screens":[{"screenId","loungeToken","expiration",
// "refreshIntervalInMillis"}]}. `nowMs` sets the refresh time.
bool parseTokenBatch(const std::string& body, int64_t nowMs, Token& out);
// get_pairing_code answers with the digits as plain text.
bool parsePairingCode(const std::string& body, std::string& out);

// application/x-www-form-urlencoded
std::string form(const std::vector<std::pair<std::string, std::string>>& fields);
// The body of a POST that sends `msgs`, the first at offset `ofs`.
std::string sendBody(int64_t ofs, const std::vector<Out>& msgs);

// What the bind URLs carry besides the session.
struct ScreenInfo {
  std::string deviceId;      // a UUID of this install
  std::string name = "matinee";
  std::string app = "matinee";
  std::string brand = "Valve", model = "Steam Frame";
};
enum class BindKind { Open, Send, Poll };
struct BindState {
  std::string sid, gsessionid;
  int64_t rid = 0;   // request counter for Open and Send
  int64_t aid = -1;  // the last message index seen
};
// The query string (no '?') for one bind request.
std::string bindQuery(BindKind kind, const ScreenInfo& s, const std::string& token, const BindState& b,
                      const std::string& zx);

// YouTube's player states, as the phone reads them.
enum : int { kIdle = -1, kEnded = 0, kPlaying = 1, kPaused = 2, kBuffering = 3, kCued = 5 };

// What the player is doing, as the screen reports it.
struct PlayerView {
  std::string videoId;  // the YouTube video open or opening, empty: none
  bool loading = false;
  bool paused = false;
  bool ended = false;
  double position = 0, duration = 0;
  int volume = 100;
  bool muted = false;
};
int stateCode(const PlayerView& v);

// What a message asks of the player.
struct Action {
  enum Kind { Load, Play, Pause, Seek, Volume, Stop } kind = Play;
  std::string videoId;
  double time = 0;
  int volume = 100;
  bool muted = false;
};

struct Remote {
  std::string id, name;
};

// The screen's side of a session: the queue from the phone, the phones
// connected, and the state messages owed to them.
class Cast {
 public:
  // An incoming message: what to do and what to answer.
  void handle(const Message& m, const PlayerView& now, std::vector<Action>& act, std::vector<Out>& out);
  // Called often: answers changes in the player (state, video, a jump)
  // and reports the time every few seconds while playing.
  void tick(const PlayerView& now, double t, std::vector<Out>& out);
  // The video ended: the next in the queue, if there is one.
  bool ended(Action& next);
  // A new bind session: the phones are unknown until loungeStatus.
  void sessionStarted();
  // Every message the phone expects after it connects.
  std::vector<Out> fullState(const PlayerView& now) const;

  const std::vector<Remote>& remotes() const { return remotes_; }
  const std::vector<std::string>& queue() const { return queue_; }
  int index() const { return index_; }
  const std::string& listId() const { return listId_; }
  // Seconds between reports while playing.
  static constexpr double kReportEvery = 5;

  // The messages, built from a view.
  Out nowPlaying(const PlayerView& v) const;
  static Out stateChange(const PlayerView& v);
  static Out volumeChanged(const PlayerView& v);
  Out prevNext() const;

 private:
  void setQueue(const Message& m, const std::string& videoId);
  void addRemote(const Remote& r);
  void removeRemote(const std::string& id);
  void loading(const std::string& videoId, double t);
  void told(const PlayerView& v);

  std::vector<Remote> remotes_;
  std::vector<std::string> queue_;
  int index_ = -1;
  std::string listId_, ctt_, params_;
  // What the phone was last told.
  std::string sentVideo_;
  int sentState_ = -100;
  double sentPos_ = 0, sentAt_ = -100;
  bool reported_ = false;
  double lastTick_ = 0;
};

}  // namespace lounge

// The pairing and the bind channel. Owned by the app (not the download
// service), started and stopped with setWanted().
class Lounge {
 public:
  // `path` is <config>/lounge.json. `transport` must outlive it.
  Lounge(std::string path, net::Transport* transport, bool networkAllowed);
  ~Lounge();
  Lounge(const Lounge&) = delete;
  Lounge& operator=(const Lounge&) = delete;

  // Bind while on. Off ends the session (the phone sees the screen go).
  void setWanted(bool on);
  // While hidden for longer than `hiddenStop`, the session ends; it comes
  // back when shown again (if still wanted).
  void setHidden(bool hidden);
  double hiddenStop = 300;

  // A phone joined once: the pairing is worth keeping (saved).
  bool linked() const;
  void markLinked();
  // A bind session is open.
  bool bound() const { return bound_; }
  // Why the last try failed, empty when it did not.
  std::string error() const;
  // Goes up when linked, bound or the error change.
  uint64_t version() const { return version_; }
  // Any thread: something above changed.
  std::function<void()> onChange;
  // Bind thread: messages from the phone (session messages left out).
  std::function<void(std::vector<lounge::Message>)> onMessages;
  // Bind thread: a new session is open.
  std::function<void()> onSession;

  // Worker thread: a pairing code (makes the screen and token first).
  bool pairingCode(std::string& code, std::string& error);
  // Queued, sent in order on the session open now (dropped without one).
  void send(std::vector<lounge::Out> msgs);
  // Drops the screen: phones linked to it can no longer reach the app.
  void forget();
  // Tests: the queued messages went out.
  bool waitIdle(int ms);
  // Unix milliseconds; tests replace it.
  std::function<int64_t()> clock;

 private:
  struct Saved {
    std::string screenId, token, deviceId;
    int64_t expiresMs = 0, refreshMs = 0;
    bool linked = false;
  };
  enum class Poll { Ended, Gone, Expired, Cancelled, Failed };

  void run();
  bool ensureScreen(std::string& error);
  bool openSession(std::string& error);
  Poll poll();
  void deliver(std::vector<lounge::Message> msgs);
  void endSession(bool tellPhone);
  void setError(const std::string& e);
  void changed();
  bool save();
  bool wantedNow() const;  // under mu_
  int64_t nowMs() const;
  net::Response request(const std::string& method, const std::string& url, const std::string& body,
                        int timeoutMs);

  std::string path_;
  net::Transport* transport_;
  bool network_;
  std::string base_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  Saved saved_;                    // under mu_
  lounge::ScreenInfo screen_;      // under mu_
  lounge::BindState bind_;         // under mu_
  int64_t ofs_ = 0;                // under mu_
  uint64_t session_ = 0;           // under mu_: goes up with each session
  bool wanted_ = false, hidden_ = false, stop_ = false;  // under mu_
  bool hiddenFired_ = false;  // under mu_: hidden for too long
  bool forgot_ = false;       // under mu_: forget() ended the session
  bool restart_ = false;      // under mu_: a send found the session gone
  uint64_t forgets_ = 0;      // under mu_: goes up with each forget()
  std::chrono::steady_clock::time_point hiddenAt_;
  std::string error_;              // under mu_
  std::shared_ptr<std::atomic<bool>> cancel_;  // the request on the bind thread
  std::mutex screenMu_;            // one pairing step at a time
  std::atomic<bool> bound_{false};
  std::atomic<uint64_t> version_{1};
  TaskPool sendPool_{1, "mt-lounge-tx"};
  std::thread thread_;
  std::thread timer_;
};

}  // namespace mt::media
