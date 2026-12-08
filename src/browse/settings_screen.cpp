// Settings: the accent, the screen (placement, plane mode, ray tilt,
// environment), YouTube (the account, linked phones and casting, yt-dlp,
// the cookies fallback; only with MATINEE_YOUTUBE), about (the source
// code and licences), the
// server (addresses, Seerr, sign out, casting from the Jellyfin apps),
// playback (each library's default
// audio and subtitles), downloads after the app closes, and AirPlay
// screen mirroring. Two columns;
// the page scrolls when the focus moves below the fold.
// Everything here is also reachable where it is used (the quick bar, a
// library's page); this is the place to find it all at once.
#include <cmath>

#include "browse/screens.h"
#include "browse/track_choice.h"
#include "media/tracks.h"
#if MATINEE_YOUTUBE
#include "browse/youtube_look.h"
#include "media/media_tools.h"
#endif

namespace mt::browse {

using namespace ui;

namespace {

constexpr float kColumn = 820;   // width of each column
constexpr float kLabelW = 220;   // the label in front of a row's controls
constexpr float kRowGap = 18;

// Dims the page and holds a popup at a position.
class Scrim : public Node {
 public:
  void drawSelf(Painter& p) override { p.rect(frame, 0, Color::hex(0x00000099)); }
};

// One accent option: a filled circle. The current one carries a check;
// focus lifts it and rings it in white, hover rings it faintly.
class Swatch : public Node {
 public:
  explicit Swatch(Color c) : color_(c) {
    focusable = true;
    width = height = 76;
  }
  void setSelected(bool s) {
    if (s != selected_) {
      selected_ = s;
      invalidate();
    }
  }
  void drawSelf(Painter& p) override {
    const Theme& th = theme();
    float f = focusAnim, h = hoverAnim, pr = pressAnim;
    float scale = 1.0f + 0.1f * f - 0.06f * pr;
    Vec2 c = frame.center();
    float r = 27 * scale;
    if (f > 0.001f) p.shadow({c.x - r, c.y - r + 5, 2 * r, 2 * r}, r, 16, th.shadow.withAlpha(f * 0.8f));
    float ring = std::max(f * f, h * 0.4f * (1 - f));
    if (ring > 0.002f) p.arc(c, r + 7 * scale, 3.5f, 0, kPi, th.focus.withAlpha(ring));
    p.circle(c, r, color_);
    if (selected_) {
      Color dark = Color::hex(0x101215FF), light = Color::hex(0xFFFFFFFF);
      drawIcon(p, Icon::Check, c, 30 * scale, contrast(color_, dark) >= contrast(color_, light) ? dark : light);
    }
  }

 private:
  Color color_;
  bool selected_ = false;
};

// The address in use: an icon and one word, in the accent when local.
class StateLine : public Label {
 public:
  StateLine() : Label("", look::kBody, FontWeight::Medium) {}
  Icon icon = Icon::None;
  Vec2 measureContent(FontSystem& f) override {
    Vec2 s = Label::measureContent(f);
    return {s.x + (icon != Icon::None ? 40 : 0), std::max(s.y, 32.f)};
  }
  void drawSelf(Painter& p) override {
    if (icon == Icon::None) return Label::drawSelf(p);
    drawIcon(p, icon, {frame.x + 14, frame.center().y}, 26, accentColor ? theme().accent : color);
    Rect saved = frame;
    frame.x += 40;
    frame.w -= 40;
    Label::drawSelf(p);
    frame = saved;
  }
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
    page->padding = Insets{look::kSide, 52, look::kSide, 0};
    page->gap = 26;
    page->add<Label>("Settings", look::kTitle, FontWeight::SemiBold);

