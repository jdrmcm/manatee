// Seerr: the request service. The session file, the link steps (Seerr's
// Jellyfin Quick Connect, approved by this app with its own Jellyfin
// session), and SeerrRepository, which LibraryRepository merges into the
// library's answers.
//
// Seerr sessions are express-session cookies (connect.sid, 30 days). A
// request with an expired cookie gets 403; the repository checks
// /auth/me, links again in the background with the Jellyfin session if it
// can, and repeats the request once.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/tasks.h"
#include "media/cache_store.h"
#include "media/image_loader.h"
#include "media/repository.h"
#include "media/server_address.h"
#include "media/session.h"
#include "net/http.h"

namespace mt::media {

struct SeerrSession {
  std::string url;             // the main address, no trailing slash
  std::string localUrl;        // optional address on the home network
  std::string fingerprint;     // seerrFingerprint() of the main address, at link time
  std::string cookie;          // "connect.sid=..."
  std::string apiKey;          // used instead of a cookie
  int userId = 0;              // Seerr's user id (sent as X-API-User with a key)
  std::string jellyfinUserId;  // the Jellyfin user it belongs to
  std::string version;
  bool imageProxy = false;      // Seerr caches TMDB artwork (/imageproxy)
  bool partialRequests = true;  // seasons can be asked for one by one
  bool valid() const { return !url.empty() && (!cookie.empty() || !apiKey.empty()); }
};

bool loadSeerrSession(const std::string& path, SeerrSession& out);
bool saveSeerrSession(const std::string& path, const SeerrSession& s);  // mode 0600
// The development session file's seerr_url with seerr_cookie or
// seerr_api_key. False when neither key is there.
bool loadDevSeerr(const std::string& path, SeerrSession& out);
// seerr_url from the development session file, for the address field.
std::string devSeerrUrl(const std::string& path);

// ---- Link steps. Blocking; run them off the main thread.

struct SeerrServer {
  bool ok = false;
  std::string url, version, error;
  bool quickConnect = false;  // Jellyfin login with Quick Connect (Seerr 3.4 and later)
  bool partialRequests = true, imageProxy = false;
  std::string fingerprint;  // seerrFingerprint() of its public settings
};
// Checks /api/v1/status and /api/v1/settings/public (no session needed).
SeerrServer probeSeerr(net::Transport& t, const std::string& typed);
// Likely Seerr addresses next to a Jellyfin address, best first.
std::vector<std::string> guessSeerrUrls(const std::string& jellyfinUrl);

struct SeerrCode {
  bool ok = false;
  std::string code, secret, error;
};
SeerrCode seerrQuickConnectInitiate(net::Transport& t, const std::string& url);
// 1 approved, 0 still waiting, -1 failed or expired.
int seerrQuickConnectCheck(net::Transport& t, const std::string& url, const std::string& secret);
// Turns an approved secret into a Seerr session.
bool seerrQuickConnectFinish(net::Transport& t, const SeerrServer& server, const std::string& secret,
                             SeerrSession& out, std::string& error);
// Approves a Quick Connect code as the signed-in Jellyfin user
// (POST /QuickConnect/Authorize).
bool jellyfinAuthorize(net::Transport& t, const Session& jf, const std::string& code, std::string& error);
// The whole link with no one typing: Seerr asks Jellyfin for a code, this
// app approves it with `jf`, Seerr signs in. On failure `code` and `secret`
// hold the Seerr code if one was made, for approving by hand.
bool linkSeerr(net::Transport& t, const SeerrServer& server, const Session& jf, SeerrSession& out,
               std::string& error, SeerrCode* code = nullptr);
// An API key, acting as the Seerr user linked to `jellyfinUserId`.
bool seerrApiKeyLink(net::Transport& t, const SeerrServer& server, const std::string& key,
                     const std::string& jellyfinUserId, SeerrSession& out, std::string& error);

// ---- Repository

class SeerrRepository {
 public:
  SeerrRepository(SeerrSession s, CacheStore* store, net::Transport* transport, MainQueue* main, int threads = 4);
  ~SeerrRepository();

  // Worker thread: makes a new session when the old one expired. Returns
  // false if it cannot.
  std::function<bool(SeerrSession&)> relink;
  // Main thread: the session changed (save it) or is gone (null).
  std::function<void(const SeerrSession*)> onSession;
  // Worker thread: a request to this address got no answer.
  std::function<void(const std::string&)> onNetError;
  // The main and local addresses and which one is in use.
  std::shared_ptr<ServerBase> base() const { return base_; }

  void discover(Callback<std::vector<Row>> cb);
  void search(const std::string& text, Callback<std::vector<Item>> cb);
  // Details of a movie or show by TMDB id.
  void item(ItemKind kind, const std::string& tmdbId, Callback<Item> cb);
  void seasons(const std::string& tmdbId, Callback<std::vector<Item>> cb);
  void episodes(const std::string& tmdbId, int season, Callback<std::vector<Item>> cb);
  // Rotten Tomatoes and IMDb ratings of a movie or show.
  void ratings(ItemKind kind, const std::string& tmdbId, Callback<Ratings> cb);
  // Titles TMDB recommends after this one.
  void recommended(ItemKind kind, const std::string& tmdbId, Callback<std::vector<Item>> cb);
  // A person by TMDB id, and their films and shows.
  void person(const std::string& tmdbId, Callback<Item> cb);
  void credits(const std::string& tmdbId, Callback<std::vector<Item>> cb);
  // The user's requests, newest first, with titles and artwork.
  void requests(Callback<std::vector<Item>> cb);
  void access(Callback<RequestAccess> cb);
  // Movie, or show with `seasons` (empty: all).
  void request(const Item& item, const std::vector<int>& seasons, Callback<RequestOutcome> cb);

  ImageRequest image(const ImageRef& ref, int width) const;
  bool busy() const { return !pool_.idle(); }
  bool signedOut() const { return signedOut_; }
  // Goes up after a request is made.
  uint64_t version() const { return version_; }

 private:
  net::Response send(const std::string& method, const std::string& path, const std::string& body = {},
                     int timeoutMs = 10000);
  // GET with the store first; a failed refresh resends the stored answer
  // marked stale.
  template <class T>
  void cachedGet(const std::string& key, std::function<bool(T&)> fetch, std::function<void(T&)> markStale,
                 Callback<T> cb);
  template <class T>
  void deliver(const Callback<T>& cb, Result<T> r);
  bool fetchItem(ItemKind kind, const std::string& tmdbId, Item& out, std::string* rawTv = nullptr);
  SeerrSession session() const;

  mutable std::mutex mu_;
  SeerrSession s_;  // under mu_ (relinking replaces it); its url is the main address
  std::shared_ptr<ServerBase> base_;
  std::mutex relinkMu_;
  CacheStore* store_;
  net::Transport* transport_;
  MainQueue* main_;
  std::atomic<bool> signedOut_{false};
  std::atomic<uint64_t> version_{1};
  std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  mutable TaskPool pool_;  // last: its threads stop before the members they use go
};

}  // namespace mt::media
