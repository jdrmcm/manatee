// The library browser: a stack of screens drawn into one panel that the app
// shows on the big screen. Screens push and pop with a short slide and fade;
// back always pops one level. Data comes from the repository; screens show
// what is cached at once and update when fresh data arrives.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/qr.h"
#include "core/tasks.h"
#include "media/local_files.h"
#include "media/repository.h"
#include "media/seerr.h"
#include "media/session.h"
#if MANATEE_YOUTUBE
#include "media/innertube.h"
#include "media/lounge.h"
#include "media/media_tools.h"
#include "media/youtube_repository.h"
#endif
#include "net/http.h"
#include "scene/anchor.h"
#include "scene/layers.h"
#include "ui/focus.h"
#include "ui/panel.h"
#include "ui/widgets.h"

namespace mt {
class StillCache;
}

namespace mt::browse {

// What the browser needs from the app.
class BrowserHost {
 public:
  virtual ~BrowserHost() = default;
  virtual media::Repository* repo() = 0;  // null while signed out
  virtual net::Transport& transport() = 0;
  virtual MainQueue& mainQueue() = 0;
  virtual const std::string& deviceId() = 0;
  virtual void play(const media::Item& item, bool fromStart) = 0;
  // Plays `item` from `seconds` in (a chapter).
  virtual void playFrom(const media::Item& item, double seconds) { play(item, seconds <= 0); }
  virtual void signedIn(const media::Session& s) = 0;
  virtual void signOut() = 0;
  // Sign in over the offline library (back returns to it).
  virtual void signIn() = 0;
  // The welcome page led somewhere: start on home from now on.
  virtual void welcomeSeen() {}
  // Plays a video file on the headset (the Files page).
  virtual void playFile(const std::string& path) {}
  // Where the Files page looks: Videos, then cards and USB drives.
  virtual std::vector<media::LocalPlace> localPlaces() const { return {}; }
  // Stills of the videos there, null for none, and the layout picked for a
  // file in the player ("" for none).
  virtual StillCache* stills() { return nullptr; }
  virtual std::string pickedLayout(const std::string& path) const { return {}; }
  virtual double now() const = 0;
  // The Jellyfin session (for approving Seerr's code), null if none.
  virtual const media::Session* jellyfinSession() const { return nullptr; }
  // Seerr linked: keep the session and use it.
  virtual void seerrLinked(const media::SeerrSession& s) {}
  // Seerr addresses to offer in the link step, best first.
  virtual std::vector<std::string> seerrAddresses() const { return {}; }

  // Main and local addresses of Jellyfin and Seerr (the Server page).
  struct Addresses {
    std::string jellyfin, jellyfinLocal, seerr, seerrLocal;
    bool jellyfinOnLocal = false, seerrOnLocal = false;
    bool seerrLinked = false;
    bool online = false;
    std::string serverId;  // what the local Jellyfin address must answer with
  };
  virtual Addresses addresses() const { return {}; }
  // Goes up when the addresses or the one in use change.
  virtual uint64_t addressesVersion() const { return 0; }
  // Saves new addresses. A new main address must answer as the same server
  // first. `done` runs on the main thread with an error, or empty.
  virtual void setAddresses(const Addresses& a, std::function<void(const std::string&)> done) {
    if (done) done("Not available");
  }
#if MANATEE_YOUTUBE
  // yt-dlp and Deno (version, update), null if the app has none.
  virtual media::MediaTools* mediaTools() { return nullptr; }
#endif
  // The system clipboard's text, empty when there is none (XR).
  virtual std::string clipboardText() { return {}; }
  // Why the last try to play `itemId` failed, empty if it did not (or it
  // was not the last thing played).
  virtual std::string playError(const std::string& itemId) const { return {}; }