    auto* body = page->add<ScrollList>();
    body->maxHeight = 1080 - 52 - 26 - 70;
    body->align = Align::Stretch;
    body->margin = 100;  // room for the note under a row
    Node* columns = body->add<Node>();
    columns->axis = Axis::Row;
    columns->padding = Insets{0, 0, 0, 40};
    columns->gap = 1920 - 2 * look::kSide - 2 * kColumn;
    auto column = [&] {
      Node* c = columns->add<Node>();
      c->axis = Axis::Column;
      c->width = kColumn;
      c->gap = kRowGap;
      c->align = Align::Stretch;
      return c;
    };
    Node* left = column();
    Node* right = column();
    buildAppearance(left);
    buildScreen(left);
#if MATINEE_YOUTUBE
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
#if MATINEE_YOUTUBE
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
      if (confirmYtOut_ <= 0 || !ytAccountButton_->focused) {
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

  // A section's title; the first in a column sits at the top.
  Label* heading(Node* col, const char* text) {
    auto* l = col->add<Label>(text, look::kRowTitle, FontWeight::SemiBold);
    l->padding = Insets{0, col->children.size() > 1 ? 30.f : 0.f, 0, 2};
    return l;
  }

  // A row: the label, then whatever the caller adds.
  Node* row(Node* col, const std::string& label) {
    Node* r = col->add<Node>();
    r->axis = Axis::Row;
    r->align = Align::Center;
    r->gap = 12;
    r->revealTarget = true;  // the page scrolls to the whole row
    auto* l = r->add<Label>(label, look::kBody, FontWeight::Medium);
    l->width = kLabelW;
    return r;
  }

  // A dim line under a row, lined up with its controls.
  Label* note(Node* col, const std::string& text) {
    auto* l = col->add<Label>(text, look::kSmall);
    l->color = theme().textDim;
    l->padding = Insets{kLabelW + 12, -8, 0, 0};
    l->setWrap(kColumn - kLabelW - 12, 2);
    return l;
  }

  ActionButton* choice(Node* r, Icon icon, const char* label, std::function<void()> fn) {
    auto* b = r->add<ActionButton>(icon, label, ActionButton::Kind::Choice);
    b->onActivate = std::move(fn);
    return b;
  }

  // ---------------------------------------------------------------- sections

  void buildAppearance(Node* col) {
    heading(col, "Appearance");
    Node* r = row(col, "Accent");
    accentName_ = r->add<Label>("", look::kBody);
    accentName_->color = theme().textDim;
    Node* grid = col->add<Node>();
    grid->axis = Axis::Row;
    grid->gap = 14;
    grid->revealTarget = true;
    grid->padding = Insets{-6, 0, 0, 6};  // the circles line up with the text, not their focus room
    for (auto& o : accentOptions()) {
      auto* s = grid->add<Swatch>(Color::hex(o.rgba));
      std::string id = o.id;
      s->onActivate = [this, id] { b_.host().setAccent(id); };
      swatches_.push_back({id, o.name, s});
    }
  }

  void buildScreen(Node* col) {
    heading(col, "Screen");
    Node* r = row(col, "Placement");
    follow_ = choice(r, Icon::Follow, "Follow", [this] { b_.host().setPlacement(Placement::Follow); });
    lock_ = choice(r, Icon::Lock, "Lock", [this] { b_.host().setPlacement(Placement::Lock); });
    pinned_ = choice(r, Icon::Pin, "Pinned", [this] { b_.host().setPlacement(Placement::Pinned); });
    placementNote_ = note(col, "");

    r = row(col, "Plane mode");
    planeOff_ = choice(r, Icon::None, "Off", [this] { b_.host().setPlaneMode(false); });
    planeOn_ = choice(r, Icon::Plane, "On", [this] { b_.host().setPlaneMode(true); });
    note(col, "Keeps the screen steady when tracking drifts in a car, train or plane.");

    r = row(col, "Ray tilt");
    tiltOff_ = choice(r, Icon::None, "Off", [this] { b_.host().setRayTilt(false); });
    tiltOn_ = choice(r, Icon::Up, "On", [this] { b_.host().setRayTilt(true); });
    note(col, "Controller rays point 30 degrees higher, to aim from your lap. A bumper also turns it on or off.");

    // The environment by name from a list (the quick bar's picker shows
    // pictures), passthrough over it, and dimming while a film plays.
    r = row(col, "Environment");
    env_ = r->add<ActionButton>(Icon::Landscape, "Void", ActionButton::Kind::Pill);
    env_->onActivate = [this] { openEnvironments(); };
    envDimOff_ = choice(r, Icon::None, "Steady", [this] { b_.host().setEnvironmentDim(false); });
    envDimOn_ = choice(r, Icon::None, "Dim for films", [this] { b_.host().setEnvironmentDim(true); });
    r = row(col, "Passthrough");
    passOff_ = choice(r, Icon::None, "Off", [this] { b_.host().setPassthrough(false); });
    passOn_ = choice(r, Icon::Window, "On", [this] { b_.host().setPassthrough(true); });
    note(col, "Shows the room around you through the headset's cameras, over the environment.");
  }

  // Downloads after the app closes (media/background.h): off, on, or on
  // and keeping the headset awake on the charger until they are done. One
  // row for both settings, so the page still fits.
  void buildDownloads(Node* col) {
    heading(col, "Downloads");
    Node* r = row(col, "After closing");
    bgOff_ = choice(r, Icon::None, "Off", [this] {
      b_.host().setBackgroundDownloads(false);
      b_.host().setFinishOnCharger(false);
    });
    bgOn_ = choice(r, Icon::Download, "On", [this] {
      b_.host().setBackgroundDownloads(true);
      b_.host().setFinishOnCharger(false);
    });
    bgCharger_ = choice(r, Icon::None, "Finish on charger", [this] {
      b_.host().setBackgroundDownloads(true);
      b_.host().setFinishOnCharger(true);
    });
  }

  // AirPlay from an iPhone or iPad, through UxPlay (media/airplay.h).
  void buildAirplay(Node* col) {
    heading(col, "AirPlay");
    Node* r = row(col, "Screen mirroring");
    airplayOff_ = choice(r, Icon::None, "Off", [this] { b_.host().setAirplay(false); });
    airplayOn_ = choice(r, Icon::None, "On", [this] { b_.host().setAirplay(true); });
    airplayText_ = r->add<Label>("", look::kSmall);
    airplayText_->color = theme().textDim;
    airplayText_->grow = 1;
    airplayText_->setWrap(kColumn - kLabelW - 300, 2);
    note(col, "Mirror an iPhone or iPad from Control Center, Screen Mirroring, matinee. Apps with DRM show black.");
    syncAirplay();
  }

  void syncAirplay() {
    if (!airplayText_) return;
    BrowserHost::AirplayStatus a = b_.host().airplayStatus();
    std::string t = !a.available ? "Needs the network"
                    : !a.allowed ? ""
                    : !a.installed ? "UxPlay is missing"
                    : a.mirroring ? "Mirroring"
                    : a.running ? "Ready"
                    : a.error.empty() ? "Starting"
                                      : "Not running";
    airplayText_->setText(t);
    airplayOff_->setSelected(!a.allowed);
    airplayOn_->setSelected(a.allowed);
  }

  void buildServer(Node* col) {
    heading(col, "Server");
    auto server = [&](const char* name, StateLine*& state, Label*& address, ActionButton*& button,
                      const char* buttonLabel, Icon icon) {
      Node* r = row(col, name);
      Node* text = r->add<Node>();
      text->axis = Axis::Column;
      text->grow = 1;
      text->gap = 2;
      state = text->add<StateLine>();
      address = text->add<Label>("", look::kSmall);
      address->color = theme().textDim;
      address->setWrap(kColumn - kLabelW - 260, 1);
      button = r->add<ActionButton>(icon, buttonLabel, ActionButton::Kind::Pill);
    };
    server("Jellyfin", jfState_, jfAddress_, addresses_, "Addresses", Icon::Globe);
    addresses_->onActivate = [this] { b_.openServer(); };
    server("Seerr", seerrState_, seerrAddress_, link_, "Link", Icon::None);
    link_->onActivate = [this] { b_.openLinkSeerr(); };

    Node* r = row(col, "Account");
    account_ = r->add<Label>("", look::kBody);
    account_->color = theme().textDim;
    account_->grow = 1;
    account_->setWrap(kColumn - kLabelW - 260, 1);
    // Signing out takes two presses: the first asks.
    signOut_ = r->add<ActionButton>(Icon::None, "Sign out", ActionButton::Kind::Pill);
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
        signOut_->setLabel("Sign out?");
      }
    };

