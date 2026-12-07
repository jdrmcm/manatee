#include "media/youtube_auth.h"

#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "media/innertube.h"
#include "media/session.h"

namespace mt::media {

using nlohmann::json;

namespace oauth {

// The YouTube TV app's OAuth client. Used only when the TV page's script
// cannot be read; youtube.com/tv carried this same pair in December 2026.
const TvClientId kKnownClient = {"861556708454-d6dlm3lh05idd8npek18k6be8ba3oc68.apps.googleusercontent.com",
                                 "SboVhoG9s0rNafixCSGGKXAT"};
const char* const kScope = "http://gdata.youtube.com https://www.googleapis.com/auth/youtube-paid-content";

std::string tvScriptUrl(const std::string& page) {
  size_t at = page.find("id=\"base-js\"");
  if (at == std::string::npos) return {};
  size_t open = page.rfind("<script", at);
  size_t close = page.find('>', at);
  if (open == std::string::npos || close == std::string::npos) return {};
  std::string tag = page.substr(open, close - open);
  size_t src = tag.find("src=\"");
  if (src == std::string::npos) return {};
  src += 5;
  size_t end = tag.find('"', src);
  return end == std::string::npos ? std::string() : tag.substr(src, end - src);
}

bool clientFromScript(const std::string& js, TvClientId& out) {
  const std::string key = "clientId:\"";
  for (size_t at = js.find(key); at != std::string::npos; at = js.find(key, at + 1)) {
    size_t idStart = at + key.size();
    size_t idEnd = js.find('"', idStart);
    if (idEnd == std::string::npos || js.compare(idEnd, 2, "\",") != 0) continue;
    // Then a short name and the secret: ,xy:"SECRET"
    size_t q = js.find('"', idEnd + 2);
    if (q == std::string::npos || q - idEnd > 40 || js[q - 1] != ':') continue;
    size_t secretEnd = js.find('"', q + 1);
    if (secretEnd == std::string::npos) continue;
    TvClientId c{js.substr(idStart, idEnd - idStart), js.substr(q + 1, secretEnd - q - 1)};
    if (c.id.find(".apps.googleusercontent.com") == std::string::npos || c.secret.empty()) continue;
    out = c;
    return true;
  }
  return false;
}

std::string deviceCodeBody(const std::string& clientId, const std::string& deviceId) {
  return json{{"client_id", clientId}, {"scope", kScope}, {"device_id", deviceId}, {"device_model", "ytlr::"}}.dump();
}

std::string pollBody(const TvClientId& c, const std::string& deviceCode) {
  return json{{"client_id", c.id},
              {"client_secret", c.secret},
              {"code", deviceCode},
              {"grant_type", "http://oauth.net/grant_type/device/1.0"}}
      .dump();
}

std::string refreshBody(const TvClientId& c, const std::string& refreshToken) {
  return json{{"client_id", c.id},
              {"client_secret", c.secret},
              {"refresh_token", refreshToken},
              {"grant_type", "refresh_token"}}
      .dump();
}

namespace {

std::string errorOf(const json& j) {
  for (const char* k : {"error", "error_code"}) {
    auto it = j.find(k);
    if (it == j.end()) continue;
    if (it->is_string()) return it->get<std::string>();
    if (it->is_object()) return it->value("status", it->value("message", std::string("error")));
  }
  return {};
}

int intOf(const json& j, const char* k, int def) {
  auto it = j.find(k);
  if (it == j.end()) return def;
  if (it->is_number()) return it->get<int>();
  if (it->is_string()) return std::atoi(it->get<std::string>().c_str());
  return def;
}

}  // namespace

bool parseDeviceCode(const std::string& body, DeviceCode& out, std::string& error) {
  json j = json::parse(body, nullptr, false);
  if (!j.is_object()) {
    error = "YouTube sent an answer the app can't read";
    return false;
  }
  if (std::string e = errorOf(j); !e.empty()) {
    error = "YouTube refused the sign-in (" + e + ")";
    return false;
  }
  out = {};
  out.deviceCode = j.value("device_code", "");
  out.userCode = j.value("user_code", "");
  out.verificationUrl = j.value("verification_url", "");
  if (out.verificationUrl.empty()) out.verificationUrl = j.value("verification_uri", "");
  out.interval = std::max(1, intOf(j, "interval", 5));
  out.expiresIn = std::max(30, intOf(j, "expires_in", 1800));
  if (out.deviceCode.empty() || out.userCode.empty()) {
    error = "YouTube sent no code";
    return false;
  }
  if (out.verificationUrl.empty()) out.verificationUrl = "https://yt.be/activate";
  return true;
}

State parseToken(const std::string& body, YoutubeAccount& acct, int64_t now, std::string& error) {
  json j = json::parse(body, nullptr, false);
  if (!j.is_object()) {
    error = "YouTube sent an answer the app can't read";
    return State::Failed;
  }
  std::string e = errorOf(j);
  if (e == "authorization_pending") return State::Pending;
  if (e == "slow_down") return State::SlowDown;
  if (e == "access_denied") {
    error = "Sign-in was denied";
    return State::Denied;
  }
  if (e == "expired_token") {
    error = "The code expired";
    return State::Expired;
  }
  if (e == "invalid_grant") {
    error = "YouTube signed you out";
    return State::Revoked;
  }
  std::string access = j.value("access_token", "");
  if (!e.empty() || access.empty()) {
    error = "YouTube refused the sign-in" + (e.empty() ? std::string() : " (" + e + ")");
    return State::Failed;
  }
  acct.accessToken = access;
  acct.expiresAt = now + intOf(j, "expires_in", 3600);
  std::string refresh = j.value("refresh_token", "");
  if (!refresh.empty()) acct.refreshToken = refresh;
  if (acct.refreshToken.empty()) {
    error = "YouTube sent no refresh token";
    return State::Failed;
  }
  return State::Approved;
}

std::string accountJson(const YoutubeAccount& a) {
  return json{{"refresh_token", a.refreshToken},
              {"access_token", a.accessToken},
              {"expires_at", a.expiresAt},
              {"client_id", a.client.id},
              {"client_secret", a.client.secret},
              {"name", a.name},
              {"handle", a.handle},
              {"photo", a.photo}}
      .dump(1);
}

bool accountFrom(const std::string& text, YoutubeAccount& a) {
  json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return false;
  a = {};
  a.refreshToken = j.value("refresh_token", "");
  a.accessToken = j.value("access_token", "");
  a.expiresAt = j.value("expires_at", int64_t(0));
  a.client.id = j.value("client_id", "");
  a.client.secret = j.value("client_secret", "");
  a.name = j.value("name", "");
  a.handle = j.value("handle", "");
  a.photo = j.value("photo", "");
  if (!a.client.valid()) a.client = kKnownClient;
  return a.valid();
}

}  // namespace oauth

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

std::string hashKey(const std::string& text) {
  uint64_t h = 1469598103934665603ull;
  for (char c : text) {
    h ^= uint8_t(c);
    h *= 1099511628211ull;
  }
  char buf[20];
  std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
  return buf;
}

}  // namespace