  // What the Settings page shows and changes. Each is remembered.
  struct Prefs {
    std::string accent;
    Placement placement = Placement::Follow;
    bool plane = false;
    bool rayTilt = false;
    // The environment's id and the ones to pick from (id, name), Void
    // first; passthrough on top of it; dimming while a film plays.
    std::string environment = "void";
    std::vector<std::pair<std::string, std::string>> environments;
    bool passthrough = false;
    bool passthroughAvailable = false;
    bool environmentDim = true;
    bool backgroundDownloads = true;  // downloads go on after the app closes
    bool finishOnCharger = false;     // and keep the headset awake on the charger
#if MANATEE_YOUTUBE
    bool youtubeCookies = false;      // retry blocked videos with Firefox's cookies
#endif
  };
  virtual Prefs prefs() const { return {}; }
  // Goes up when any of them change, here or on the quick bar.
  virtual uint64_t prefsVersion() const { return 0; }
  virtual void setAccent(const std::string& id) {}
  virtual void setPlacement(Placement p) {}
  virtual void setPlaneMode(bool on) {}
  virtual void setRayTilt(bool on) {}
  virtual void setEnvironment(const std::string& id) {}
  virtual void setPassthrough(bool on) {}
  virtual void setEnvironmentDim(bool on) {}
  virtual void setBackgroundDownloads(bool on) {}
  virtual void setFinishOnCharger(bool on) {}
#if MANATEE_YOUTUBE
  virtual void setYoutubeCookies(bool on) {}
#endif
  // Unix seconds since when downloads that finished count as done in the
  // background (the app last handed its queue over), 0 if none.
  virtual int64_t backgroundSince() const { return 0; }
  // The Downloads tab showed them: stop counting.
  virtual void backgroundSeen() {}

  // Goes up when the casting, Jellyfin cast or AirPlay status changes.
  virtual uint64_t castVersion() const { return 0; }

#if MANATEE_YOUTUBE
  // Casting from the phone's YouTube app (media/lounge.h).
  struct CastStatus {
    bool available = false;  // this run can be a cast target (online)
    bool allowed = true;     // Settings, Casting from phones
    bool linked = false;     // a phone linked with the code
    bool bound = false;      // the session with YouTube is open
    std::vector<std::string> phones;  // connected now
    std::string error;
  };
  virtual CastStatus castStatus() const { return {}; }
  virtual media::Lounge* lounge() { return nullptr; }
  virtual void setCasting(bool on) {}
  // Drops the pairing: every linked phone has to link again.
  virtual void forgetPhones() {}
  // The Link with TV code page is open: hold the session even before a
  // phone has linked.
  virtual void castLinkOpen(bool open) {}
#endif

  // Casting from the Jellyfin apps ("Play on", media/jellyfin_remote.h).
  // Its changes also move castVersion().
  struct JellyfinCast {
    bool available = false;  // this run can be a cast target (online)
    bool allowed = true;     // Settings, Allow casting from Jellyfin apps
    bool signedIn = false;
    bool connected = false;  // the server's socket is open
    std::string error;
  };
  virtual JellyfinCast jellyfinCast() const { return {}; }
  virtual void setJellyfinCasting(bool on) {}

  // AirPlay from an iPhone or iPad (media/airplay.h). Its changes also move
  // castVersion().
  struct AirplayStatus {
    bool available = false;  // this run can receive (not offline)
    bool allowed = false;    // Settings, AirPlay
    bool installed = false;  // UxPlay was found
    bool running = false;
    bool mirroring = false;
    std::string error;
  };
  virtual AirplayStatus airplayStatus() const { return {}; }
  virtual void setAirplay(bool on) {}
};

class Browser;

// One full-panel page.
class Screen {
 public:
  explicit Screen(Browser& b);
  virtual ~Screen();
  Screen(const Screen&) = delete;
  Screen& operator=(const Screen&) = delete;

  // Builds the node tree under root(). Called once, before the first frame.
  virtual void build() = 0;
  // Where focus goes when the screen first shows.
  virtual ui::Node* initialFocus() = 0;
  // Came back to the top of the stack after a pop.
  virtual void resumed() {}
  // Played state or resume points changed (after playback, a watched
  // toggle): fetch again. Called on the top screen only.
  virtual void refresh() {}
  // Back pressed: true if the screen handled it (closed a popup).
  virtual bool back() { return false; }
  virtual void update(float dt) {}
  // Playback that started from this page ended; `item` is what played
  // last (Up Next may have moved on to the next episode).
  virtual void played(const media::Item& item) {}
  // A show page: the series id, else empty.
  virtual std::string seriesPage() const { return {}; }
  // A show page: select the season and focus the episode.
  virtual void focusEpisode(const std::string& seasonId, const std::string& episodeId) {}
  // Text from a hardware keyboard.
  virtual void text(const std::string& s) {}
  virtual void erase() {}
  // Root for focus and pointer hits: a popup while one is open.
  virtual ui::Node* focusRoot() { return root(); }
  virtual bool wantsText() const { return false; }

