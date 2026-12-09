// Settings: the accent, the screen (placement, plane mode, ray tilt), the
// surroundings (environment, dimming, passthrough), YouTube (the account,
// linked phones and casting, yt-dlp, the cookies fallback; only with
// MANATEE_YOUTUBE), about (the source code and licences), the server
// (addresses, Seerr, sign out, casting from the Jellyfin apps), playback
// (each library's default audio and subtitles), downloads after the app
// closes, and AirPlay screen mirroring. Grouped lists in two columns, as
// on a TV: a row per setting, its value on the right, a chevron where it
// opens a list or a page. The page scrolls when focus moves below the fold.
// Everything here is also reachable where it is used (the quick bar, a
// library's page); this is the place to find it all at once.
#include <cmath>

#include "browse/screens.h"
#include "browse/track_choice.h"
#include "media/tracks.h"
#if MANATEE_YOUTUBE
#include "browse/youtube_look.h"
#include "media/media_tools.h"
#endif

namespace mt::browse {

using namespace ui;

namespace {

constexpr float kColumn = 820;  // width of each column

// Dims the page and holds a popup at a position.
class Scrim : public Node {
 public:
  void drawSelf(Painter& p) override { p.rect(frame, 0, Color::hex(0x00000099)); }
};

// One accent option: a filled circle. The current one carries a check;
// the ray lifts it, keyboard focus rings it.
class Swatch : public Node {
 public:
  explicit Swatch(Color c) : color_(c) {
    focusable = true;
    width = height = 72;
  }
  void setSelected(bool s) {
    if (s != selected_) {
      selected_ = s;
      invalidate();
    }
  }
  void drawSelf(Painter& p) override {
    Look k = lookOf(*this);
    float scale = 1.0f + 0.12f * k.lift - theme().pressDip * k.press;
    Vec2 c = frame.center();
    float r = 25 * scale;
    Rect disc{c.x - r, c.y - r, 2 * r, 2 * r};
    drawElevation(p, disc, r, k.lift);
    p.circle(c, r, color_);
    drawSheen(p, disc, r, k.lift);
    drawFlash(p, disc, r, k.press);
    if (selected_) {
      p.arc(c, r + 6, 2.5f, 0, kPi, Color::hex(0xFFFFFFB0));
      Color dark = Color::hex(0x101215FF), light = Color::hex(0xFFFFFFFF);
      drawIcon(p, Icon::Check, c, 28 * scale, contrast(color_, dark) >= contrast(color_, light) ? dark : light);
    }
    drawFocusRing(p, disc.inset(selected_ ? -6 : 0), r + (selected_ ? 6 : 0), k.focus);
  }

 private:
  Color color_;
  bool selected_ = false;
};

const char* placementNote(Placement p, bool plane) {
  switch (p) {
    case Placement::Follow:
      return plane ? "Stays where you put it, and comes back in front after the vehicle turns."
                   : "Stays where you put it. In plane mode it also comes back after the vehicle turns.";
    case Placement::Lock: return "Stays where you put it until you recenter.";
    case Placement::Pinned: return "Stays put as you look around, and glides back into view when you turn or walk away.";
  }
  return "";
}

class SettingsScreen : public Screen {
 public:
  explicit SettingsScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Stack;
    Node* page = root_->add<Node>();
    page->axis = Axis::Column;
    page->width = 1920;
    page->height = 1080;
    page->padding = Insets{look::kSide, 56, look::kSide, 0};
    page->gap = 28;
    page->add<Label>("Settings", look::kTitle, FontWeight::SemiBold);

