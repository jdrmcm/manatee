// The YouTube tab. With no account there is no feed: the page is built
// from this device. A hero shows the video to go on with (or the newest
// download), then rows: Continue watching, Downloaded, Watched, Channels.
// Offline it shows only downloads: Continue watching, Recently added and a
// row per channel. Search sits at the left of the bar, as on home.
//
// Signed in to YouTube, the account's feeds follow Continue watching:
// Home, Subscriptions, Watch Later, Playlists and History, each ending in
// a See all card, and Channels lists the subscriptions. Signed out, the
// bar offers Sign in. Offline the account's rows hide. Link phone opens
// Link with TV code, for casting from the phone's YouTube app.
//
// It works without a Jellyfin session; then the bar offers Jellyfin.
#include <cmath>

#include "browse/screens.h"
#include "browse/youtube_look.h"
#include "media/media_url.h"

namespace mt::browse {

using namespace ui;

namespace {

constexpr float kHeroHeight = 600;

class YoutubeScreen : public Screen {
 public:
  explicit YoutubeScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Stack;
    hero_ = root_->add<Backdrop>();
    hero_->solidFrom = 760;

    page_ = root_->add<ScrollList>();
    page_->width = 1920;
    page_->maxHeight = 1080;
    page_->align = Align::Stretch;
    page_->scroll.tau = 0.12f;

    Node* header = page_->add<Node>();
    header->axis = Axis::Column;
    header->align = Align::Stretch;
    Node* tabs = header->add<Node>();
    tabs->axis = Axis::Row;
    tabs->gap = 10;
    tabs->align = Align::Center;
    tabs->padding = Insets{look::kSide - 12, 36, look::kSide, 0};
    search_ = tabs->add<ActionButton>(Icon::Search, "", ActionButton::Kind::Tab);
    search_->onActivate = [this] { b_.openYoutubeSearch(); };
    tab_ = tabs->add<ActionButton>(Icon::None, "YouTube", ActionButton::Kind::Tab);
    tab_->setSelected(true);
    tab_->onActivate = [this] {
      page_->scroll.set(0);
      page_->invalidateLayout();
    };
    ytSignIn_ = tabs->add<ActionButton>(Icon::None, "Sign in", ActionButton::Kind::Tab);
    ytSignIn_->onActivate = [this] { b_.openYoutubeSignIn(); };
    ytSignIn_->setVisible(false);
    // Link with TV code, for casting from the phone's YouTube app.
    link_ = tabs->add<ActionButton>(Icon::None, "Link phone", ActionButton::Kind::Tab);
    link_->onActivate = [this] { b_.openYoutubeLink(); };
    link_->setVisible(b_.host().castStatus().available);
    offlineChip_ = tabs->add<Label>("Downloads only", look::kMeta, FontWeight::Medium);
    offlineChip_->color = theme().textDim;
    offlineChip_->padding = Insets{14, 4, 0, 0};
    tabs->add<Node>()->grow = 1;
    url_ = tabs->add<ActionButton>(Icon::None, "Paste URL", ActionButton::Kind::Tab);
    url_->onActivate = [this] { b_.openMediaUrl(); };
    downloads_ = tabs->add<ActionButton>(Icon::Download, "Downloads", ActionButton::Kind::Tab);
    downloads_->onActivate = [this] { b_.openDownloads(); };
    // No Jellyfin session: the way to one.
    signIn_ = tabs->add<ActionButton>(Icon::None, "Jellyfin", ActionButton::Kind::Tab);
    signIn_->onActivate = [this] { b_.host().signIn(); };
    settings_ = tabs->add<ActionButton>(Icon::Gear, "Settings", ActionButton::Kind::Tab);
    settings_->onActivate = [this] { b_.openSettings(); };