  ui::Node* root() const { return root_; }
  Browser& browser() { return b_; }
  media::Repository* repo();
  // Focus to restore when the screen comes back.
  ui::Node* savedFocus = nullptr;
  bool built = false;
  uint64_t dataVersion = 0;  // repository user data version last shown

 protected:
  Browser& b_;
  ui::Node* root_ = nullptr;
  AliveToken alive_ = makeAlive();
};

class Browser : public ui::NodeObserver {
  friend class Screen;

 public:
  static constexpr int kWidth = 1920, kHeight = 1080;

  Browser(BrowserHost* host, ui::FocusManager* focus);
  ~Browser();

  ui::Panel panel{kWidth, kHeight};
  BrowserHost& host() { return *host_; }
  ui::FocusManager& focus() { return *focus_; }

  void push(std::unique_ptr<Screen> s);
  // Back one level. False at the root (nothing above to go back to).
  bool back();
  // Swaps the top screen for `s` (one episode page for the next): back
  // goes where the old one would have gone.
  void replaceTop(std::unique_ptr<Screen> s);
  // Pops every screen above `s` at once. False if `s` is not below the top.
  bool backTo(Screen* s);
  // Drops every screen and shows `s` alone.
  void reset(std::unique_ptr<Screen> s);
  Screen* top() const { return stack_.empty() ? nullptr : stack_.back().get(); }
  size_t depth() const { return stack_.size(); }

  void showHome();
  void showSignIn();
  // First run: the welcome page alone.
  void showWelcome();
  // Video files on the headset (browse/files_screen.cpp).
  void openFiles();
  // How to mirror an iPhone over AirPlay.
  void openAirplay();
  void openItem(const media::Item& item);
  // An episode's page in place of the episode page on top.
  void replaceItem(const media::Item& item);
  // The show of `episode`, on its season with the episode focused: the
  // show page below in the stack if there is one, else a new one.
  void openShow(const media::Item& episode);
  // Tells the top screen what played last.
  void playbackEnded(const media::Item& item);
  void openLibrary(const media::Item& library);
  // Someone in the cast or crew; `backdrop` (the title they came from)
  // dims behind their page.
  void openPerson(const media::Person& person, const media::ImageRef& backdrop = {});
  void openSearch();
  // The downloads view; with a show, only that show's downloads.
  void openDownloads(const media::Item* show = nullptr);
  void openRequests();
  // The Link Seerr step over the current page (back or Skip returns).
  void openLinkSeerr();
  void openServer();
  // Play or download a pasted address (from the downloads view).
  void openMediaUrl();
  void openSettings();
  // The licences of the program and what it includes, with its source.
  void openLicences();
#if MANATEE_YOUTUBE
  // YouTube: the tab, its search, a video's page, a channel's page.
  // openItem() opens the last two for "yt:" and "ytc:" ids.
  void openYoutube();
  void openYoutubeSearch();
  void openVideo(const media::Item& video);
  void openChannel(const media::Item& channel);
  // A video's comments; `info` from its page (empty: asks YouTube).
  void openComments(const media::Item& video, const media::YtCommentsInfo& info = {});
  // Sign in to YouTube with a TV code; one of the account's feeds as a
  // grid; a playlist's page (openItem() opens it for "ytp:" ids).
  void openYoutubeSignIn();
  // Link with TV code: the pairing code for the phone's YouTube app.
  void openYoutubeLink();
  void openFeed(media::YtFeedKind kind);
  void openPlaylist(const media::Item& playlist);
#endif

