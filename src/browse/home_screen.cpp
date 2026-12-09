// Home: a hero banner over a featured backdrop, a tab bar (search, home,
// libraries, YouTube, requests, downloads, offline, settings), then rows: Continue
// Watching, Next Up, Recently Added and one row per library ending in a
// "see all" card. With Seerr linked, discovery rows (Trending, Popular
// Movies, Popular Shows, Upcoming) follow; they load after the library rows
// are on screen and never hold them up. Offline, the same page shows what
// is downloaded. Without a server it starts with the ways in (sign in,
// files on the headset, a media URL, AirPlay) above the downloads.
#include <cmath>
#include <map>

#include "browse/cards.h"
#include "browse/screens.h"
#include "browse/start.h"
#include "core/log.h"
#include "ui/collections.h"

namespace mt::browse {

using namespace ui;
using media::ItemKind;

namespace {

constexpr float kHeroHeight = 620;
constexpr double kHeroCycle = 9.0;
const Vec2 kPoster{220, 330};
const Vec2 kLandscape{408, 230};

// Fades rows out under the top edge once the page scrolls.
class TopFade : public Node {
 public:
  float amount = 0;
  void drawSelf(Painter& p) override {
    if (amount <= 0.002f) return;
    drawPageVeil(p, {0, 0, 1920, 110}, amount, 0, true);
  }
};

struct RowView {
  std::string id;
  media::RowKind kind;
  Node* box = nullptr;
  Label* title = nullptr;
  VirtualList* list = nullptr;
  std::vector<media::Item> items;
  std::string libraryId;
  bool landscape = false;
};

class HomeScreen : public Screen {
 public:
  explicit HomeScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Stack;
    hero_ = root_->add<Backdrop>();

    page_ = root_->add<ScrollList>();
    page_->width = 1920;
    page_->maxHeight = 1080;
    page_->align = Align::Stretch;
    page_->scroll.tau = 0.12f;

    // Tab bar and hero text scroll as one block.
    Node* header = page_->add<Node>();
    header->axis = Axis::Column;
    header->align = Align::Stretch;
    tabs_ = header->add<Node>();
    tabs_->axis = Axis::Row;
    tabs_->gap = 10;
    tabs_->align = Align::Center;
    tabs_->padding = Insets{look::kSide - 12, 36, look::kSide, 0};
    search_ = tabs_->add<ActionButton>(Icon::Search, "", ActionButton::Kind::Tab);
    search_->onActivate = [this] { b_.openSearch(); };
    homeTab_ = tabs_->add<ActionButton>(Icon::None, "Home", ActionButton::Kind::Tab);
    homeTab_->setSelected(true);
    homeTab_->onActivate = [this] {
      page_->scroll.set(0);
      page_->invalidateLayout();
    };
    libTabs_ = tabs_->add<Node>();
    libTabs_->axis = Axis::Row;
    libTabs_->gap = 10;
#if MANATEE_YOUTUBE
    youtubeTab_ = tabs_->add<ActionButton>(Icon::None, "YouTube", ActionButton::Kind::Tab);
    youtubeTab_->onActivate = [this] { b_.openYoutube(); };
#endif
    tabs_->add<Node>()->grow = 1;
    // Seerr requests; before Seerr is linked, the link step.
    requestsTab_ = tabs_->add<ActionButton>(Icon::None, "Requests", ActionButton::Kind::Tab);
    requestsTab_->onActivate = [this] {
      media::Repository* r = repo();
      if (r && r->requestsLinked())
        b_.openRequests();
      else
        b_.openLinkSeerr();
    };
    downloadsTab_ = tabs_->add<ActionButton>(Icon::Download, "Downloads", ActionButton::Kind::Tab);
    downloadsTab_->onActivate = [this] { b_.openDownloads(); };
    filesTab_ = tabs_->add<ActionButton>(Icon::Folder, "Files", ActionButton::Kind::Tab);
    filesTab_->onActivate = [this] { b_.openFiles(); };
    // Downloads only, by choice; lit while offline for any reason.
    offlineTab_ = tabs_->add<ActionButton>(Icon::Plane, "Offline", ActionButton::Kind::Tab);
    offlineTab_->onActivate = [this] {
      if (media::Repository* r = repo()) r->setOffline(!r->offline());
    };
    // Downloads with no session (signed out, or the session expired).
    signIn_ = tabs_->add<ActionButton>(Icon::None, "Sign in", ActionButton::Kind::Tab);
    signIn_->onActivate = [this] { b_.host().signIn(); };
    signIn_->setVisible(false);
    // Appearance, the screen, the server (sign out is there) and playback.
    settingsTab_ = tabs_->add<ActionButton>(Icon::Gear, "Settings", ActionButton::Kind::Tab);
    settingsTab_->onActivate = [this] { b_.openSettings(); };