YoutubeAuth::YoutubeAuth(std::string path, net::Transport* transport, bool networkAllowed)
    : path_(std::move(path)), transport_(transport), network_(networkAllowed) {
  std::ifstream f(path_);
  if (f) {
    std::stringstream ss;
    ss << f.rdbuf();
    YoutubeAccount a;
    if (oauth::accountFrom(ss.str(), a)) acct_ = a;
  }
}

YoutubeAuth::~YoutubeAuth() {
  *cancel_ = true;
  pool_.clear();
}

int64_t YoutubeAuth::now() const {
  if (clock) return clock();
  using namespace std::chrono;
  return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

bool YoutubeAuth::signedIn() const {
  std::lock_guard<std::mutex> lock(mu_);
  return acct_.valid();
}

YoutubeAccount YoutubeAuth::account() const {
  std::lock_guard<std::mutex> lock(mu_);
  YoutubeAccount a = acct_;
  a.refreshToken.clear();
  a.accessToken.clear();
  a.client = {};
  return a;
}

std::string YoutubeAuth::storeKey() const {
  std::lock_guard<std::mutex> lock(mu_);
  return acct_.valid() ? hashKey(acct_.refreshToken) : std::string();
}

std::string YoutubeAuth::notice() const {
  std::lock_guard<std::mutex> lock(mu_);
  return notice_;
}

void YoutubeAuth::clearNotice() {
  std::lock_guard<std::mutex> lock(mu_);
  notice_.clear();
}

void YoutubeAuth::changed() {
  ++version_;
  if (onChange) onChange();
}

bool YoutubeAuth::save(const YoutubeAccount& a) {
  bool ok = writePrivate(path_, oauth::accountJson(a));
  if (!ok) LOGW("youtube: could not save the account");
  return ok;
}

net::Response YoutubeAuth::post(const std::string& url, const std::string& body,
                                const std::vector<std::string>& headers) {
  net::Request r;
  r.method = "POST";
  r.url = url;
  r.headers = headers.empty() ? std::vector<std::string>{"Content-Type: application/json"} : headers;
  r.body = body;
  r.connectTimeoutMs = 5000;
  r.timeoutMs = 15000;
  r.cancel = cancel_;
  return transport_->send(r);
}

bool YoutubeAuth::requestCode(DeviceCode& out, std::string& error) {
  if (!network_) {
    error = "Network is off";
    return false;
  }
  TvClientId client;
  {
    std::lock_guard<std::mutex> lock(mu_);
    client = client_;
  }
  if (!client.valid()) {
    // The TV page names its script; the script holds the pair.
    std::vector<std::string> tvHeaders = {std::string("User-Agent: ") + innertube::kTvClient.userAgent,
                                          "Referer: https://www.youtube.com/tv", "Accept-Language: en-US"};
    net::Request page;
    page.url = innertube::base() + "/tv";
    page.headers = tvHeaders;
    page.connectTimeoutMs = 5000;
    page.cancel = cancel_;
    net::Response res = transport_->send(page);
    std::string src = res.ok() ? oauth::tvScriptUrl(res.body) : std::string();
    if (!src.empty()) {
      net::Request script = page;
      script.url = src.rfind("https://", 0) == 0 ? src : innertube::base() + (src[0] == '/' ? "" : "/") + src;
      net::Response js = transport_->send(script);
      if (js.ok()) oauth::clientFromScript(js.body, client);
    }
    if (client.valid()) {
      LOGI("youtube: TV client id from the TV page%s",
           client.id == oauth::kKnownClient.id ? " (the known one)" : " (a new one)");
    } else {
      if (res.status == 0) {
        error = "Can't reach YouTube";
        return false;
      }
      LOGW("youtube: no client id on the TV page (%d), using the known one", res.status);
      client = oauth::kKnownClient;
    }
    std::lock_guard<std::mutex> lock(mu_);
    client_ = client;
  }
  net::Response res = post(innertube::base() + "/o/oauth2/device/code", oauth::deviceCodeBody(client.id, uuid4()));
  if (res.status == 0) {
    error = "Can't reach YouTube";
    return false;
  }
  if (!oauth::parseDeviceCode(res.body, out, error)) {
    LOGW("youtube: device code answered %d: %s", res.status, error.c_str());
    return false;
  }
  LOGI("youtube: sign-in code ready, polling every %d s for %d s", out.interval, out.expiresIn);
  return true;
}

oauth::State YoutubeAuth::poll(const DeviceCode& code, std::string& error) {
  if (!network_) {
    error = "Network is off";
    return oauth::State::Failed;
  }
  TvClientId client;
  {
    std::lock_guard<std::mutex> lock(mu_);
    client = client_.valid() ? client_ : oauth::kKnownClient;
  }
  net::Response res = post(innertube::base() + "/o/oauth2/token", oauth::pollBody(client, code.deviceCode));
  if (res.status == 0) {
    error = "Can't reach YouTube";
    return oauth::State::Pending;  // try again at the next poll
  }
  YoutubeAccount a;
  a.client = client;
  oauth::State st = oauth::parseToken(res.body, a, now(), error);
  if (st != oauth::State::Approved) {
    if (st != oauth::State::Pending && st != oauth::State::SlowDown)
      LOGW("youtube: sign-in ended: %s", error.c_str());
    return st;
  }
  fetchAccountInfo(a.accessToken, a);
  save(a);
  {
    std::lock_guard<std::mutex> lock(mu_);
    acct_ = a;
    notice_.clear();
  }
  LOGI("youtube: signed in%s", a.name.empty() ? "" : " (account name known)");
  changed();
  return st;
}

bool YoutubeAuth::fetchAccountInfo(const std::string& accessToken, YoutubeAccount& into) {
  net::Response res = post(innertube::endpointUrl("account/accounts_list"), innertube::accountsListBody(),
                           innertube::tvHeaders(accessToken));
  std::string name, handle, photo;
  if (!res.ok() || !innertube::parseAccount(res.body, name, handle, photo)) {
    LOGW("youtube: account list answered %d", res.status);
    return false;
  }
  into.name = name;
  into.handle = handle;
  into.photo = photo;
  return true;
}

void YoutubeAuth::loadAccountInfo() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (!acct_.valid() || !acct_.name.empty() || !network_) return;
  }
  pool_.post([this] {
    std::string token, error;
    if (accessToken(token, error) != Token::Ok) return;
    YoutubeAccount info;
    if (!fetchAccountInfo(token, info)) return;
    YoutubeAccount a;
    {
      std::lock_guard<std::mutex> lock(mu_);
      if (!acct_.valid()) return;
      acct_.name = info.name;
      acct_.handle = info.handle;
      acct_.photo = info.photo;
      a = acct_;
    }
    save(a);
    changed();
  });
}