    // "Play on" from the Jellyfin apps.
    r = row(col, "Casting");
    jfCastOff_ = choice(r, Icon::None, "Off", [this] { b_.host().setJellyfinCasting(false); });
    jfCastOn_ = choice(r, Icon::None, "Allow Jellyfin apps", [this] { b_.host().setJellyfinCasting(true); });
    jfCastText_ = r->add<Label>("", look::kSmall);
    jfCastText_->color = theme().textDim;
    jfCastText_->grow = 1;
    jfCastText_->setWrap(kColumn - kLabelW - 440, 1);
  }

  void buildPlayback(Node* col) {
    heading(col, "Playback");
    auto* n = col->add<Label>("Default audio and subtitles for each library. A track picked in the player "
                              "is kept for that show or movie.",
                              look::kSmall);
    n->color = theme().textDim;
    n->setWrap(kColumn, 2);
    n->padding = Insets{0, -6, 0, 0};
    libRows_ = col->add<ScrollList>();
    libRows_->align = Align::Stretch;
    libRows_->gap = 10;
    libRows_->maxHeight = 300;
    loadLibraries();
  }

  // Where the source code is, and the licences of what the program
  // includes (the page behind Licences).
  void buildAbout(Node* col) {
    heading(col, "About");
    std::string shown = MATINEE_SOURCE_URL;
    for (const char* scheme : {"https://", "http://"})
      if (shown.rfind(scheme, 0) == 0) shown = shown.substr(std::char_traits<char>::length(scheme));
    Node* r = row(col, "Source code");
    auto* src = r->add<ActionButton>(Icon::Globe, shown, ActionButton::Kind::Pill);
    src->onActivate = [this] { b_.openLicences(); };
    r = row(col, "Licences");
    auto* lic = r->add<ActionButton>(Icon::None, "Show", ActionButton::Kind::Pill);
    lic->onActivate = [this] { b_.openLicences(); };
    note(col, "matinee " MATINEE_VERSION " is free software under the MIT License. The headset build also "
              "includes FFmpeg and UxPlay under the GPL; Licences says where their source is.");
  }

#if MATINEE_YOUTUBE
  // The YouTube account (sign in or out), yt-dlp and Deno (versions,
  // Update), and the cookies fallback for videos that need an account.
  void buildYoutube(Node* col) {
    heading(col, "YouTube");
    Node* r = row(col, "Account");
    ytAvatar_ = r->add<Image>();
    ytAvatar_->width = ytAvatar_->height = 44;
    ytAvatar_->radius = 22;
    ytAvatar_->placeholder = Color::hex(0x2A2E35FF);
    Node* who = r->add<Node>();
    who->axis = Axis::Column;
    who->grow = 1;
    who->gap = 2;
    ytAccount_ = who->add<Label>("", look::kBody);
    ytAccount_->color = theme().textDim;
    ytAccount_->setWrap(kColumn - kLabelW - 250, 2);
    ytHandle_ = who->add<Label>("", look::kSmall);
    ytHandle_->color = theme().textDim;
    ytHandle_->setWrap(kColumn - kLabelW - 250, 1);
    // Signing out takes two presses: the first asks.
    ytAccountButton_ = r->add<ActionButton>(Icon::None, "Sign in", ActionButton::Kind::Pill);
    ytAccountButton_->onActivate = [this] {
      auto* y = yt::youtube(repo());
      if (!y || !y->auth()) return;
      if (!y->signedIn()) {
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
        ytAccountButton_->setLabel("Sign out?");
      }
    };

    // Casting from the phone's YouTube app.
    r = row(col, "Phones");
    castText_ = r->add<Label>("", look::kSmall);
    castText_->color = theme().textDim;
    castText_->grow = 1;
    castText_->setWrap(kColumn - kLabelW - 330, 2);
    castLink_ = r->add<ActionButton>(Icon::None, "Link with TV code", ActionButton::Kind::Pill);
    castLink_->onActivate = [this] { b_.openYoutubeLink(); };
    r = row(col, "Casting");
    castOff_ = choice(r, Icon::None, "Off", [this] { b_.host().setCasting(false); });
    castOn_ = choice(r, Icon::None, "Allow phones", [this] { b_.host().setCasting(true); });
    r->add<Node>()->grow = 1;
    // Forgetting takes two presses: the first asks.
    castForget_ = r->add<ActionButton>(Icon::None, "Forget phones", ActionButton::Kind::Pill);
    castForget_->onActivate = [this] {
      if (confirmForget_ > 0) {
        confirmForget_ = 0;
        b_.host().forgetPhones();
        syncCast();
      } else {
        confirmForget_ = 4;
        castForget_->setLabel("Forget them?");
      }
    };
    note(col, "Linked phones can send YouTube videos here and control them while matinee runs.");

    r = row(col, "yt-dlp");
    toolsText_ = r->add<Label>("", look::kSmall);
    toolsText_->color = theme().textDim;
    toolsText_->grow = 1;
    toolsText_->setWrap(kColumn - kLabelW - 260, 2);
    toolsUpdate_ = r->add<ActionButton>(Icon::Download, "Update", ActionButton::Kind::Pill);
    toolsUpdate_->onActivate = [this] {
      if (auto* t = b_.host().mediaTools()) t->update();
    };

    r = row(col, "Blocked videos");
    cookiesOff_ = choice(r, Icon::None, "Off", [this] { b_.host().setYoutubeCookies(false); });
    cookiesOn_ = choice(r, Icon::None, "Use Firefox cookies", [this] { b_.host().setYoutubeCookies(true); });
    note(col, "Retries age-restricted or members-only videos with your Firefox sign-in. Heavy use can get that "
              "account blocked.");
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
    castText_->setText(t);
    castText_->color = c.linked && c.available ? theme().text : theme().textDim;
    castText_->invalidate();
    castLink_->setVisible(c.available);
    castOff_->setSelected(!c.allowed);
    castOn_->setSelected(c.allowed);
    castForget_->setVisible(c.linked);
    if (confirmForget_ <= 0) castForget_->setLabel("Forget phones");
    syncJellyfinCast();
    syncAirplay();
  }
#endif