    // Hero text.
    heroInfo_ = header->add<Node>();
    heroInfo_->axis = Axis::Column;
    heroInfo_->height = kHeroHeight - 100;
    heroInfo_->justify = Align::End;
    heroInfo_->padding = Insets{look::kSide, 0, 0, 34};
    heroInfo_->gap = 16;
    heroLogo_ = heroInfo_->add<Image>();
    heroLogo_->width = 560;
    heroLogo_->height = 170;
    heroLogo_->contain = true;
    heroLogo_->focus = {0, 1};
    heroLogo_->placeholder = {0, 0, 0, 0};
    heroTitle_ = heroInfo_->add<Label>("", look::kHero, FontWeight::SemiBold);
    heroTitle_->setWrap(1000, 2);
    heroMeta_ = heroInfo_->add<MetaRow>();
    heroOverview_ = heroInfo_->add<Label>("", look::kBody);
    heroOverview_->setWrap(860, 3);
    heroOverview_->color = theme().textCopy;
    heroOverview_->lineSpacing = 1.4f;
    Node* buttons = heroInfo_->add<Node>();
    buttons->axis = Axis::Row;
    buttons->gap = 18;
    buttons->padding = Insets{0, 12, 0, 0};
    heroPlay_ = buttons->add<ActionButton>(Icon::Play, "Play", ActionButton::Kind::Primary);
    heroPlay_->onActivate = [this] {
      if (heroIndex_ < home_.featured.size()) b_.host().play(home_.featured[heroIndex_], false);
    };
    heroMore_ = buttons->add<ActionButton>(Icon::None, "Details", ActionButton::Kind::Secondary);
    heroMore_->onActivate = [this] {
      if (heroIndex_ < home_.featured.size()) b_.openItem(home_.featured[heroIndex_]);
    };
    heroInfo_->setVisible(false);

    status_ = page_->add<Node>();
    status_->axis = Axis::Column;
    status_->padding = Insets{look::kSide, 200, 0, 0};
    status_->gap = 24;
    statusText_ = status_->add<Label>("", look::kTitle, FontWeight::SemiBold);
    statusDetail_ = status_->add<Label>("", look::kBody);
    statusDetail_->color = theme().textDim;
    Node* sb = status_->add<Node>();
    sb->axis = Axis::Row;
    sb->gap = 18;
    retry_ = sb->add<ActionButton>(Icon::Restart, "Retry", ActionButton::Kind::Primary);
    retry_->onActivate = [this] { load(); };
    auto* out = sb->add<ActionButton>(Icon::None, "Sign out", ActionButton::Kind::Secondary);
    out->onActivate = [this] { b_.host().signOut(); };
    status_->setVisible(false);

    // No server: the ways in, then whatever is downloaded.
    start_ = page_->add<Node>();
    start_->axis = Axis::Column;
    start_->gap = 12;
    start_->revealTarget = true;
    start_->padding = Insets{look::kSide, 150, look::kSide, 56};
    startTitle_ = start_->add<Label>("Watch something", look::kHero, FontWeight::SemiBold);
    auto* startLine = start_->add<Label>("No server yet. Play what is on the headset, or sign in to Jellyfin.",
                                         look::kBody);
    startLine->color = theme().textCopy;
    startLine->padding = Insets{0, 0, 0, 30};
    startRow_ = start_->add<Node>();
    startRow_->axis = Axis::Row;
    startRow_->gap = 28;
    startFirst_ = addStartChoices(b_, startRow_, true);
    start_->setVisible(repo() && !repo()->signedIn());

    rowsBox_ = page_->add<Node>();
    rowsBox_->axis = Axis::Column;
    rowsBox_->align = Align::Stretch;
    rowsBox_->gap = 6;
    page_->add<Node>()->height = 120;
    // Rows rest a little below the top so the row above still peeks in.
    page_->anchor = 70;
    fade_ = root_->add<TopFade>();
    fade_->width = 1920;
    fade_->height = 110;