YoutubeAuth::Token YoutubeAuth::accessToken(std::string& out, std::string& error) {
  std::lock_guard<std::mutex> one(refreshMu_);  // one refresh at a time
  YoutubeAccount a;
  {
    std::lock_guard<std::mutex> lock(mu_);
    a = acct_;
  }
  if (!a.valid()) {
    error = "Not signed in to YouTube";
    return Token::None;
  }
  int64_t t = now();
  if (!a.accessToken.empty() && t < a.expiresAt - 60) {
    out = a.accessToken;
    return Token::Ok;
  }
  if (!network_) {
    error = "Network is off";
    return Token::Unreachable;
  }
  net::Response res = post(innertube::base() + "/o/oauth2/token", oauth::refreshBody(a.client, a.refreshToken));
  if (res.status == 0) {
    error = "Can't reach YouTube";
    return Token::Unreachable;
  }
  oauth::State st = oauth::parseToken(res.body, a, t, error);
  if (st == oauth::State::Revoked) {
    drop("YouTube signed you out. Sign in again to see your feeds.");
    return Token::Revoked;
  }
  if (st != oauth::State::Approved) {
    LOGW("youtube: token refresh answered %d: %s", res.status, error.c_str());
    return Token::Failed;
  }
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (acct_.refreshToken != a.refreshToken) {  // signed out meanwhile
      error = "Not signed in to YouTube";
      return Token::None;
    }
    acct_.accessToken = a.accessToken;
    acct_.expiresAt = a.expiresAt;
    a = acct_;
  }
  save(a);
  LOGI("youtube: access token refreshed");
  out = a.accessToken;
  return Token::Ok;
}

void YoutubeAuth::refused(const std::string& token) {
  std::lock_guard<std::mutex> lock(mu_);
  if (acct_.accessToken == token) acct_.expiresAt = 0;
}

void YoutubeAuth::drop(const std::string& why) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (!acct_.valid()) return;
    acct_ = {};
    notice_ = why;
  }
  ::unlink(path_.c_str());
  LOGW("youtube: account gone: %s", why.c_str());
  changed();
}

void YoutubeAuth::signOut() {
  YoutubeAccount a;
  {
    std::lock_guard<std::mutex> lock(mu_);
    a = acct_;
    acct_ = {};
    notice_.clear();
  }
  ::unlink(path_.c_str());
  if (!a.valid()) return;
  LOGI("youtube: signed out");
  changed();
  if (!network_) return;
  // Revoking ends the grant on Google's side too; nothing waits for it.
  pool_.post([this, token = a.refreshToken] {
    net::Response res = post(innertube::base() + "/o/oauth2/revoke?token=" + net::urlEncode(token), "",
                             {"Content-Type: application/x-www-form-urlencoded"});
    LOGI("youtube: token revoke answered %d", res.status);
  });
}

}  // namespace mt::media