    auto* body = page->add<ScrollList>();
    body->maxHeight = 1080 - 56 - 28 - 70;
    body->align = Align::Stretch;
    body->margin = 120;  // room for the line under a row and the group's note
    Node* columns = body->add<Node>();
    columns->axis = Axis::Row;
    columns->padding = Insets{0, 8, 0, 60};
    columns->gap = 1920 - 2 * look::kSide - 2 * kColumn;
    auto column = [&] {
      Node* c = columns->add<Node>();
      c->axis = Axis::Column;
      c->width = kColumn;
      c->gap = 40;
      c->align = Align::Stretch;
      return c;
    };
    Node* left = column();
    Node* right = column();
    buildAppearance(left);
    buildScreen(left);
#if MANATEE_YOUTUBE
    buildYoutube(left);
#endif
    buildAbout(left);
    buildServer(right);
    buildPlayback(right);
    buildDownloads(right);
    buildAirplay(right);

    prefsShown_ = b_.host().prefsVersion();
    addressesShown_ = b_.host().addressesVersion();
    syncPrefs();
    syncServer();
    syncJellyfinCast();
  }

  Node* initialFocus() override {
    if (popupScrim_) return popup_ ? popup_->selectedNode() : nullptr;
    for (auto& s : swatches_)
      if (s.id == b_.host().prefs().accent) return s.node;
    return swatches_.empty() ? nullptr : swatches_.front().node;
  }

  Node* focusRoot() override { return popupScrim_ ? popupScrim_ : root_; }

  bool back() override {
    if (popupScrim_) {
      closePopup();
      return true;
    }
    return false;
  }

  void resumed() override {
    syncServer();
    loadLibraries();
  }

  void update(float dt) override {
    if (uint64_t v = b_.host().prefsVersion(); v != prefsShown_) {
      prefsShown_ = v;
      syncPrefs();
    }
    if (uint64_t v = b_.host().addressesVersion(); v != addressesShown_) {
      addressesShown_ = v;
      syncServer();
    }
#if MANATEE_YOUTUBE
    if (auto* t = b_.host().mediaTools(); t && t->version() != toolsShown_) syncTools();
    if (auto* y = yt::youtube(repo()); y && y->version() != ytShown_) syncAccount();
    if (b_.host().castVersion() != castShown_) syncCast();
    if (confirmForget_ > 0) {
      confirmForget_ -= dt;
      if (confirmForget_ <= 0 || !castForget_->focused) {
        confirmForget_ = 0;
        syncCast();
      }
    }
    if (confirmYtOut_ > 0) {
      confirmYtOut_ -= dt;
      if (confirmYtOut_ <= 0 || !ytAccount_->focused) {
        confirmYtOut_ = 0;
        syncAccount();
      }
    }
#else
    if (b_.host().castVersion() != castShown_) {
      castShown_ = b_.host().castVersion();
      syncJellyfinCast();
      syncAirplay();
    }
#endif
    if (confirmOut_ > 0) {
      confirmOut_ -= dt;
      if (confirmOut_ <= 0 || !signOut_->focused) {
        confirmOut_ = 0;
        syncServer();
      }
    }
    // Seerr linked or signed in elsewhere (the link step returns here).
    if (media::Repository* r = repo()) {
      bool linked = r->requestsLinked(), in = r->signedIn();
      if (linked != linkedShown_ || in != signedInShown_) syncServer();
    }
  }

 private:
  // ---------------------------------------------------------------- layout

  Group* group(Node* col, const char* heading, const std::string& note = {}) {
    auto* g = col->add<Group>(kColumn, heading, note);
    g->revealTarget = false;
    return g;
  }

  // A row the page scrolls to whole when focus lands on it.
  Row* row(Group* g, const std::string& title, Row::Kind kind = Row::Kind::Chevron, Icon icon = Icon::None) {
    Row* r = g->addRow(title, kind, icon);
    r->revealTarget = true;
    return r;
  }

  // ---------------------------------------------------------------- sections