    load();
  }

  Node* initialFocus() override {
    if (heroInfo_->shown()) return heroPlay_->visible ? heroPlay_ : heroMore_;
    if (start_->shown() && startFirst_) return startFirst_;
    if (status_->shown()) return retry_;
    for (auto& r : rows_)
      if (Node* n = r.list->built(std::max(0, r.list->focusedIndex()))) return n;
    return homeTab_;
  }

  void refresh() override { load(); }
  // Request states move on by themselves: look again when coming back to a
  // page that has not asked for a while.
  void resumed() override {
    if (b_.host().now() - discoverAt_ > 10) loadDiscover();
  }

  void update(float dt) override {
    // Dim the backdrop as the page scrolls into the rows.
    hero_->setDim(clampf(page_->scroll.value / 420.f, 0, 1));
    float fade = clampf((page_->scroll.value - 200) / 200.f, 0, 1);
    if (std::fabs(fade - fade_->amount) > 0.002f) {
      fade_->amount = fade;
      fade_->invalidate();
    }
    if (media::Repository* r = repo()) {
      requestsTab_->setVisible(r->signedIn() && !r->offline());
      offlineTab_->setSelected(r->offline());
      offlineTab_->setVisible(r->signedIn());
      signIn_->setVisible(!r->signedIn());
      bool serverless = !r->signedIn();
      if (serverless != start_->visible) {
        start_->setVisible(serverless);
        if (serverless) status_->setVisible(false);
        page_->invalidateLayout();
      }
    }
    // Cycle featured items while focus is elsewhere.
    heroClock_ += dt;
    bool onHero = heroPlay_->focused || heroMore_->focused;
    if (!onHero && home_.featured.size() > 1 && heroClock_ > kHeroCycle && page_->scroll.value < 5) {
      showHero((heroIndex_ + 1) % home_.featured.size());
    }
    if (pendingReady_ && !rows_.empty()) {
      pendingReady_ = false;
      LOGI("READY home %.0f ms (%s)", uptimeMs(), readySource_.c_str());
    }
    if (pendingDiscoverReady_) {
      pendingDiscoverReady_ = false;
      LOGI("READY discover %.0f ms (%s)", uptimeMs(), discoverSource_.c_str());
    }
  }

 private:
  void load() {
    media::Repository* r = repo();
    if (!r) return;
    discoverAsked_ = false;
    std::weak_ptr<bool> alive = alive_;
    r->home([this, alive](const media::Result<media::Home>& res) {
      if (alive.expired()) return;
      if (res.ok) {
        apply(res.value);
        // Discovery rows after the library's are in, so they never hold
        // up the first paint.
        if (!discoverAsked_) loadDiscover();
        if (!readyLogged_) {
          readyLogged_ = true;
          pendingReady_ = true;
          readySource_ = repo() && repo()->offline() ? "offline" : res.cached ? "cache" : "server";
        }
      } else if (res.final && rows_.empty() && !res.cached && repo() && repo()->signedIn()) {
        showStatus("Can't reach the server", "Check the connection, then try again.");
      }
    });
  }

  void loadDiscover() {
    discoverAsked_ = true;
    discoverAt_ = b_.host().now();
    media::Repository* r = repo();
    if (!r || !r->canRequest()) {
      if (!discover_.empty()) {
        discover_.clear();
        buildRows();
      }
      return;
    }
    std::weak_ptr<bool> alive = alive_;
    r->discover([this, alive](const media::Result<std::vector<media::Row>>& res) {
      if (alive.expired() || !res.ok) return;
      discover_ = res.value;
      buildRows();
      if (!discoverLogged_ && !discover_.empty()) {
        discoverLogged_ = true;
        pendingDiscoverReady_ = true;
        discoverSource_ = res.cached ? "cache" : "server";
      }
    });
  }

  void showStatus(const std::string& title, const std::string& detail) {
    statusText_->setText(title);
    statusDetail_->setText(detail);
    status_->setVisible(true);
    heroInfo_->setVisible(false);
    if (b_.focus().focused() == homeTab_ || !b_.focus().focused()) b_.focus().setFocus(retry_);
  }