  // Animates transitions and the active screen. Returns true while moving.
  bool update(float dt, FontSystem& fonts);
  ui::Node* focusRoot() const;
  ui::Node* defaultFocus();
  void restoreFocus();

  // Fades the whole browser to black (playback starting) or back.
  void setBlackout(float target, bool snap = false);
  float blackout() const { return blackout_.value; }
  // Spinner while a stream opens.
  void setLoading(bool on);
  bool loading() const { return loading_; }

  bool wantsText() const { return top() && top()->wantsText(); }
  void text(const std::string& s);
  void erase();

  void nodeDestroyed(ui::Node* n) override;

 private:
  class Root;
  class ScreenRoot;
  void startTransition(bool forward);
  ui::Node* makeScreenRoot();
  void dropScreenRoot(ui::Node* n);

  BrowserHost* host_;
  ui::FocusManager* focus_;
  Root* rootNode_ = nullptr;
  std::vector<std::unique_ptr<Screen>> stack_;
  std::unique_ptr<Screen> leaving_;  // popped, still fading out
  Screen* covered_ = nullptr;        // pushed over, still fading out
  ui::Tween transition_;
  bool forward_ = true;
  ui::Smoothed blackout_{0, 0.09f};
  bool loading_ = false;
  float spin_ = 0;
};

// Shared look for browser pages: names for the page tokens in ui/theme.h.
namespace look {
constexpr float kSide = 96;  // page side padding
inline Color bg() { return ui::theme().page; }
constexpr int kHero = ui::type::kPageHero, kTitle = ui::type::kPageTitle, kRowTitle = ui::type::kSection,
              kBody = ui::type::kPageBody, kMeta = ui::type::kPageMeta, kSmall = ui::type::kPageSmall;
// Image sizes asked of the server, rounded to a few widths so the disk
// cache gets hits across screens.
int bucketWidth(float px);
}  // namespace look

// Focusable pill with an icon and/or label, for page actions (Play,
// filter pills, tabs). Primary is light with dark text (Play), Secondary
// and Pill a quiet frosted fill, Tab bare until chosen. A Choice is one
// option of a set: the selected one is filled with the accent.
class ActionButton : public ui::Node {
 public:
  enum class Kind { Primary, Secondary, Pill, Tab, Choice };
  ActionButton(ui::Icon icon, std::string label, Kind kind = Kind::Secondary);
  void setLabel(const std::string& l);
  void setIcon(ui::Icon i) { icon_ = i; invalidate(); }
  void setSelected(bool s) { if (s != selected_) { selected_ = s; invalidate(); } }
  // 0..1 bar along the bottom (resume progress), negative for none.
  void setProgress(float p) { if (p != progress_) { progress_ = p; invalidate(); } }
  // 0..1 ring around the icon (download progress), negative for none.
  void setRing(float p) { if (p != ring_) { ring_ = p; invalidate(); } }
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;

 private:
  void drawButton(Painter& p);
  ui::Icon icon_;
  std::string label_;
  Kind kind_;
  bool selected_ = false;
  float progress_ = -1;
  float ring_ = -1;
  ShapedText shaped_;
  bool shapedValid_ = false;
};

// Popup list over a screen (sort, genre, year, watched). Closed by back or
// by picking an entry.
class Popup : public ui::Box {
 public:
  // `details` adds a second line under each option (may be shorter).
  Popup(const std::string& title, const std::vector<std::string>& options, int selected,
        std::function<void(int)> onPick, const std::vector<std::string>& details = {});
  ui::Node* selectedNode() const { return selectedNode_; }
  // Changes the second line of option `i`.
  void setDetail(int i, const std::string& detail);

 private:
  ui::Node* selectedNode_ = nullptr;
  std::vector<ui::ListItem*> items_;
};

// A QR code on a white square with its quiet zone (a dark square while
// the text is empty).
class QrView : public ui::Node {
 public:
  void setText(const std::string& s);
  void drawSelf(Painter& p) override;

 private:
  std::string text_;
  qr::Code code_;
};

// Indeterminate spinner (arc that turns).
void drawSpinner(Painter& p, Vec2 center, float radius, float phase, Color c);

}  // namespace mt::browse