  void buildAppearance(Node* col) {
    Group* g = group(col, "Appearance");
    accentRow_ = row(g, "Accent", Row::Kind::Info);
    Node* grid = g->rows->add<Node>();
    grid->axis = Axis::Row;
    grid->gap = 14;
    grid->revealTarget = true;
    grid->padding = Insets{18, 0, 18, 14};
    for (auto& o : accentOptions()) {
      auto* s = grid->add<Swatch>(Color::hex(o.rgba));
      std::string id = o.id;
      s->onActivate = [this, id] { b_.host().setAccent(id); };
      swatches_.push_back({id, o.name, s});
    }
  }

  void buildScreen(Node* col) {
    Group* g = group(col, "Screen");
    placement_ = row(g, "Placement");
    placement_->onActivate = [this] { openPlacement(); };
    plane_ = row(g, "Plane mode", Row::Kind::Toggle);
    plane_->setSubtitle("Keeps the screen steady when tracking drifts in a car, train or plane.");
    plane_->onActivate = [this] { b_.host().setPlaneMode(!plane_->on()); };
    tilt_ = row(g, "Ray tilt", Row::Kind::Toggle);
    tilt_->setSubtitle("Controller rays point 30 degrees higher, to aim from your lap. A bumper also turns it on or off.");
    tilt_->onActivate = [this] { b_.host().setRayTilt(!tilt_->on()); };

    // The environment by name from a list (the quick bar's picker shows
    // pictures), dimming while a film plays, and passthrough over it.
    g = group(col, "Surroundings");
    env_ = row(g, "Environment");
    env_->onActivate = [this] { openEnvironments(); };
    envDim_ = row(g, "Dim during films", Row::Kind::Toggle);
    envDim_->onActivate = [this] { b_.host().setEnvironmentDim(!envDim_->on()); };
    pass_ = row(g, "Passthrough", Row::Kind::Toggle);
    pass_->setSubtitle("Shows the room around you through the headset's cameras, over the environment.");
    pass_->onActivate = [this] { b_.host().setPassthrough(!pass_->on()); };
  }

  // Downloads after the app closes (media/background.h): off, on, or on
  // and keeping the headset awake on the charger until they are done.
  void buildDownloads(Node* col) {
    Group* g = group(col, "Downloads");
    afterClosing_ = row(g, "After closing");
    afterClosing_->onActivate = [this] { openAfterClosing(); };
  }

  // AirPlay from an iPhone or iPad, through UxPlay (media/airplay.h).
  void buildAirplay(Node* col) {
    Group* g = group(col, "AirPlay",
                    "Mirror an iPhone or iPad from Control Center, Screen Mirroring, Manatee. Apps with DRM show black.");
    airplay_ = row(g, "Screen mirroring", Row::Kind::Toggle);
    airplay_->onActivate = [this] { b_.host().setAirplay(!airplay_->on()); };
    syncAirplay();
  }

  void syncAirplay() {
    if (!airplay_) return;
    BrowserHost::AirplayStatus a = b_.host().airplayStatus();
    std::string t = !a.available ? "Needs the network"
                    : !a.allowed ? ""
                    : !a.installed ? "UxPlay is missing"
                    : a.mirroring ? "Mirroring"
                    : a.running ? "Ready"
                    : a.error.empty() ? "Starting"
                                      : "Not running";
    airplay_->setSubtitle(t);
    airplay_->setOn(a.allowed);
  }

  void buildServer(Node* col) {
    Group* g = group(col, "Server");
    jellyfin_ = row(g, "Jellyfin");
    jellyfin_->onActivate = [this] {
      if (repo() && repo()->signedIn())
        b_.openServer();
      else
        b_.host().signIn();
    };
    seerr_ = row(g, "Seerr");
    seerr_->onActivate = [this] {
      media::Repository* r = repo();
      if (!r || !r->signedIn()) return;
      if (!r->requestsLinked() && !r->offline())
        b_.openLinkSeerr();
      else
        b_.openServer();
    };
    account_ = row(g, "Account", Row::Kind::Info);
    // Signing out takes two presses: the first asks.
    signOut_ = row(g, "Sign out", Row::Kind::Action);
    signOut_->onActivate = [this] {
      media::Repository* rp = repo();
      if (!rp || !rp->signedIn()) {
        b_.host().signIn();
        return;
      }
      if (confirmOut_ > 0) {
        b_.host().signOut();
      } else {
        confirmOut_ = 4;
        signOut_->setTitle("Sign out? Press again");
      }
    };

    // "Play on" from the Jellyfin apps.
    g = group(col, "Casting");
    jfCast_ = row(g, "Play from Jellyfin apps", Row::Kind::Toggle);
    jfCast_->onActivate = [this] { b_.host().setJellyfinCasting(!jfCast_->on()); };
  }