  void apply(const media::Home& h) {
    std::string heroId = heroIndex_ < home_.featured.size() ? home_.featured[heroIndex_].id : "";
    home_ = h;
    status_->setVisible(false);
    bool serverless = repo() && !repo()->signedIn();
    if (h.rows.empty() && h.libraries.empty() && !serverless) {
      if (repo() && repo()->offline())
        showStatus("Nothing downloaded", "Download movies and shows to watch them without a connection.");
      else
        showStatus("Nothing here yet", "Add media to the server to see it here.");
    }

    // Library tabs.
    std::string libKey;
    for (auto& l : h.libraries) libKey += l.id + l.name + "|";
    if (libKey != libKey_) {
      libKey_ = libKey;
      libTabs_->clearChildren();
      for (auto& l : h.libraries) {
        auto* t = libTabs_->add<ActionButton>(Icon::None, l.name, ActionButton::Kind::Tab);
        media::Item lib = l;
        t->onActivate = [this, lib] { b_.openLibrary(lib); };
      }
    }

    // Hero.
    size_t idx = 0;
    for (size_t i = 0; i < h.featured.size(); ++i)
      if (h.featured[i].id == heroId) idx = i;
    heroInfo_->setVisible(!h.featured.empty() && !serverless);
    if (!h.featured.empty() && !serverless) showHero(idx, true);

    buildRows();
    // First data in: move focus from the tab bar to the page, unless the
    // user already moved it.
    if (!placedFocus_) {
      placedFocus_ = true;
      Node* f = b_.focus().focused();
      if (!f || f == homeTab_) {
        Node* target = heroInfo_->visible ? (heroPlay_->visible ? heroPlay_ : heroMore_) : nullptr;
        if (target) b_.focus().setFocus(target);
      }
    }
  }

  // Library rows, then discovery rows. Rows are matched by id so focus and
  // scroll survive a refresh.
  void buildRows() {
    std::vector<media::Row> all = home_.rows;
    media::Repository* r = repo();
    if (r && r->canRequest()) all.insert(all.end(), discover_.begin(), discover_.end());
    std::vector<RowView> next;
    for (auto& row : all) {
      RowView* existing = nullptr;
      for (auto& rv : rows_)
        if (rv.id == row.id) existing = &rv;
      RowView rv = existing ? *existing : makeRow(row);
      rv.items = row.items;
      rv.title->setText(row.title);
      if (row.kind == media::RowKind::Library) rv.libraryId = row.libraryId;
      next.push_back(rv);
    }
    // Drop rows that went away.
    for (auto& old : rows_) {
      bool kept = false;
      for (auto& n : next) kept |= n.id == old.id;
      if (!kept) rowsBox_->removeChild(old.box);
    }
    // Order children to match.
    std::vector<std::unique_ptr<Node>> ordered;
    for (auto& n : next)
      for (auto& c : rowsBox_->children)
        if (c.get() == n.box) ordered.push_back(std::move(c));
    rowsBox_->children = std::move(ordered);
    rows_ = std::move(next);
    for (auto& rv : rows_) {
      int extra = rv.kind == media::RowKind::Library ? 1 : 0;
      rv.list->setCount(int(rv.items.size()) + extra);
    }
    rowsBox_->invalidateLayout();
  }

  RowView makeRow(const media::Row& row) {
    RowView rv;
    rv.id = row.id;
    rv.kind = row.kind;
    rv.landscape = row.kind == media::RowKind::ContinueWatching || row.kind == media::RowKind::NextUp;
    rv.box = rowsBox_->add<Node>();
    rv.box->revealTarget = true;
    rv.box->axis = Axis::Column;
    rv.box->align = Align::Stretch;
    rv.title = rv.box->add<Label>(row.title, look::kRowTitle, FontWeight::SemiBold);
    rv.title->padding = Insets{look::kSide, 0, 0, 0};
    Vec2 img = rv.landscape ? kLandscape : kPoster;
    Vec2 cell = Card::sizeFor(Card::Style::Poster, img);
    auto* list = rv.box->add<VirtualList>(cell, rv.landscape ? 32.f : 28.f);
    list->width = 1920;
    list->height = cell.y + 64;
    list->padding = Insets{look::kSide, 26, look::kSide, 38};
    list->revealMargin = look::kSide;
    rv.list = list;
    std::string id = row.id;
    bool landscape = rv.landscape;
    list->create = [img, landscape]() -> std::unique_ptr<Node> {
      return std::make_unique<Card>(landscape ? Card::Style::Landscape : Card::Style::Poster, img);
    };
    list->bind = [this, id](Node* n, int i) { bindCard(id, static_cast<Card*>(n), i); };
    return rv;
  }

