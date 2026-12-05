// A server can have two addresses: the main one (often public, through a
// relay) and an optional local one on the home network, which is faster.
// The local address is used only while it answers as the same server: the
// Jellyfin server Id from /System/Info/Public, or for Seerr a fingerprint
// of /api/v1/settings/public, must match what the main address gave. Until
// then no credentials go to it. Probes ask for public information only.
//
// AddressKeeper decides which address is in use: it tries the local one at
// start (400 ms budget), after a failed request, when the network changes,
// every 3 minutes while on the main address, and every 30 s while on the
// local one, so a local server that goes away is noticed even when the app
// is idle.
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "net/http.h"

namespace mt::media {

// The addresses of one server and which one requests use. Thread-safe.
class ServerBase {
 public:
  ServerBase(std::string main, std::string local);
  std::string url() const;  // the one in use, no trailing slash
  std::string main() const;
  std::string local() const;
  bool onLocal() const;
  // Changes the addresses; falls back to the main one.
  void setAddresses(std::string main, std::string local);
  // Returns true if the address in use changed.
  bool useLocal(bool on);
  // Goes up whenever url() changes.
  uint64_t version() const { return version_; }

 private:
  mutable std::mutex mu_;
  std::string main_, local_;
  bool onLocal_ = false;
  std::atomic<uint64_t> version_{1};
};

struct ServerIdentity {
  bool answered = false;  // a well-formed answer came back
  std::string id;         // Jellyfin server Id, or the Seerr fingerprint
};
// GET <base>/System/Info/Public, no credentials.
ServerIdentity jellyfinIdentity(net::Transport& t, const std::string& base, int budgetMs);
// GET <base>/api/v1/settings/public, no credentials.
ServerIdentity seerrIdentity(net::Transport& t, const std::string& base, int budgetMs);
// The parts of Seerr's public settings that tell one install from another:
// its web push key when set (made per install), else title, address and
// the media server's name. Empty when the answer is not Seerr's.
std::string seerrFingerprint(const std::string& settingsJson);
// Whether an answer proves the same server.
bool sameServer(const std::string& expectedId, const ServerIdentity& got);
// `url` moved from one base address to another; unchanged if it is not
// under `from`.
std::string rebase(const std::string& url, const std::string& from, const std::string& to);

// Jellyfin's LAN discovery: a UDP broadcast "who is JellyfinServer?" to
// port 7359; servers answer with their address, Id and name.
struct FoundServer {
  std::string address, id, name;
};
std::vector<FoundServer> discoverJellyfin(int timeoutMs);
bool parseDiscoveryReply(const std::string& reply, FoundServer& out);

class AddressKeeper {
 public:
  using Identify = std::function<ServerIdentity(const std::string& base, int budgetMs)>;
  static constexpr int kProbeMs = 400;
  static constexpr int kRecheckMainSeconds = 180;
  static constexpr int kRecheckLocalSeconds = 30;

  // `expectedId` empty: asked from the main address first. `onChange` runs
  // on the keeper's thread or the caller's, after url() changed.
  AddressKeeper(std::shared_ptr<ServerBase> base, std::string expectedId, Identify identify,
                std::function<void()> onChange);
  ~AddressKeeper();

  // Starts the thread; the first local check runs at once.
  void start();
  // Tries the local address now, blocking up to about kProbeMs (worker
  // threads). True if it is in use afterwards.
  bool proveLocal();
  // A request to `url` failed with no answer. On the local address this
  // moves to the main one at once and looks again later.
  void failed(const std::string& url);
  // New addresses (settings); checks again.
  void setAddresses(const std::string& main, const std::string& local);
  void checkSoon();
  std::string expectedId() const;
  // Names the server in the log ("jellyfin", "seerr").
  std::string label = "server";
  // Network change detection; overridable for tests.
  std::function<std::string()> networkSignature;

 private:
  void loop();
  bool hasLocal() const;

  std::shared_ptr<ServerBase> base_;
  Identify identify_;
  std::function<void()> onChange_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::string expected_;
  bool checkNow_ = false;
  bool stop_ = false;
  std::thread thread_;
};

// Default route gateways and interfaces, to notice a network change.
std::string routeSignature();

}  // namespace mt::media