    heroInfo_ = header->add<Node>();
    heroInfo_->axis = Axis::Column;
    heroInfo_->height = kHeroHeight - 100;
    heroInfo_->justify = Align::End;
    heroInfo_->padding = Insets{look::kSide, 0, 0, 34};
    heroInfo_->gap = 16;
    heroKind_ = heroInfo_->add<Label>("", look::kMeta, FontWeight::SemiBold);
    heroKind_->accentColor = true;
    heroTitle_ = heroInfo_->add<Label>("", look::kHero, FontWeight::SemiBold);
    heroTitle_->setWrap(1300, 2);
    heroMeta_ = heroInfo_->add<MetaRow>();
    Node* buttons = heroInfo_->add<Node>();
    buttons->axis = Axis::Row;
    buttons->gap = 18;
    buttons->padding = Insets{0, 12, 0, 0};
    heroPlay_ = buttons->add<ActionButton>(Icon::Play, "Play", ActionButton::Kind::Primary);
    heroPlay_->onActivate = [this] { b_.host().play(hero_item_, false); };
    heroMore_ = buttons->add<ActionButton>(Icon::None, "Details", ActionButton::Kind::Secondary);
    heroMore_->onActivate = [this] { b_.openItem(hero_item_); };
    heroInfo_->setVisible(false);

    // yt-dlp missing: YouTube pages browse, but nothing plays.
    notice_ = page_->add<Node>();
    notice_->axis = Axis::Row;
    notice_->align = Align::Center;
    notice_->gap = 20;
    notice_->padding = Insets{look::kSide, 24, 0, 10};
    noticeText_ = notice_->add<Label>("", look::kBody, FontWeight::Medium);
    noticeText_->color = theme().textDim;
    getTools_ = notice_->add<ActionButton>(Icon::Download, "Get yt-dlp", ActionButton::Kind::Pill);
    getTools_->onActivate = [this] {
      if (auto* t = b_.host().mediaTools()) t->update();
    };
    notice_->setVisible(false);

    // The account went away on its own (revoked on Google's side).
    accountNotice_ = page_->add<Node>();
    accountNotice_->axis = Axis::Row;
    accountNotice_->align = Align::Center;
    accountNotice_->gap = 20;
    accountNotice_->padding = Insets{look::kSide, 24, 0, 10};
    accountText_ = accountNotice_->add<Label>("", look::kBody, FontWeight::Medium);
    accountText_->color = theme().textDim;
    auto* again = accountNotice_->add<ActionButton>(Icon::None, "Sign in", ActionButton::Kind::Pill);
    again->onActivate = [this] { b_.openYoutubeSignIn(); };
    accountNotice_->setVisible(false);

    status_ = page_->add<Node>();
    status_->axis = Axis::Column;
    status_->padding = Insets{look::kSide, 160, 0, 0};
    status_->gap = 24;
    statusText_ = status_->add<Label>("", look::kTitle, FontWeight::SemiBold);
    statusDetail_ = status_->add<Label>("", look::kBody);
    statusDetail_->color = theme().textDim;
    statusDetail_->setWrap(1100, 3);
    Node* sb = status_->add<Node>();
    sb->axis = Axis::Row;
    sb->gap = 18;
    sb->padding = Insets{0, 12, 0, 0};
    statusSearch_ = sb->add<ActionButton>(Icon::Search, "Search YouTube", ActionButton::Kind::Primary);
    statusSearch_->onActivate = [this] { b_.openYoutubeSearch(); };
    status_->setVisible(false);

    rowsBox_ = page_->add<Node>();
    rowsBox_->axis = Axis::Column;
    rowsBox_->align = Align::Stretch;
    rowsBox_->gap = 6;
    page_->add<Node>()->height = 120;
    page_->anchor = 70;
    load();
  }

  Node* initialFocus() override {
    if (heroInfo_->shown()) return heroPlay_;
    if (status_->shown()) return statusSearch_;
    for (auto& r : rows_)
      if (Node* n = r.list->built(std::max(0, r.list->focusedIndex()))) return n;
    return search_;
  }

  void refresh() override { load(); }
  void resumed() override { load(); }

