// YouTube sign-in with a TV code, as the YouTube TV app (and SmartTube)
// does it: the app shows a code and yt.be/activate, the user enters the
// code on a phone signed in to Google, and the app polls until the code is
// approved, denied or expired. No password and no browser in the headset.
//
// The OAuth client is the YouTube TV app's own. Its id and secret come
// from the TV page's script (youtube.com/tv, as YouTube.js reads them),
// with a known pair as the fallback (oauth::kKnownClient, the one place it
// is kept). Endpoints, all on www.youtube.com:
//   POST /o/oauth2/device/code   a device code and the user code to show
//   POST /o/oauth2/token         polled until approved; later, refreshes
//   POST /o/oauth2/revoke        on Sign out
//
// The refresh token, the client pair it belongs to, the current access
// token and the account's name live in <config>/youtube.json, mode 0600.
// The access token is refreshed a minute before it expires. A refresh
// answered with invalid_grant means the user revoked the app: the account
// goes away and notice() says so once.
//
// The token is only ever sent to InnerTube's TV client (innertube.h). It
// never goes to yt-dlp.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#include "core/tasks.h"
#include "net/http.h"

namespace mt::media {

struct TvClientId {
  std::string id, secret;
  bool valid() const { return !id.empty() && !secret.empty(); }
};

// What the sign-in page shows while it polls.
struct DeviceCode {
  std::string deviceCode;       // sent back when polling, never shown
  std::string userCode;         // "ABC-DEF-GHI"
  std::string verificationUrl;  // "https://yt.be/activate"
  int interval = 5;             // seconds between polls
  int expiresIn = 1800;         // seconds the code lasts
};

struct YoutubeAccount {
  std::string refreshToken, accessToken;
  int64_t expiresAt = 0;  // the access token's end, Unix seconds
  TvClientId client;      // the pair the refresh token belongs to
  std::string name, handle, photo;
  bool valid() const { return !refreshToken.empty(); }
};

namespace oauth {

extern const TvClientId kKnownClient;
extern const char* const kScope;

// The address of the TV page's main script (<script id="base-js" src=...>),
// empty if the page has none.
std::string tvScriptUrl(const std::string& tvPage);
// clientId:"...",<name>:"..." in that script.
bool clientFromScript(const std::string& script, TvClientId& out);
std::string deviceCodeBody(const std::string& clientId, const std::string& deviceId);
std::string pollBody(const TvClientId& c, const std::string& deviceCode);
std::string refreshBody(const TvClientId& c, const std::string& refreshToken);
bool parseDeviceCode(const std::string& body, DeviceCode& out, std::string& error);

enum class State { Pending, SlowDown, Approved, Denied, Expired, Revoked, Failed };
// A token answer (a poll or a refresh). Approved fills the tokens and
// the expiry (`now` plus expires_in); a refresh answer has no refresh
// token and keeps the one `acct` has.
State parseToken(const std::string& body, YoutubeAccount& acct, int64_t now, std::string& error);

std::string accountJson(const YoutubeAccount& a);
bool accountFrom(const std::string& text, YoutubeAccount& a);

}  // namespace oauth

class YoutubeAuth {
 public:
  // `path` is <config>/youtube.json. `transport` must outlive it.
  YoutubeAuth(std::string path, net::Transport* transport, bool networkAllowed);
  ~YoutubeAuth();
  YoutubeAuth(const YoutubeAuth&) = delete;
  YoutubeAuth& operator=(const YoutubeAuth&) = delete;

  bool signedIn() const;
  // The account without its tokens.
  YoutubeAccount account() const;
  // A short key for the account's stored answers (changes with each
  // sign-in), empty when signed out.
  std::string storeKey() const;
  // Goes up when the account comes, goes or gets its name.
  uint64_t version() const { return version_; }
  // Why the account went away on its own ("YouTube signed you out"),
  // until clearNotice().
  std::string notice() const;
  void clearNotice();
  // Any thread: the account changed (wake the main loop).
  std::function<void()> onChange;
  // Unix seconds; tests replace it.
  std::function<int64_t()> clock;

  // Worker thread: the TV client pair and a new code to show.
  bool requestCode(DeviceCode& out, std::string& error);
  // Worker thread: asks once whether the code was approved. Approved
  // saves the account and fetches its name and picture.
  oauth::State poll(const DeviceCode& code, std::string& error);

  enum class Token { Ok, None, Revoked, Unreachable, Failed };
  // Worker thread: an access token good for at least a minute, refreshed
  // when needed.
  Token accessToken(std::string& out, std::string& error);
  // InnerTube refused this token (401): the next accessToken() refreshes.
  void refused(const std::string& token);
  // Fetches the name and picture in the background when they are missing.
  void loadAccountInfo();
  // Forgets the account at once and revokes the token in the background.
  void signOut();
  bool waitIdle(int ms) { return pool_.waitIdle(ms); }

 private:
  int64_t now() const;
  bool save(const YoutubeAccount& a);
  void changed();
  void drop(const std::string& why);
  net::Response post(const std::string& url, const std::string& body, const std::vector<std::string>& headers = {});
  bool fetchAccountInfo(const std::string& accessToken, YoutubeAccount& into);

  std::string path_;
  net::Transport* transport_;
  bool network_;
  mutable std::mutex mu_;
  std::mutex refreshMu_;
  YoutubeAccount acct_;   // under mu_
  TvClientId client_;     // under mu_: the pair for codes from this run
  std::string notice_;    // under mu_
  std::atomic<uint64_t> version_{1};
  std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
  TaskPool pool_{1, "mt-ytauth"};  // last: its thread stops before the members it uses go
};

}  // namespace mt::media