  void buildPlayback(Node* col) {
    libGroup_ = group(col, "Playback",
                      "Default audio and subtitles for each library. A track picked in the player is kept for that "
                      "show or movie.");
    loadLibraries();
  }

  // Where the source code is, and the licences of what the program
  // includes (the page behind Licences).
  void buildAbout(Node* col) {
    Group* g = group(col, "About",
                     "manatee " MANATEE_VERSION " is free software under the MIT License. The headset build also "
                     "includes FFmpeg and UxPlay under the GPL; Licences says where their source is.");
    std::string shown = MANATEE_SOURCE_URL;
    for (const char* scheme : {"https://", "http://"})
      if (shown.rfind(scheme, 0) == 0) shown = shown.substr(std::char_traits<char>::length(scheme));
    Row* src = row(g, "Source code");
    src->setValue(shown);
    src->onActivate = [this] { b_.openLicences(); };
    Row* lic = row(g, "Licences");
    lic->onActivate = [this] { b_.openLicences(); };
  }

#if MANATEE_YOUTUBE
  // The YouTube account (sign in or out), yt-dlp and Deno (versions,
  // Update), and the cookies fallback for videos that need an account.
  void buildYoutube(Node* col) {
    Group* g = group(col, "YouTube");
    ytAccount_ = row(g, "Account", Row::Kind::Chevron);
    // Signing out takes two presses: the first asks.
    ytAccount_->onActivate = [this] {
      auto* y = yt::youtube(repo());
      if (!y || !y->auth()) return;
      if (!y->signedIn()) {
        if (!y->online()) return;
        y->auth()->clearNotice();
        b_.openYoutubeSignIn();
        return;
      }
      if (confirmYtOut_ > 0) {
        confirmYtOut_ = 0;
        y->auth()->signOut();
        y->forgetAccount();
        syncAccount();
      } else {
        confirmYtOut_ = 4;
        ytAccount_->setValue("Sign out? Press again");
      }
    };

    // Casting from the phone's YouTube app.
    castLink_ = row(g, "Link a phone");
    castLink_->setValue("TV code");
    castLink_->onActivate = [this] { b_.openYoutubeLink(); };
    cast_ = row(g, "Allow phones", Row::Kind::Toggle);
    cast_->onActivate = [this] { b_.host().setCasting(!cast_->on()); };
    // Forgetting takes two presses: the first asks.
    castForget_ = row(g, "Forget phones", Row::Kind::Action);
    castForget_->danger = true;
    castForget_->onActivate = [this] {
      if (confirmForget_ > 0) {
        confirmForget_ = 0;
        b_.host().forgetPhones();
        syncCast();
      } else {
        confirmForget_ = 4;
        castForget_->setTitle("Forget them? Press again");
      }
    };

    tools_ = row(g, "yt-dlp", Row::Kind::Chevron, Icon::None);
    tools_->onActivate = [this] {
      if (auto* t = b_.host().mediaTools(); t && t->networkAllowed() && !t->status().updating) t->update();
    };

    cookies_ = row(g, "Use Firefox cookies", Row::Kind::Toggle);
    cookies_->setSubtitle("Retries age-restricted or members-only videos with your Firefox sign-in. Heavy use can "
                          "get that account blocked.");
    cookies_->onActivate = [this] { b_.host().setYoutubeCookies(!cookies_->on()); };
    syncTools();
    syncAccount();
    syncCast();
  }