  void update(float dt) override {
    hero_->setDim(clampf(page_->scroll.value / 420.f, 0, 1));
    heroBackdrop_.step(hero_);
    media::Repository* r = repo();
    media::YoutubeRepository* y = yt::youtube(r);
    if (!r || !y) return;
    bool online = y->online();
    offlineChip_->setVisible(!online);
    signIn_->setVisible(!r->signedIn());
    ytSignIn_->setVisible(online && y->auth() && !y->signedIn());
    link_->setVisible(online && b_.host().castStatus().available);
    url_->setVisible(online);
    std::string notice = y->auth() && online ? y->auth()->notice() : std::string();
    if (notice != accountText_->text()) {
      accountText_->setText(notice);
      accountNotice_->setVisible(!notice.empty());
    }
    if (y->version() != ytVersion_) load();
    media::MediaTools* t = b_.host().mediaTools();
    uint64_t tv = t ? t->version() : 0;
    if (tv != toolsVersion_ || online != noticeOnline_) {
      toolsVersion_ = tv;
      noticeOnline_ = online;
      syncNotice();
    }
  }

 private:
  void syncNotice() {
    media::MediaTools* t = b_.host().mediaTools();
    if (!t || !noticeOnline_) {
      notice_->setVisible(false);
      return;
    }
    media::ToolsStatus st = t->status();
    if (st.checking) return;
    bool missing = !st.ytdlp.found() || !st.denoUsable;
    notice_->setVisible(missing || st.updating);
    if (st.updating) {
      noticeText_->setText(st.message.empty() ? "Getting yt-dlp\xE2\x80\xA6" : st.message);
      getTools_->setVisible(false);
    } else if (missing) {
      noticeText_->setText(!st.ytdlp.found() ? "Videos play through yt-dlp, which is not installed yet."
                                              : "YouTube needs Deno next to yt-dlp to play videos.");
      getTools_->setLabel(!st.ytdlp.found() ? "Get yt-dlp" : "Get Deno and yt-dlp");
      getTools_->setVisible(t->networkAllowed());
    }
  }

  void load() {
    media::YoutubeRepository* y = yt::youtube(repo());
    if (!y) return;
    online_ = y->online();
    ytVersion_ = y->version();
    std::weak_ptr<bool> alive = alive_;
    y->home([this, alive](const media::Result<std::vector<media::Row>>& res) {
      if (alive.expired() || !res.ok) return;
      apply(res.value);
    });
  }

  void apply(const std::vector<media::Row>& rows) {
    data_ = rows;
    // Rows are matched by id so focus and scroll survive a refresh.
    std::vector<yt::VideoRow> next;
    for (auto& row : data_) {
      yt::VideoRow* existing = nullptr;
      for (auto& rv : rows_)
        if (rv.id == row.id) existing = &rv;
      std::string id = row.id;
      std::function<void()> seeAll;
      media::YtFeedKind kind;
      if (media::feedFromName(row.libraryId, kind)) seeAll = [this, kind] { b_.openFeed(kind); };
      yt::VideoRow rv = existing ? *existing
                                 : yt::makeVideoRow(b_, rowsBox_, id, row.title, [this, id] { return itemsOf(id); },
                                                    true, seeAll);
      rv.title->setText(row.title);
      next.push_back(rv);
    }
    for (auto& old : rows_) {
      bool kept = false;
      for (auto& n : next) kept |= n.id == old.id;
      if (!kept) rowsBox_->removeChild(old.box);
    }
    std::vector<std::unique_ptr<Node>> ordered;
    for (auto& n : next)
      for (auto& c : rowsBox_->children)
        if (c && c.get() == n.box) ordered.push_back(std::move(c));
    rowsBox_->children = std::move(ordered);
    rows_ = std::move(next);
    for (auto& rv : rows_) {
      const std::vector<media::Item>* items = itemsOf(rv.id);
      bool more = rv.id.rfind("feed:", 0) == 0;  // ends in See all
      rv.list->setCount(items ? int(items->size()) + (more ? 1 : 0) : 0);
      rv.list->rebindAll();
    }
    rowsBox_->invalidateLayout();

    // The hero: what to go on with, else the newest download, else the
    // last one watched.
    const media::Item* pick = nullptr;
    for (const char* id : {"continue", "feed:home", "downloaded", "added", "watched"})
      if (const auto* v = itemsOf(id); v && !v->empty() && !pick && v->front().kind == media::ItemKind::Video) {
        pick = &v->front();
        std::string s = id;
        heroKind_->setText(s == "continue"    ? "CONTINUE WATCHING"
                           : s == "feed:home" ? "RECOMMENDED"
                           : s == "watched"   ? "WATCHED LAST"
                                              : "DOWNLOADED");
      }
    heroInfo_->setVisible(pick != nullptr);
    if (pick) showHero(*pick);
    else hero_->show({});

    bool empty = rows_.empty();
    status_->setVisible(empty);
    if (empty) {
      if (online_) {
        statusText_->setText("Find something to watch");
        media::YoutubeRepository* y = yt::youtube(repo());
        bool canSignIn = y && y->auth() && !y->signedIn();
        statusDetail_->setText(canSignIn ? "Videos you play or download and channels you open show up here. Sign in "
                                           "to add your home feed and subscriptions."
                                         : "Videos you play or download and channels you open show up here.");
        statusSearch_->setLabel("Search YouTube");
      } else {
        statusText_->setText("No YouTube downloads");
        statusDetail_->setText("Download videos from their pages to watch them without a connection.");
        statusSearch_->setLabel("Search downloads");
      }
    }
    if (!placedFocus_ && (pick || empty)) {
      placedFocus_ = true;
      Node* f = b_.focus().focused();
      if (!f || f == tab_ || f == search_) b_.focus().setFocus(pick ? heroPlay_ : statusSearch_);
    }
  }

