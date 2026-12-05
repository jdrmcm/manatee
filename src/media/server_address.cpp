#include "media/server_address.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "core/log.h"

namespace mt::media {

using nlohmann::json;

ServerBase::ServerBase(std::string main, std::string local) : main_(std::move(main)), local_(std::move(local)) {}

std::string ServerBase::url() const {
  std::lock_guard<std::mutex> lock(mu_);
  return onLocal_ && !local_.empty() ? local_ : main_;
}
std::string ServerBase::main() const {
  std::lock_guard<std::mutex> lock(mu_);
  return main_;
}
std::string ServerBase::local() const {
  std::lock_guard<std::mutex> lock(mu_);
  return local_;
}
bool ServerBase::onLocal() const {
  std::lock_guard<std::mutex> lock(mu_);
  return onLocal_ && !local_.empty();
}

void ServerBase::setAddresses(std::string main, std::string local) {
  std::lock_guard<std::mutex> lock(mu_);
  bool changed = main != main_ || (onLocal_ && local != local_);
  main_ = std::move(main);
  local_ = std::move(local);
  onLocal_ = false;
  if (changed) ++version_;
}

bool ServerBase::useLocal(bool on) {
  std::lock_guard<std::mutex> lock(mu_);
  if (on && local_.empty()) on = false;
  if (on == onLocal_) return false;
  onLocal_ = on;
  ++version_;
  return true;
}

namespace {

net::Response fetchPublic(net::Transport& t, const std::string& url, int budgetMs) {
  net::Request r;
  r.url = url;
  r.headers = {"Accept: application/json"};
  r.connectTimeoutMs = std::max(100, budgetMs * 3 / 4);
  r.timeoutMs = budgetMs;
  return t.send(r);
}

}  // namespace

ServerIdentity jellyfinIdentity(net::Transport& t, const std::string& base, int budgetMs) {
  ServerIdentity out;
  if (base.empty()) return out;
  net::Response res = fetchPublic(t, base + "/System/Info/Public", budgetMs);
  if (!res.ok()) return out;
  json j = json::parse(res.body, nullptr, false);
  if (!j.is_object() || !j.contains("Id") || !j["Id"].is_string()) return out;
  out.answered = true;
  out.id = j["Id"].get<std::string>();
  return out;
}

std::string seerrFingerprint(const std::string& settingsJson) {
  json j = json::parse(settingsJson, nullptr, false);
  if (!j.is_object() || !j.contains("applicationTitle")) return {};
  auto str = [&](const char* k) {
    auto it = j.find(k);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  std::string vapid = str("vapidPublic");
  if (!vapid.empty()) return "vapid:" + vapid;
  auto type = j.find("mediaServerType");
  return "app:" + str("applicationTitle") + "|" + str("applicationUrl") + "|" + str("jellyfinServerName") + "|" +
         (type != j.end() ? type->dump() : std::string());
}

ServerIdentity seerrIdentity(net::Transport& t, const std::string& base, int budgetMs) {
  ServerIdentity out;
  if (base.empty()) return out;
  net::Response res = fetchPublic(t, base + "/api/v1/settings/public", budgetMs);
  if (!res.ok()) return out;
  out.id = seerrFingerprint(res.body);
  out.answered = !out.id.empty();
  return out;
}

bool sameServer(const std::string& expectedId, const ServerIdentity& got) {
  return got.answered && !expectedId.empty() && got.id == expectedId;
}

std::string rebase(const std::string& url, const std::string& from, const std::string& to) {
  if (from.empty() || url.compare(0, from.size(), from) != 0) return url;
  if (url.size() > from.size() && url[from.size()] != '/' && url[from.size()] != '?') return url;
  return to + url.substr(from.size());
}

bool parseDiscoveryReply(const std::string& reply, FoundServer& out) {
  json j = json::parse(reply, nullptr, false);
  if (!j.is_object()) return false;
  auto str = [&](const char* k) {
    auto it = j.find(k);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
  };
  out.address = str("Address");
  out.id = str("Id");
  out.name = str("Name");
  while (!out.address.empty() && out.address.back() == '/') out.address.pop_back();
  return !out.address.empty() && !out.id.empty() && out.address.find("://") != std::string::npos;
}

std::vector<FoundServer> discoverJellyfin(int timeoutMs) {
  std::vector<FoundServer> out;
  int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return out;
  int yes = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes);
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(7359);
  to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  if (const char* v = std::getenv("MATINEE_DISCOVERY_TO"))  // tests: a fake server on this host
    ::inet_pton(AF_INET, v, &to.sin_addr);
  const char* ask = "who is JellyfinServer?";
  if (::sendto(fd, ask, std::strlen(ask), 0, reinterpret_cast<sockaddr*>(&to), sizeof to) < 0) {
    ::close(fd);
    return out;
  }
  auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (true) {
    int left = int(std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count());
    if (left <= 0) break;
    pollfd p{fd, POLLIN, 0};
    if (::poll(&p, 1, left) <= 0) break;
    char buf[2048];
    ssize_t n = ::recv(fd, buf, sizeof buf - 1, 0);
    if (n <= 0) continue;
    FoundServer s;
    if (!parseDiscoveryReply(std::string(buf, size_t(n)), s)) continue;
    bool dup = false;
    for (auto& o : out) dup |= o.id == s.id && o.address == s.address;
    if (!dup) out.push_back(s);
  }
  ::close(fd);
  return out;
}

std::string routeSignature() {
  std::string sig;
  std::ifstream f("/proc/net/route");
  std::string line;
  std::getline(f, line);
  while (std::getline(f, line)) {
    std::istringstream ws(line);
    std::string iface, dest, gw;
    if (!(ws >> iface >> dest >> gw)) continue;
    if (dest == "00000000") sig += iface + ":" + gw + ";";
  }
  return sig;
}

// ---------------------------------------------------------------- keeper

AddressKeeper::AddressKeeper(std::shared_ptr<ServerBase> base, std::string expectedId, Identify identify,
                             std::function<void()> onChange)
    : networkSignature(routeSignature),
      base_(std::move(base)),
      identify_(std::move(identify)),
      onChange_(std::move(onChange)),
      expected_(std::move(expectedId)) {}

AddressKeeper::~AddressKeeper() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void AddressKeeper::start() {
  if (thread_.joinable()) return;
  {
    std::lock_guard<std::mutex> lock(mu_);
    checkNow_ = true;
  }
  thread_ = std::thread([this] { loop(); });
}

bool AddressKeeper::hasLocal() const { return !base_->local().empty(); }

std::string AddressKeeper::expectedId() const {
  std::lock_guard<std::mutex> lock(mu_);
  return expected_;
}

bool AddressKeeper::proveLocal() {
  std::string local = base_->local();
  if (local.empty()) return false;
  std::string expected = expectedId();
  if (expected.empty()) {
    // Learn the Id from the main address, which already has our trust.
    ServerIdentity m = identify_(base_->main(), 3000);
    if (!m.answered) return base_->onLocal();
    std::lock_guard<std::mutex> lock(mu_);
    expected = expected_ = m.id;
  }
  ServerIdentity got = identify_(local, kProbeMs);
  bool same = sameServer(expected, got);
  if (base_->local() != local) return base_->onLocal();  // changed meanwhile
  if (got.answered && !same) LOGW("%s: the local address answers as another server; not used", label.c_str());
  if (base_->useLocal(same)) {
    LOGI("%s: %s address in use", label.c_str(), same ? "local" : "main");
    if (onChange_) onChange_();
  }
  return same;
}

void AddressKeeper::failed(const std::string& url) {
  std::string local = base_->local();
  if (!local.empty() && url.compare(0, local.size(), local) == 0 && base_->onLocal()) {
    if (base_->useLocal(false)) {
      LOGI("%s: the local address stopped answering; main address in use", label.c_str());
      if (onChange_) onChange_();
    }
    return;
  }
  if (hasLocal()) checkSoon();  // the main one failed: maybe the local one works
}

void AddressKeeper::setAddresses(const std::string& main, const std::string& local) {
  bool wasLocal = base_->onLocal();
  base_->setAddresses(main, local);
  if (wasLocal && onChange_) onChange_();
  checkSoon();
}

void AddressKeeper::checkSoon() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    checkNow_ = true;
  }
  cv_.notify_all();
}

void AddressKeeper::loop() {
  using clock = std::chrono::steady_clock;
  std::string sig = networkSignature ? networkSignature() : std::string();
  auto nextCheck = clock::now();
  std::unique_lock<std::mutex> lock(mu_);
  while (!stop_) {
    auto wake = std::min(nextCheck, clock::now() + std::chrono::seconds(5));
    cv_.wait_until(lock, wake, [this] { return stop_ || checkNow_; });
    if (stop_) break;
    bool now = checkNow_;
    checkNow_ = false;
    lock.unlock();
    std::string s = networkSignature ? networkSignature() : std::string();
    if (s != sig) {
      sig = s;
      now = true;
      LOGI("%s: network changed", label.c_str());
    }
    if (now || clock::now() >= nextCheck) {
      if (hasLocal()) proveLocal();
      nextCheck = clock::now() + std::chrono::seconds(base_->onLocal() ? kRecheckLocalSeconds : kRecheckMainSeconds);
    }
    lock.lock();
  }
}

}  // namespace mt::media