  void syncCast() {
    BrowserHost::CastStatus c = b_.host().castStatus();
    castShown_ = b_.host().castVersion();
    std::string t;
    if (!c.available) {
      t = "Needs the network";
    } else if (!c.linked) {
      t = "No phone linked";
    } else if (!c.phones.empty()) {
      t = "Linked  \xC2\xB7  ";
      for (size_t i = 0; i < c.phones.size(); ++i) t += (i ? ", " : "") + c.phones[i];
      t += " connected";
    } else if (!c.allowed) {
      t = "Linked  \xC2\xB7  casting off";
    } else if (c.bound) {
      t = "Linked  \xC2\xB7  ready";
    } else {
      t = c.error.empty() ? "Linked  \xC2\xB7  connecting" : "Linked  \xC2\xB7  " + c.error;
    }
    castLink_->setSubtitle(t + ". Linked phones can send YouTube videos here and control them.");
    castLink_->setVisible(c.available);
    cast_->setOn(c.allowed);
    castForget_->setVisible(c.linked);
    if (confirmForget_ <= 0) castForget_->setTitle("Forget phones");
    syncJellyfinCast();
    syncAirplay();
  }
#endif

  void syncJellyfinCast() {
    if (!jfCast_) return;
    BrowserHost::JellyfinCast c = b_.host().jellyfinCast();
    std::string t = !c.available ? "Needs the network"
                    : !c.allowed ? "Lets the Jellyfin apps play things here (Play on)."
                    : !c.signedIn ? "Needs sign-in"
                    : c.connected ? "Ready"
                    : c.error.empty() ? "Connecting"
                                      : c.error;
    jfCast_->setSubtitle(t);
    jfCast_->setOn(c.allowed);
  }

#if MANATEE_YOUTUBE
  void syncAccount() {
    auto* y = yt::youtube(repo());
    media::YoutubeAuth* auth = y ? y->auth() : nullptr;
    ytShown_ = y ? y->version() : 0;
    if (!auth) {
      ytAccount_->setTitle("Not available in this build");
      ytAccount_->setValue("");
      ytAccount_->enabled = false;
      return;
    }
    bool in = auth->signedIn();
    media::YoutubeAccount a = auth->account();
    std::string text = !in              ? (auth->notice().empty() ? "Not signed in" : auth->notice())
                       : a.name.empty() ? "Signed in"
                                        : a.name;
    ytAccount_->setTitle(text);
    ytAccount_->setSubtitle(in ? a.handle : std::string());
    media::Repository* rp = repo();
    if (in && rp && !a.photo.empty())
      ytAccount_->setImage(rp->image({"web", media::ImageKind::Primary, a.photo, 0}, look::bucketWidth(48)));
    else
      ytAccount_->clearImage();
    // Signing in needs the network.
    if (confirmYtOut_ <= 0) ytAccount_->setValue(in ? "Sign out" : y->online() ? "Sign in" : "");
  }

  void syncTools() {
    media::MediaTools* t = b_.host().mediaTools();
    if (!t) {
      tools_->setSubtitle("Not available in this build");
      tools_->setValue("");
      return;
    }
    toolsShown_ = t->version();
    media::ToolsStatus st = t->status();
    std::string s;
    if (st.updating || st.checking) {
      s = st.message.empty() ? "Checking\xE2\x80\xA6" : st.message;
    } else {
      s = st.ytdlp.found() ? st.ytdlp.version : "Not installed";
      s += st.denoUsable ? "  \xC2\xB7  Deno " + st.deno.version : "  \xC2\xB7  no Deno (YouTube needs it)";
      if (!st.message.empty()) s += "  \xC2\xB7  " + st.message;
    }
    tools_->setSubtitle(s);
    tools_->setValue(!t->networkAllowed() || st.updating ? "" : st.ytdlp.found() ? "Update" : "Get yt-dlp");
  }
#endif