  void showHero(const media::Item& it) {
    bool same = it.id == hero_item_.id;
    hero_item_ = it;
    if (!same) heroBackdrop_.show(hero_, repo(), it);
    heroTitle_->setText(it.name);
    std::vector<MetaRow::Part> parts;
    for (const std::string& s : {it.channel, it.views, it.published})
      if (!s.empty()) parts.push_back({MetaRow::Kind::Text, s});
    if (it.runtime > 0) parts.push_back({MetaRow::Kind::Text, yt::clockText(it.runtime)});
    heroMeta_->setParts(parts);
    bool resume = it.user.inProgress() && it.runtime > 0;
    heroPlay_->setLabel(resume ? "Resume" : "Play");
    heroPlay_->setProgress(resume ? float(it.user.position / it.runtime) : -1.f);
  }

  const std::vector<media::Item>* itemsOf(const std::string& id) const {
    for (auto& r : data_)
      if (r.id == id) return &r.items;
    return nullptr;
  }

  Backdrop* hero_ = nullptr;
  yt::VideoBackdrop heroBackdrop_;
  media::Item hero_item_;
  ScrollList* page_ = nullptr;
  ActionButton *search_ = nullptr, *tab_ = nullptr, *url_ = nullptr, *downloads_ = nullptr, *signIn_ = nullptr,
               *ytSignIn_ = nullptr, *link_ = nullptr,
               *settings_ = nullptr, *heroPlay_ = nullptr, *heroMore_ = nullptr, *statusSearch_ = nullptr,
               *getTools_ = nullptr;
  Label *offlineChip_ = nullptr, *heroKind_ = nullptr, *heroTitle_ = nullptr, *statusText_ = nullptr,
        *statusDetail_ = nullptr, *noticeText_ = nullptr, *accountText_ = nullptr;
  MetaRow* heroMeta_ = nullptr;
  Node *heroInfo_ = nullptr, *status_ = nullptr, *rowsBox_ = nullptr, *notice_ = nullptr, *accountNotice_ = nullptr;
  std::vector<media::Row> data_;
  std::vector<yt::VideoRow> rows_;
  uint64_t ytVersion_ = 0, toolsVersion_ = ~0ull;
  bool online_ = false, noticeOnline_ = false, placedFocus_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeYoutubeScreen(Browser& b) { return std::make_unique<YoutubeScreen>(b); }

}  // namespace mt::browse