  void syncJellyfinCast() {
    if (!jfCastText_) return;
    BrowserHost::JellyfinCast c = b_.host().jellyfinCast();
    std::string t = !c.available ? "Needs the network"
                    : !c.allowed ? ""
                    : !c.signedIn ? "Needs sign-in"
                    : c.connected ? "Ready"
                    : c.error.empty() ? "Connecting"
                                      : c.error;
    jfCastText_->setText(t);
    jfCastOff_->setSelected(!c.allowed);
    jfCastOn_->setSelected(c.allowed);
  }

#if MATINEE_YOUTUBE
  void syncAccount() {
    auto* y = yt::youtube(repo());
    media::YoutubeAuth* auth = y ? y->auth() : nullptr;
    ytShown_ = y ? y->version() : 0;
    if (!auth) {
      ytAccount_->setText("Not available in this build");
      ytAccountButton_->setVisible(false);
      ytAvatar_->setVisible(false);
      return;
    }
    bool in = auth->signedIn();
    media::YoutubeAccount a = auth->account();
    std::string text = !in              ? (auth->notice().empty() ? "Not signed in" : auth->notice())
                       : a.name.empty() ? "Signed in"
                                        : a.name;
    ytAccount_->setText(text);
    ytHandle_->setText(in ? a.handle : std::string());
    ytHandle_->setVisible(in && !a.handle.empty());
    ytAccount_->color = in ? theme().text : theme().textDim;
    ytAccount_->invalidate();
    ytAvatar_->setVisible(in);
    media::Repository* rp = repo();
    if (in && rp && !a.photo.empty())
      ytAvatar_->setRequest(rp->image({"web", media::ImageKind::Primary, a.photo, 0}, look::bucketWidth(44)));
    if (confirmYtOut_ <= 0) ytAccountButton_->setLabel(in ? "Sign out" : "Sign in");
    // Signing in needs the network.
    ytAccountButton_->setVisible(in || y->online());
  }