  // ---------------------------------------------------------------- state

  void syncPrefs() {
    BrowserHost::Prefs p = b_.host().prefs();
    for (auto& s : swatches_) {
      s.node->setSelected(s.id == p.accent);
      if (s.id == p.accent) accentRow_->setValue(s.name);
    }
    // Outside plane mode Follow does nothing: the screen is locked.
    Placement shown = p.placement == Placement::Follow && !p.plane ? Placement::Lock : p.placement;
    placementShown_ = shown;
    placement_->setValue(shown == Placement::Follow ? "Follow" : shown == Placement::Lock ? "Lock" : "Pinned");
    placement_->setSubtitle(placementNote(p.placement, p.plane));
    planeOn_ = p.plane;
    plane_->setOn(p.plane);
    tilt_->setOn(p.rayTilt);
    std::string envName = "Void";
    for (auto& [id, name] : p.environments)
      if (id == p.environment) envName = name;
    env_->setValue(envName);
    envDim_->setOn(p.environmentDim);
    pass_->setOn(p.passthrough && p.passthroughAvailable);
    if (pass_->enabled != p.passthroughAvailable) {
      pass_->enabled = p.passthroughAvailable;
      pass_->invalidate();
    }
    afterClosing_->setValue(!p.backgroundDownloads ? "Off" : p.finishOnCharger ? "Finish on charger" : "On");
    afterIndex_ = !p.backgroundDownloads ? 0 : p.finishOnCharger ? 2 : 1;
#if MANATEE_YOUTUBE
    cookies_->setOn(p.youtubeCookies);
#endif
  }

  void setState(Row* r, bool linked, bool onLocal, bool online, const std::string& main, const std::string& local) {
    r->valueAccent = false;
    if (!linked) {
      r->valueIcon = Icon::None;
      r->setValue("Not linked");
      r->setSubtitle("");
    } else if (!online) {
      r->valueIcon = Icon::Plane;
      r->setValue("Offline");
      r->setSubtitle(main);
    } else {
      r->valueIcon = onLocal ? Icon::Home : Icon::Globe;
      r->setValue(onLocal ? "Local" : "Public");
      r->valueAccent = onLocal;
      r->setSubtitle(onLocal ? local : main);
    }
    r->invalidate();
  }

  void syncServer() {
    media::Repository* r = repo();
    BrowserHost::Addresses a = b_.host().addresses();
    bool in = r && r->signedIn();
    linkedShown_ = r && r->requestsLinked();
    signedInShown_ = in;
    setState(jellyfin_, in, a.jellyfinOnLocal, a.online, a.jellyfin, a.jellyfinLocal);
    if (!in) jellyfin_->setValue("Sign in");
    setState(seerr_, a.seerrLinked, a.seerrOnLocal, a.online, a.seerr, a.seerrLocal);
    // Linking needs a Jellyfin session and the network.
    if (!a.seerrLinked) seerr_->setValue(in && r && !r->offline() ? "Link" : "Not linked");
    const media::Session* s = b_.host().jellyfinSession();
    account_->setValue(in && s && !s->userName.empty() ? s->userName : in ? "Signed in" : "Downloads only");
    signOut_->danger = in;
    if (confirmOut_ <= 0) signOut_->setTitle(in ? "Sign out" : "Sign in");
  }

  void loadLibraries() {
    media::Repository* r = repo();
    if (!r) return;
    std::weak_ptr<bool> alive = alive_;
    r->home([this, alive](const media::Result<media::Home>& res) {
      if (alive.expired() || !res.ok) return;
      std::vector<media::Item> libs;
      for (auto& l : res.value.libraries)
        if (l.id.rfind("offline:", 0) != 0) libs.push_back(l);
      std::string key;
      for (auto& l : libs) key += l.id + l.name + "|";
      if (key == libKey_) return;
      libKey_ = key;
      buildLibraryRows(libs);
    });
  }