  RowView* rowById(const std::string& id) {
    for (auto& r : rows_)
      if (r.id == id) return &r;
    return nullptr;
  }

  void bindCard(const std::string& rowId, Card* c, int i) {
    RowView* rv = rowById(rowId);
    if (!rv) return;
    if (i >= int(rv->items.size())) {
      c->bindMore("See all");
      std::string libId = rv->libraryId;
      c->onActivate = [this, libId] {
        for (auto& l : home_.libraries)
          if (l.id == libId) b_.openLibrary(l);
      };
      return;
    }
    const media::Item& it = rv->items[i];
    c->bindItem(it, repo());
    media::Item item = it;
    using media::RequestStatus;
    if (!item.request.libraryId.empty() &&
        (item.request.status == RequestStatus::Available || item.request.status == RequestStatus::Partial)) {
      // Seerr says it is in the library: open the library's page.
      item.id = item.request.libraryId;
      item.request = {};
    }
    // Every card opens its page (an episode's page for episodes); Play
    // there starts it.
    c->onActivate = [this, item] { b_.openItem(item); };
  }

  void showHero(size_t i, bool keepClock = false) {
    if (i >= home_.featured.size()) return;
    if (!keepClock) heroClock_ = 0;
    bool same = i == heroIndex_ && heroShownId_ == home_.featured[i].id;
    heroIndex_ = i;
    const media::Item& it = home_.featured[i];
    heroShownId_ = it.id;
    media::Repository* r = repo();
    if (r) hero_->show(r->image(it.backdrop, 1920));
    if (same) return;
    bool hasLogo = it.logo.valid();
    heroLogo_->setVisible(hasLogo);
    if (hasLogo && r) heroLogo_->setRequest(r->image(it.logo, 800));
    heroTitle_->setVisible(!hasLogo);
    heroTitle_->setText(it.name);
    heroMeta_->setParts(metaParts(it, true));
    heroOverview_->setText(it.overview);
    bool playable = media::isPlayable(it);
    heroPlay_->setVisible(playable);
    heroPlay_->setLabel(it.user.inProgress() ? "Resume" : "Play");
    heroPlay_->setProgress(it.user.inProgress() && it.runtime > 0 ? float(it.user.position / it.runtime) : -1.f);
  }

  Backdrop* hero_ = nullptr;
  TopFade* fade_ = nullptr;
  ActionButton *signIn_ = nullptr, *settingsTab_ = nullptr, *youtubeTab_ = nullptr;
  ActionButton *downloadsTab_ = nullptr, *offlineTab_ = nullptr, *requestsTab_ = nullptr, *filesTab_ = nullptr;
  Node *start_ = nullptr, *startRow_ = nullptr, *startFirst_ = nullptr;
  Label* startTitle_ = nullptr;
  std::vector<media::Row> discover_;
  bool discoverAsked_ = false, discoverLogged_ = false, pendingDiscoverReady_ = false;
  double discoverAt_ = 0;
  std::string discoverSource_;
  ScrollList* page_ = nullptr;
  Node *tabs_ = nullptr, *libTabs_ = nullptr, *heroInfo_ = nullptr, *rowsBox_ = nullptr, *status_ = nullptr;
  ActionButton *search_ = nullptr, *homeTab_ = nullptr, *heroPlay_ = nullptr, *heroMore_ = nullptr,
               *retry_ = nullptr;
  Image* heroLogo_ = nullptr;
  Label *heroTitle_ = nullptr, *heroOverview_ = nullptr, *statusText_ = nullptr, *statusDetail_ = nullptr;
  MetaRow* heroMeta_ = nullptr;
  media::Home home_;
  std::vector<RowView> rows_;
  std::string libKey_, heroShownId_;
  size_t heroIndex_ = 0;
  double heroClock_ = 0;
  bool readyLogged_ = false, pendingReady_ = false, placedFocus_ = false;
  std::string readySource_;
};

}  // namespace

std::unique_ptr<Screen> makeHomeScreen(Browser& b) { return std::make_unique<HomeScreen>(b); }

}  // namespace mt::browse