  void syncTools() {
    media::MediaTools* t = b_.host().mediaTools();
    if (!t) {
      toolsText_->setText("Not available in this build");
      toolsUpdate_->setVisible(false);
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
    toolsText_->setText(s);
    toolsUpdate_->setLabel(st.ytdlp.found() ? "Update" : "Get yt-dlp");
    toolsUpdate_->setVisible(t->networkAllowed() && !st.updating);
  }
#endif

  // ---------------------------------------------------------------- state

  void syncPrefs() {
    BrowserHost::Prefs p = b_.host().prefs();
    for (auto& s : swatches_) {
      s.node->setSelected(s.id == p.accent);
      if (s.id == p.accent) accentName_->setText(s.name);
    }
    // Outside plane mode Follow does nothing: the screen is locked.
    Placement shown = p.placement == Placement::Follow && !p.plane ? Placement::Lock : p.placement;
    follow_->setSelected(shown == Placement::Follow);
    lock_->setSelected(shown == Placement::Lock);
    pinned_->setSelected(shown == Placement::Pinned);
    if (follow_->enabled != p.plane) {
      follow_->enabled = p.plane;
      follow_->invalidate();
    }
    placementNote_->setText(placementNote(p.placement, p.plane));
    // Down from any circle lands on the placement in use, and Up from the
    // placement row on the current accent: the rows do not line up.
    ActionButton* current = shown == Placement::Follow ? follow_ : shown == Placement::Lock ? lock_ : pinned_;
    Swatch* chosen = nullptr;
    for (auto& s : swatches_) {
      s.node->navNext[int(Dir::Down)] = current;
      if (s.id == p.accent) chosen = s.node;
    }
    for (ActionButton* b : {follow_, lock_, pinned_}) b->navNext[int(Dir::Up)] = chosen;
    planeOff_->setSelected(!p.plane);
    planeOn_->setSelected(p.plane);
    tiltOff_->setSelected(!p.rayTilt);
    tiltOn_->setSelected(p.rayTilt);
    std::string envName = "Void";
    for (auto& [id, name] : p.environments)
      if (id == p.environment) envName = name;
    env_->setLabel(envName);
    envDimOff_->setSelected(!p.environmentDim);
    envDimOn_->setSelected(p.environmentDim);
    passOff_->setSelected(!p.passthrough || !p.passthroughAvailable);
    passOn_->setSelected(p.passthrough && p.passthroughAvailable);
    bgOff_->setSelected(!p.backgroundDownloads);
    bgOn_->setSelected(p.backgroundDownloads && !p.finishOnCharger);
    bgCharger_->setSelected(p.backgroundDownloads && p.finishOnCharger);
#if MATINEE_YOUTUBE
    cookiesOff_->setSelected(!p.youtubeCookies);
    cookiesOn_->setSelected(p.youtubeCookies);
#endif
    if (passOn_->enabled != p.passthroughAvailable) {
      passOn_->enabled = p.passthroughAvailable;
      passOn_->invalidate();
    }
  }

  void setState(StateLine* s, Label* address, bool linked, bool onLocal, bool online, const std::string& main,
                const std::string& local) {
    s->accentColor = false;
    s->color = theme().text;
    if (!linked) {
      s->icon = Icon::None;
      s->setText("Not linked");
      s->color = theme().textDim;
      address->setText("");
    } else if (!online) {
      s->icon = Icon::Plane;
      s->setText("Offline");
      s->color = theme().textDim;
      address->setText(main);
    } else {
      s->icon = onLocal ? Icon::Home : Icon::Globe;
      s->setText(onLocal ? "Local" : "Public");
      s->accentColor = onLocal;
      address->setText(onLocal ? local : main);
    }
    address->setVisible(!address->text().empty());
    s->invalidateLayout();
  }

  void syncServer() {
    media::Repository* r = repo();
    BrowserHost::Addresses a = b_.host().addresses();
    bool in = r && r->signedIn();
    linkedShown_ = r && r->requestsLinked();
    signedInShown_ = in;
    setState(jfState_, jfAddress_, in, a.jellyfinOnLocal, a.online, a.jellyfin, a.jellyfinLocal);
    if (!in) jfState_->setText("Not signed in");
    addresses_->setVisible(in);
    setState(seerrState_, seerrAddress_, a.seerrLinked, a.seerrOnLocal, a.online, a.seerr, a.seerrLocal);
    // Linking needs a Jellyfin session and the network.
    link_->setVisible(in && !a.seerrLinked && r && !r->offline());
    const media::Session* s = b_.host().jellyfinSession();
    account_->setText(in && s && !s->userName.empty() ? s->userName : in ? "Signed in" : "Downloads only");
    if (confirmOut_ <= 0) signOut_->setLabel(in ? "Sign out" : "Sign in");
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
    b_.focus().forgetWithin(libRows_);
    libRows_->clearChildren();
    libs_.clear();
    libs_.reserve(libs.size());
    for (auto& lib : libs) {
      LibRow lr;
      lr.id = lib.id;
      lr.tracks = repo()->trackPrefs(media::libraryScope(lib.id));
      Node* r = row(libRows_, lib.name);
      lr.audio = r->add<ActionButton>(Icon::Audio, "", ActionButton::Kind::Pill);
      lr.subs = r->add<ActionButton>(Icon::Subtitles, "", ActionButton::Kind::Pill);
      libs_.push_back(lr);
    }
    if (libs.empty()) {
      auto* l = libRows_->add<Label>(repo() && repo()->offline() ? "Libraries show here when online."
                                                                 : "No libraries yet.",
                                     look::kBody);
      l->color = theme().textDim;
    }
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
    lr.audio->setLabel("Audio: " + audioLabel(lr.tracks));
    lr.subs->setLabel("Subtitles: " + subtitleLabel(lr.tracks));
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
    ActionButton* anchor = audio ? lr.audio : lr.subs;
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
    float x = anchor->frame.x, y = anchor->frame.bottom() + 14;
    // Low on the page: open upward far enough to show the list.
    if (y > 1080 - 520) y = std::max(60.f, anchor->frame.y - 14 - 520);
    scrim->padding = Insets{std::min(x, 1920.f - 580), y, 0, 0};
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
    ActionButton *audio = nullptr, *subs = nullptr;
  };

  std::vector<SwatchRef> swatches_;
  Label* accentName_ = nullptr;
  ActionButton *follow_ = nullptr, *lock_ = nullptr, *pinned_ = nullptr;
  ActionButton *planeOff_ = nullptr, *planeOn_ = nullptr;
  ActionButton *tiltOff_ = nullptr, *tiltOn_ = nullptr;
  ActionButton *env_ = nullptr, *envDimOff_ = nullptr, *envDimOn_ = nullptr;
  ActionButton *passOff_ = nullptr, *passOn_ = nullptr;
  ActionButton *bgOff_ = nullptr, *bgOn_ = nullptr, *bgCharger_ = nullptr;
  Label* placementNote_ = nullptr;
  StateLine *jfState_ = nullptr, *seerrState_ = nullptr;
  Label *jfAddress_ = nullptr, *seerrAddress_ = nullptr, *account_ = nullptr;
  ActionButton *addresses_ = nullptr, *link_ = nullptr, *signOut_ = nullptr;
  ScrollList* libRows_ = nullptr;
  std::vector<LibRow> libs_;
  std::string libKey_;
  Node *popupScrim_ = nullptr, *popupAnchor_ = nullptr;
  Popup* popup_ = nullptr;
  uint64_t prefsShown_ = 0, addressesShown_ = 0;
  uint64_t toolsShown_ = 0;
  Label* toolsText_ = nullptr;
  ActionButton* toolsUpdate_ = nullptr;
  bool linkedShown_ = false, signedInShown_ = false;
  float confirmOut_ = 0;
  Image* ytAvatar_ = nullptr;
  Label *ytAccount_ = nullptr, *ytHandle_ = nullptr;
  ActionButton *ytAccountButton_ = nullptr, *cookiesOff_ = nullptr, *cookiesOn_ = nullptr;
  uint64_t ytShown_ = 0;
  float confirmYtOut_ = 0;
  Label* jfCastText_ = nullptr;
  ActionButton *jfCastOff_ = nullptr, *jfCastOn_ = nullptr;
  Label* castText_ = nullptr;
  Label* airplayText_ = nullptr;
  ActionButton *airplayOff_ = nullptr, *airplayOn_ = nullptr;
  ActionButton *castLink_ = nullptr, *castOff_ = nullptr, *castOn_ = nullptr, *castForget_ = nullptr;
  uint64_t castShown_ = 0;
  float confirmForget_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeSettingsScreen(Browser& b) { return std::make_unique<SettingsScreen>(b); }

}  // namespace mt::browse