  void buildLibraryRows(const std::vector<media::Item>& libs) {
    Node* rows = libGroup_->rows;
    b_.focus().forgetWithin(rows);
    rows->clearChildren();
    libs_.clear();
    libs_.reserve(libs.size());
    for (auto& lib : libs) {
      LibRow lr;
      lr.id = lib.id;
      lr.tracks = repo()->trackPrefs(media::libraryScope(lib.id));
      lr.audio = row(libGroup_, lib.name + " audio", Row::Kind::Chevron, Icon::Audio);
      lr.subs = row(libGroup_, lib.name + " subtitles", Row::Kind::Chevron, Icon::Subtitles);
      libs_.push_back(lr);
    }
    if (libs.empty())
      row(libGroup_, repo() && repo()->offline() ? "Libraries show here when online." : "No libraries yet.",
          Row::Kind::Info);
    for (size_t i = 0; i < libs_.size(); ++i) {
      libs_[i].audio->onActivate = [this, i] { openLanguages(i, true); };
      libs_[i].subs->onActivate = [this, i] { openLanguages(i, false); };
      syncLibrary(i);
      std::weak_ptr<bool> alive = alive_;
      repo()->languages(libs_[i].id, [this, alive, i](const media::Result<media::LibraryLanguages>& r) {
        if (!alive.expired() && r.ok && i < libs_.size()) libs_[i].langs = r.value;
      });
    }
  }

  void syncLibrary(size_t i) {
    LibRow& lr = libs_[i];
    lr.audio->setValue(audioLabel(lr.tracks));
    lr.subs->setValue(subtitleLabel(lr.tracks));
  }

  // Follow, Lock or Pinned, each with what it does.
  void openPlacement() {
    LanguageChoice c;
    c.options = {"Follow", "Lock", "Pinned"};
    c.details = {planeOn_ ? "Comes back in front after the vehicle turns" : "Plane mode only",
                 "Stays where you put it until you recenter", "Glides back into view when you turn away"};
    c.selected = placementShown_ == Placement::Follow ? 0 : placementShown_ == Placement::Lock ? 1 : 2;
    openPopup("Placement", c, placement_, [this](int pick) {
      if (pick == 0 && !planeOn_) return;
      b_.host().setPlacement(pick == 0 ? Placement::Follow : pick == 1 ? Placement::Lock : Placement::Pinned);
    });
  }

  void openAfterClosing() {
    LanguageChoice c;
    c.options = {"Off", "On", "Finish on charger"};
    c.details = {"Downloads stop when Manatee closes", "Downloads carry on after Manatee closes",
                 "Also keeps the headset awake on the charger until they finish"};
    c.selected = afterIndex_;
    openPopup("After closing", c, afterClosing_, [this](int pick) {
      b_.host().setBackgroundDownloads(pick > 0);
      b_.host().setFinishOnCharger(pick == 2);
    });
  }

  // The environments by name, the current one selected.
  void openEnvironments() {
    BrowserHost::Prefs p = b_.host().prefs();
    LanguageChoice c;
    std::vector<std::string> ids;
    for (auto& [id, name] : p.environments) {
      if (id == p.environment) c.selected = int(ids.size());
      ids.push_back(id);
      c.options.push_back(name);
    }
    openPopup("Environment", c, env_, [this, ids](int pick) {
      if (pick >= 0 && pick < int(ids.size())) b_.host().setEnvironment(ids[size_t(pick)]);
    });
  }

  void openLanguages(size_t i, bool audio) {
    if (i >= libs_.size()) return;
    LibRow& lr = libs_[i];
    Row* anchor = audio ? lr.audio : lr.subs;
    LanguageChoice c = audio ? audioChoice(lr.langs, lr.tracks) : subtitleChoice(lr.langs, lr.tracks);
    openPopup(audio ? "Audio" : "Subtitles", c, anchor, [this, i, audio, c](int pick) {
      if (i >= libs_.size()) return;
      LibRow& l = libs_[i];
      (audio ? l.tracks.audio : l.tracks.subtitles) = c.codes[pick];
      if (media::Repository* r = repo()) r->setTrackPrefs(media::libraryScope(l.id), l.tracks);
      syncLibrary(i);
    });
  }

  void openPopup(const std::string& title, const LanguageChoice& c, Node* anchor, std::function<void(int)> onPick) {
    closePopup();
    popupAnchor_ = anchor;
    auto* scrim = root_->add<Scrim>();
    scrim->width = 1920;
    scrim->height = 1080;
    scrim->axis = Axis::Stack;
    // Under the row's right end, where its value is; low on the page it
    // opens upward far enough to show the list.
    float x = anchor->frame.right() - 580, y = anchor->frame.bottom() + 10;
    float h = std::min(640.f, 110.f + 84.f * float(c.options.size()));
    if (y > 1080 - h - 20) y = std::max(60.f, anchor->frame.y - 10 - h);
    scrim->padding = Insets{std::clamp(x, 40.f, 1920.f - 620), y, 0, 0};
    // Picking destroys the popup that runs the callback: finish next frame.
    popup_ = scrim->add<Popup>(title, c.options, c.selected, [this, onPick](int i) {
      std::weak_ptr<bool> alive = alive_;
      b_.host().mainQueue().post([this, alive, onPick, i] {
        if (alive.expired()) return;
        closePopup();
        onPick(i);
      });
    }, c.details);
    popupScrim_ = scrim;
    root_->invalidateLayout();
    b_.focus().setFocus(popup_->selectedNode());
  }

  void closePopup() {
    if (!popupScrim_) return;
    Node* back = popupAnchor_;
    b_.focus().forgetWithin(popupScrim_);
    root_->removeChild(popupScrim_);
    popupScrim_ = nullptr;
    popup_ = nullptr;
    if (back) b_.focus().setFocus(back);
  }

  struct SwatchRef {
    std::string id, name;
    Swatch* node;
  };
  struct LibRow {
    std::string id;
    media::TrackPrefs tracks;
    media::LibraryLanguages langs;
    Row *audio = nullptr, *subs = nullptr;
  };

  std::vector<SwatchRef> swatches_;
  Row* accentRow_ = nullptr;
  Row *placement_ = nullptr, *plane_ = nullptr, *tilt_ = nullptr;
  Placement placementShown_ = Placement::Lock;
  bool planeOn_ = false;
  Row *env_ = nullptr, *envDim_ = nullptr, *pass_ = nullptr;
  Row* afterClosing_ = nullptr;
  int afterIndex_ = 0;
  Row *jellyfin_ = nullptr, *seerr_ = nullptr, *account_ = nullptr, *signOut_ = nullptr;
  Row* jfCast_ = nullptr;
  Row* airplay_ = nullptr;
  Group* libGroup_ = nullptr;
  std::vector<LibRow> libs_;
  std::string libKey_;
  Node *popupScrim_ = nullptr, *popupAnchor_ = nullptr;
  Popup* popup_ = nullptr;
  uint64_t prefsShown_ = 0, addressesShown_ = 0;
  uint64_t toolsShown_ = 0;
  bool linkedShown_ = false, signedInShown_ = false;
  float confirmOut_ = 0;
  Row *ytAccount_ = nullptr, *castLink_ = nullptr, *cast_ = nullptr, *castForget_ = nullptr, *tools_ = nullptr,
      *cookies_ = nullptr;
  uint64_t ytShown_ = 0;
  float confirmYtOut_ = 0;
  uint64_t castShown_ = 0;
  float confirmForget_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeSettingsScreen(Browser& b) { return std::make_unique<SettingsScreen>(b); }

}  // namespace mt::browse
