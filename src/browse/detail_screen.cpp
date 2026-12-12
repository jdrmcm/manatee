// Movie, show and episode pages. The hero: backdrop, logo or title, a line
// of facts (year, rating, runtime and when it would end, genres; for shows
// the network, whether it goes on, seasons and episodes), ratings and
// picture and sound badges, synopsis, actions, and who stars in it and
// directed it. Rows below fill in as they arrive: seasons and episodes,
// trailers and extras, chapters, cast and crew, the rest of the box set,
// titles like it, Seerr's recommendations; then the facts in columns
// (studio, dates, money, languages, picture and sound), links as QR codes
// and the tags. Nothing waits for Seerr; what has no data stays out. The
// download
// button shows the download state; on a show it opens a short list (this
// season, the whole show, the focused episode, manage).
//
// An episode page adds a Show button (the show page on this season, with
// this episode focused) and its season's episodes as a row with this one
// marked. Picking another episode there replaces the page rather than
// stacking a new one, so Back still goes where the first one came from.
//
// Titles from Seerr that are not in the library get the same page with
// Request in place of Play, and a state button (Requested, Approved,
// download progress, Declined, Failed) that opens the requests view. Once
// Seerr says the title is in the library, Play links to the library item.
// Library shows missing seasons Seerr knows about get Request too.
#include <cctype>
#include <cmath>
#include <map>

#include "browse/cards.h"
#include "browse/detail_parts.h"
#include "browse/screens.h"
#include "media/item_facts.h"
#include "media/tracks.h"
#include "ui/collections.h"

namespace mt::browse {

using namespace ui;
using media::ItemKind;

namespace {

const Vec2 kEpisode{416, 234};
const Vec2 kPerson{156, 156};
const Vec2 kExtra{408, 230};
const Vec2 kChapter{320, 180};
constexpr float kHeroWidth = 1040, kSideWidth = 560;

std::string clock(double seconds) {
  int s = int(seconds);
  char buf[32];
  if (s >= 3600)
    std::snprintf(buf, sizeof buf, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
  else
    std::snprintf(buf, sizeof buf, "%d:%02d", s / 60, s % 60);
  return buf;
}

// Dims the page behind a popup.
class Scrim : public Node {
 public:
  void drawSelf(Painter& p) override { p.rect(frame, 0, Color::hex(0x00000099)); }
};

std::string joined(const std::vector<std::string>& v, size_t max, const char* sep = ", ") {
  std::string s;
  for (size_t i = 0; i < v.size() && i < max; ++i) s += (i ? sep : "") + v[i];
  if (v.size() > max) s += " and " + std::to_string(v.size() - max) + " more";
  return s;
}

std::string plural(int n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

// "2019-2023", "2024-" while it runs (with en dashes), "2024".
std::string yearsOf(const media::Item& it) {
  if (!it.year) return {};
  std::string y = std::to_string(it.year);
  if (it.status == "Continuing") return y + "\xE2\x80\x93";
  if (it.endDate.size() >= 4 && it.endDate.substr(0, 4) != y) return y + "\xE2\x80\x93" + it.endDate.substr(0, 4);
  return y;
}

std::string percent(float k) { return std::to_string(int(std::floor(clampf(k, 0, 1) * 100))) + "%"; }

constexpr float kRequestPoll = 10;

Icon seasonIcon(media::RequestStatus s) {
  using media::RequestStatus;
  switch (s) {
    case RequestStatus::Available: return Icon::Check;
    case RequestStatus::Pending:
    case RequestStatus::Approved: return Icon::Clock;
    case RequestStatus::Downloading:
    case RequestStatus::Partial: return Icon::Download;
    default: return Icon::None;
  }
}

bool canAsk(media::RequestStatus s) {
  return s == media::RequestStatus::None || s == media::RequestStatus::Declined;
}

// Season picker: a list with a check per season and a Request button.
class SeasonPicker : public ui::Box {
 public:
  struct Entry {
    int number;
    std::string name, detail;
  };
  SeasonPicker(const std::vector<Entry>& seasons, std::function<void(std::vector<int>)> onRequest)
      : entries_(seasons), onRequest_(std::move(onRequest)) {
    const Theme& th = theme();
    popup = true;
    radius = th.radiusPanel - 6;
    shadowBlur = 40;
    axis = Axis::Column;
    padding = Insets{14, 18, 14, 18};
    gap = 4;
    align = Align::Stretch;
    width = 600;
    auto* header = add<Label>("Request", look::kMeta, FontWeight::SemiBold);
    header->color = th.textDim;
    header->padding = Insets{18, 4, 18, 6};
    auto* list = add<ScrollList>();
    list->align = Align::Stretch;
    list->maxHeight = 560;
    all_ = list->add<ListItem>("All seasons", std::to_string(seasons.size()) + " seasons", true);
    all_->onActivate = [this] {
      bool on = !all_->selected;
      all_->selected = on;
      for (auto* it : items_) it->selected = on;
      changed();
    };
    for (auto& e : seasons) {
      auto* it = list->add<ListItem>(e.name, e.detail, true);
      it->onActivate = [this, it] {
        it->selected = !it->selected;
        bool every = true;
        for (auto* x : items_) every &= x->selected;
        all_->selected = every;
        changed();
      };
      items_.push_back(it);
    }
    Node* row = add<Node>();
    row->axis = Axis::Row;
    row->padding = Insets{8, 14, 8, 4};
    confirm_ = row->add<ActionButton>(Icon::Plus, "", ActionButton::Kind::Primary);
    confirm_->onActivate = [this] {
      std::vector<int> picked;
      for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i]->selected) picked.push_back(entries_[i].number);
      if (!picked.empty() && onRequest_) onRequest_(picked);
    };
    changed();
  }
  Node* firstNode() const { return confirm_; }

 private:
  void changed() {
    int n = 0;
    for (auto* it : items_) n += it->selected ? 1 : 0;
    confirm_->setLabel(n == 0 ? "Pick seasons" : "Request " + std::to_string(n) + (n == 1 ? " season" : " seasons"));
    confirm_->enabled = n > 0;
    for (auto* it : items_) it->invalidate();
    all_->invalidate();
    confirm_->invalidate();
  }
  std::vector<Entry> entries_;
  std::function<void(std::vector<int>)> onRequest_;
  ListItem* all_ = nullptr;
  std::vector<ListItem*> items_;
  ActionButton* confirm_ = nullptr;
};

class DetailScreen : public Screen {
 public:
  DetailScreen(Browser& b, media::Item item, std::string focusSeason = {}, std::string focusEpisode = {})
      : Screen(b),
        item_(std::move(item)),
        external_(media::isRequestItem(item_)),
        focusSeason_(std::move(focusSeason)),
        focusEpisode_(std::move(focusEpisode)) {
    // Opened on an episode: focus goes there, not to Play.
    wantEpisode_ = !focusEpisode_.empty();
    movedFocus_ = wantEpisode_;
  }

  void build() override {
    root_->axis = Axis::Stack;
    backdrop_ = root_->add<Backdrop>();
    backdrop_->solidFrom = 860;

    page_ = root_->add<ScrollList>();
    page_->width = 1920;
    page_->maxHeight = 1080;
    page_->align = Align::Stretch;
    page_->scroll.tau = 0.12f;
    page_->margin = 40;

    // The hero: the title and what to do on the left, who is in it on the
    // right, both resting on the bottom.
    header_ = page_->add<Node>();
    header_->axis = Axis::Row;
    header_->align = Align::End;
    header_->gap = 88;
    header_->padding = Insets{look::kSide, 150, look::kSide, 20};
    header_->height = 820;
    Node* hero = header_->add<Node>();
    hero->axis = Axis::Column;
    hero->gap = 16;
    hero->width = kHeroWidth;

    logo_ = hero->add<Image>();
    logo_->width = 620;
    logo_->height = 180;
    logo_->contain = true;
    logo_->focus = {0, 1};
    logo_->placeholder = {0, 0, 0, 0};
    title_ = hero->add<Label>("", look::kHero, FontWeight::SemiBold);
    title_->setWrap(kHeroWidth, 2);
    original_ = hero->add<Label>("", look::kRowTitle, FontWeight::Medium);
    original_->setWrap(kHeroWidth, 1);
    original_->color = theme().textDim;
    meta_ = hero->add<MetaRow>();
    meta_->dots = true;
    ratings_ = hero->add<MetaRow>();
    tagline_ = hero->add<Label>("", look::kBody, FontWeight::Medium);
    tagline_->setWrap(kHeroWidth, 1);
    tagline_->color = theme().textMeta;
    overview_ = hero->add<Label>("", look::kBody);
    overview_->setWrap(960, 3);
    overview_->lineSpacing = 1.42f;
    overview_->color = theme().textCopy;

    Node* actions = hero->add<Node>();
    actions->axis = Axis::Row;
    actions->gap = 18;
    actions->align = Align::Center;
    actions->padding = Insets{0, 14, 0, 0};
    play_ = actions->add<ActionButton>(Icon::Play, "Play", ActionButton::Kind::Primary);
    play_->onActivate = [this] { playMain(false); };
    // Seerr: ask for it, and where the request stands.
    request_ = actions->add<ActionButton>(Icon::Plus, "Request",
                                          external_ ? ActionButton::Kind::Primary : ActionButton::Kind::Secondary);
    request_->onActivate = [this] { requestPressed(); };
    request_->setVisible(false);
    state_ = actions->add<ActionButton>(Icon::Clock, "", ActionButton::Kind::Secondary);
    state_->onActivate = [this] { statePressed(); };
    state_->setVisible(false);
    restart_ = actions->add<ActionButton>(Icon::Restart, "Start over", ActionButton::Kind::Secondary);
    restart_->onActivate = [this] { playMain(true); };
    watched_ = actions->add<ActionButton>(Icon::Check, "", ActionButton::Kind::Secondary);
    watched_->onActivate = [this] { toggleWatched(); };
    download_ = actions->add<ActionButton>(Icon::Download, "", ActionButton::Kind::Secondary);
    download_->onActivate = [this] { downloadPressed(); };
    download_->setVisible(false);
    // Episodes: the show's page, on this season.
    show_ = actions->add<ActionButton>(Icon::Grid, "Show", ActionButton::Kind::Secondary);
    show_->onActivate = [this] { b_.openShow(item_); };
    show_->setVisible(false);
    playInfo_ = actions->add<Label>("", look::kMeta, FontWeight::Medium);
    playInfo_->color = theme().textDim;
    playInfo_->padding = Insets{10, 0, 0, 0};

    // Beside the synopsis: who stars in it, who made it.
    side_ = header_->add<Node>();
    side_->axis = Axis::Column;
    side_->gap = 6;
    side_->width = kSideWidth;
    side_->padding = Insets{0, 0, 0, 112};
    for (int i = 0; i < 2; ++i) {
      sideHead_[i] = side_->add<Label>("", look::kSmall, FontWeight::Medium);
      sideHead_[i]->color = theme().textDim;
      if (i == 1) sideHead_[i]->padding = Insets{0, 14, 0, 0};
      sideText_[i] = side_->add<Label>("", look::kMeta);
      sideText_[i]->setWrap(kSideWidth, 2);
      sideText_[i]->color = theme().textMeta;
    }

    // Shows: season tabs, episodes, focused episode synopsis.
    seasonsBox_ = page_->add<Node>();
    seasonsBox_->axis = Axis::Column;
    seasonsBox_->align = Align::Stretch;
    // Episode pages: the season's name over its row, no tabs.
    seasonTitle_ = seasonsBox_->add<Label>("", look::kRowTitle, FontWeight::SemiBold);
    seasonTitle_->padding = Insets{look::kSide, 10, 0, 0};
    seasonTitle_->setVisible(false);
    seasonTabs_ = seasonsBox_->add<Node>();
    seasonTabs_->axis = Axis::Row;
    seasonTabs_->gap = 10;
    seasonTabs_->padding = Insets{look::kSide - 14, 10, 0, 0};
    Vec2 cell = Card::sizeFor(Card::Style::Landscape, kEpisode);
    episodes_ = seasonsBox_->add<VirtualList>(cell, 30.f);
    episodes_->width = 1920;
    episodes_->height = cell.y + 60;
    episodes_->padding = Insets{look::kSide, 24, look::kSide, 36};
    episodes_->revealMargin = look::kSide;
    episodes_->create = [] { return std::make_unique<Card>(Card::Style::Landscape, kEpisode); };
    episodes_->bind = [this](Node* n, int i) {
      auto* c = static_cast<Card*>(n);
      if (i >= int(episodeItems_.size())) return c->bindPlaceholder();
      c->bindEpisode(episodeItems_[i], repo());
      media::Item ep = episodeItems_[i];
      bool here = isEpisode() && ep.id == item_.id;
      c->setMarked(here);
      if (external_)
        c->onActivate = nullptr;  // not in the library: nothing to open
      else if (here)
        c->onActivate = [this] { b_.focus().setFocus(play_); };
      else if (isEpisode())
        c->onActivate = [this, ep] { b_.replaceItem(ep); };
      else
        c->onActivate = [this, ep] { b_.openItem(ep); };
    };
    episodeInfo_ = seasonsBox_->add<Label>("", look::kBody);
    episodeInfo_->setWrap(1400, 2);
    episodeInfo_->color = theme().textDim;
    episodeInfo_->lineSpacing = 1.4f;
    episodeInfo_->padding = Insets{look::kSide, 0, 0, 20};
    seasonsBox_->setVisible(false);

    // Trailers and special features play from here.
    extras_ = addCardRow(page_, "Trailers and Extras", Card::Style::Landscape, kExtra, 32.f, [this](Card* c, int i) {
      if (i >= int(extras_.items.size())) return c->bindPlaceholder();
      media::Item x = extras_.items[i];
      c->bindExtra(x, repo());
      c->onActivate = [this, x] { b_.host().play(x, true); };
    });
    // Chapters start the film at their time.
    chapters_ = addCardRow(page_, "Chapters", Card::Style::Landscape, kChapter, 24.f, [this](Card* c, int i) {
      c->bindChapter(item_, i, repo());
      double at = i < int(item_.details.chapters.size()) ? item_.details.chapters[i].start : 0;
      c->onActivate = [this, at] { b_.host().playFrom(item_, at); };
    });

    castBox_ = page_->add<Node>();
    castBox_->axis = Axis::Column;
    castBox_->align = Align::Stretch;
    castBox_->revealTarget = true;
    auto* castTitle = castBox_->add<Label>("Cast and Crew", look::kRowTitle, FontWeight::SemiBold);
    castTitle->padding = Insets{look::kSide, 10, 0, 0};
    Vec2 pcell = Card::sizeFor(Card::Style::Person, kPerson);
    pcell.x = 196;
    cast_ = castBox_->add<VirtualList>(pcell, 14.f);
    cast_->width = 1920;
    cast_->height = pcell.y + 56;
    cast_->padding = Insets{look::kSide - (196 - kPerson.x) * 0.5f, 22, look::kSide, 34};
    cast_->revealMargin = look::kSide;
    cast_->create = [] { return std::make_unique<Card>(Card::Style::Person, kPerson, 196); };
    cast_->bind = [this](Node* n, int i) {
      if (i >= int(cast_items_.size())) return;
      auto* c = static_cast<Card*>(n);
      c->bindPerson(cast_items_[i], repo());
      media::Person p = cast_items_[i];
      c->onActivate = [this, p] { b_.openPerson(p, item_.backdrop); };
    };
    castBox_->setVisible(false);

    auto posterRow = [this](CardRow* row, const std::string& title, bool requestable) {
      *row = addCardRow(page_, title, Card::Style::Poster, kRowPoster, 28.f, [this, row, requestable](Card* c, int i) {
        if (i >= int(row->items.size())) return c->bindPlaceholder();
        c->markRequestable = requestable;
        c->bindItem(row->items[i], repo());
        media::Item target = openTarget(row->items[i]);
        bool here = target.id == item_.id;
        c->setMarked(here);
        if (here)
          c->onActivate = [this] { b_.focus().setFocus(initialFocus()); };
        else
          c->onActivate = [this, target] { b_.openItem(target); };
      });
    };
    posterRow(&collection_, "Collection", false);
    posterRow(&similar_, "More Like This", false);
    posterRow(&recommended_, "Recommended", true);

    // The facts in columns, the links and the tags.
    infoBox_ = page_->add<Node>();
    infoBox_->axis = Axis::Column;
    infoBox_->gap = 26;
    infoBox_->padding = Insets{look::kSide, 18, look::kSide, 0};
    infoBox_->revealTarget = true;
    infoBox_->add<Label>("About", look::kRowTitle, FontWeight::SemiBold);
    Node* cols = infoBox_->add<Node>();
    cols->axis = Axis::Row;
    cols->gap = 64;
    // Four columns: the basics; releases and money; languages over
    // picture and sound; links.
    facts_ = cols->add<FactColumn>("Information", 420);
    Node* second = second_ = cols->add<Node>();
    second->axis = Axis::Column;
    second->gap = 34;
    release_ = second->add<FactColumn>("Release", 340);
    money_ = second->add<FactColumn>("Box Office", 340);
    Node* third = third_ = cols->add<Node>();
    third->axis = Axis::Column;
    third->gap = 34;
    langs_ = third->add<FactColumn>("Languages", 380);
    tech_ = third->add<FactColumn>("Picture and Sound", 380);
    links_ = cols->add<Node>();
    links_->axis = Axis::Column;
    links_->gap = 14;
    links_->add<Label>("Links", look::kMeta, FontWeight::SemiBold)->padding = Insets{0, 0, 0, 2};
    linkRow_ = links_->add<Node>();
    linkRow_->axis = Axis::Row;
    linkRow_->gap = 28;
    links_->setVisible(false);
    tags_ = infoBox_->add<Label>("", look::kSmall);
    tags_->setWrap(1700, 2);
    tags_->color = theme().textFaint;
    infoBox_->setVisible(false);
    page_->add<Node>()->height = 80;

    show(item_);
    load();
  }

  Node* initialFocus() override {
    if (scrim_)
      return popup_       ? popup_->selectedNode()
             : picker_    ? picker_->firstNode()
             : linkPopup_ ? linkPopup_->closeButton()
                          : nullptr;
    if (wantEpisode_)
      if (Node* n = wantedCard()) return n;
    if (play_->visible && play_->enabled) return play_;
    if (request_->visible && request_->enabled) return request_;
    if (state_->visible) return state_;
    if (seasonsBox_->visible)
      if (Node* n = episodes_->built(std::max(0, episodes_->focusedIndex()))) return n;
    return watched_;
  }

  void refresh() override { load(); }

  std::string seriesPage() const override { return isShow() && !external_ ? item_.id : std::string(); }

  void focusEpisode(const std::string& seasonId, const std::string& episodeId) override {
    focusSeason_ = seasonId;
    focusEpisode_ = episodeId;
    wantEpisode_ = !episodeId.empty();
    wantT_ = 0;
    movedFocus_ = true;
    for (size_t i = 0; i < seasons_.size(); ++i)
      if (seasons_[i].id == seasonId && int(i) != seasonIndex_) return selectSeason(int(i));
    int at = episodeIndex(episodeId);
    if (at >= 0) episodes_->scrollToIndex(at, true);
  }

  void played(const media::Item& it) override {
    // Up Next moved on to another episode: this page follows it.
    if (!isEpisode() || it.kind != ItemKind::Episode || it.id == item_.id || it.seriesId != item_.seriesId) return;
    item_ = it;
    show(item_);
    load();
    b_.focus().setFocus(play_);
  }

  Node* focusRoot() override { return scrim_ ? scrim_ : root_; }

  bool back() override {
    if (scrim_) {
      closePopup();
      return true;
    }
    return false;
  }

  void update(float dt) override {
    backdrop_->setDim(clampf(page_->scroll.value / 360.f, 0, 1));
    // "Ends at" follows the clock.
    clockT_ += dt;
    if (clockT_ > 20) {
      clockT_ = 0;
      if (!isShow()) updateMeta();
    }
    syncDownload(dt);
    syncRequest(dt);
    // Synopsis of the focused episode under the row.
    Node* f = b_.focus().focused();
    int idx = -1;
    for (Node* n = f; n; n = n->parent)
      if (n->parent == episodes_) idx = episodes_->indexOf(n);
    if (idx < 0 && !episodeItems_.empty()) idx = std::max(0, episodes_->focusedIndex());
    if (idx != shownEpisode_ && idx >= 0 && idx < int(episodeItems_.size())) {
      shownEpisode_ = idx;
      const media::Item& e = episodeItems_[idx];
      episodeInfo_->setText(e.overview.empty() ? e.name : e.overview);
    }
    // Season tabs switch once focus rests on one, so passing over tabs
    // does not load every season.
    int focusedTab = -1;
    for (size_t i = 0; i < seasonButtons_.size(); ++i)
      if (seasonButtons_[i]->focused) focusedTab = int(i);
    tabDwell_ = focusedTab >= 0 && focusedTab == lastTab_ ? tabDwell_ + dt : 0;
    lastTab_ = focusedTab;
    if (focusedTab >= 0 && focusedTab != seasonIndex_ && tabDwell_ > 0.25f) selectSeason(focusedTab);

    // Up and down between actions, season tabs and episodes go through the
    // selected season; on an episode page, between Play and this episode.
    Node* tab = seasonIndex_ >= 0 && seasonIndex_ < int(seasonButtons_.size()) ? seasonButtons_[seasonIndex_] : nullptr;
    Node* up = tab;
    if (isEpisode()) {
      int at = episodeIndex(item_.id);
      tab = at >= 0 ? episodes_->built(at) : nullptr;
      up = play_->visible && play_->enabled ? play_ : nullptr;
    }
    Node* down = seasonsBox_->visible ? tab : nullptr;
    for (ActionButton* b : {play_, request_, state_, restart_, watched_, download_, show_})
      b->navNext[int(Dir::Down)] = down;
    for (int i = 0; i < episodes_->count(); ++i)
      if (Node* n = episodes_->built(i)) n->navNext[int(Dir::Up)] = up;
    // Down from the last row reaches the link codes, which sit to the right.
    Node* firstLink = links_->visible && !linkRow_->children.empty() ? linkRow_->children[0].get() : nullptr;
    VirtualList* last = nullptr;
    for (VirtualList* l : {episodes_, extras_.list, chapters_.list, cast_, collection_.list, similar_.list,
                           recommended_.list})
      if (l->shown() && l->count() > 0) last = l;
    for (VirtualList* l : {episodes_, extras_.list, chapters_.list, cast_, collection_.list, similar_.list,
                           recommended_.list})
      for (int i = 0; i < l->count(); ++i)
        if (Node* n = l->built(i)) n->navNext[int(Dir::Down)] = l == last ? firstLink : nullptr;
    // Opened on an episode (from an episode page): focus it once it is
    // built, unless that takes so long the user has moved on.
    wantT_ = wantEpisode_ ? wantT_ + dt : 0;
    if (wantT_ > 3) wantEpisode_ = false;
    if (wantEpisode_ && !scrim_)
      if (Node* n = wantedCard(); n && n->shown()) {
        b_.focus().setFocus(n);
        wantEpisode_ = false;
      }

    // Play shows up once the next episode is known: take focus if the
    // user has not moved it yet.
    if (!movedFocus_) {
      Node* f = b_.focus().focused();
      if (f && f != firstFocus_ && firstFocus_) movedFocus_ = true;
      if (!firstFocus_ && f) firstFocus_ = f;
      if (!movedFocus_ && play_->visible && f == firstFocus_ && f != play_) {
        b_.focus().setFocus(play_);
        firstFocus_ = play_;
      }
    }
  }

 private:
  bool isShow() const { return item_.kind == ItemKind::Series; }
  bool isEpisode() const { return item_.kind == ItemKind::Episode; }

  int episodeIndex(const std::string& id) const {
    for (size_t i = 0; i < episodeItems_.size(); ++i)
      if (episodeItems_[i].id == id) return int(i);
    return -1;
  }

  // The card of the episode to focus, once the row has it built.
  Node* wantedCard() {
    int at = episodeIndex(focusEpisode_);
    if (at < 0 || seasonIndex_ < 0 || seasonIndex_ >= int(seasons_.size()) ||
        seasons_[seasonIndex_].id != focusSeason_)
      return nullptr;
    return episodes_->built(at);
  }

  void show(const media::Item& it) {
    media::Repository* r = repo();
    if (r && it.backdrop.valid()) backdrop_->show(r->image(it.backdrop, 1920));
    bool hasLogo = it.logo.valid();
    logo_->setVisible(hasLogo);
    if (hasLogo && r) logo_->setRequest(r->image(it.logo, 800));
    title_->setVisible(!hasLogo);
    bool episode = it.kind == ItemKind::Episode;
    // Episode pages sit a little higher, so the season row shows whole.
    float headerH = episode ? 740.f : 820.f;
    if (header_->height != headerH) {
      header_->height = headerH;
      header_->invalidateLayout();
    }
    title_->setText(episode && !it.seriesName.empty() ? it.seriesName : it.name);
    // The title in its own language (Japanese, Korean, ...) under the
    // English one, when they differ.
    std::string orig = episode ? std::string() : it.originalTitle;
    bool showOrig = !orig.empty() && orig != it.name;
    original_->setText(showOrig ? orig : "");
    original_->setVisible(showOrig);
    tech_info_ = media::techInfo(it);
    updateMeta();
    std::string tag = episode ? media::episodeCode(it) + "  \xC2\xB7  " + it.name : it.tagline;
    tagline_->setText(tag);
    tagline_->setVisible(!tag.empty());
    overview_->setText(it.overview);
    overview_->setVisible(!it.overview.empty());
    bool played = it.user.played;
    watched_->setSelected(played);
    watched_->setLabel(played ? "Watched" : "");
    watched_->setVisible(!external_);
    show_->setVisible(episode && !it.seriesId.empty() && !external_);
    if (!isShow()) {
      bool resume = it.user.inProgress() && it.runtime > 0;
      play_->setLabel(resume ? "Resume" : "Play");
      play_->setProgress(resume ? float(it.user.position / it.runtime) : -1.f);
      restart_->setVisible(resume);
      playInfo_->setText(resume ? clock(it.runtime - it.user.position) + " left" : "");
    } else {
      restart_->setVisible(false);
    }
    fillPeople(it);
    // Chapters as a row only when the server made pictures of them, and
    // not offline (the pictures are not kept with downloads).
    bool pictures = false;
    for (auto& c : it.details.chapters) pictures |= c.image.valid();
    bool chapters = pictures && r && !r->offline() && !external_;
    chapters_.box->setVisible(chapters);
    chapters_.list->setCount(chapters ? int(it.details.chapters.size()) : 0);
    chapters_.list->rebindAll();
    fillInfo();
    if (isShow()) updateShowPlay();
    dlVersion_ = 0;  // download state and what it allows, again
    updateRequest();
  }

  // Seerr's facts: the title itself, or Seerr's view of a library title.
  const media::Details& seerrDetails() const { return external_ ? item_.details : seerrFacts_.details; }

  // The line of facts and the line of ratings and badges under the title.
  void updateMeta() {
    using K = MetaRow::Kind;
    const media::Item& it = item_;
    std::vector<MetaRow::Part> parts;
    auto text = [&](const std::string& s) {
      if (!s.empty()) parts.push_back({K::Text, s});
    };
    if (isShow()) {
      text(yearsOf(it));
      if (!it.officialRating.empty()) parts.push_back({K::Box, it.officialRating});
      const auto& studios = !it.details.studios.empty() ? it.details.studios : seerrDetails().studios;
      if (!studios.empty()) text(studios[0]);
      if (it.status == "Continuing" || it.status == "Ended") text(it.status);
      int seasons = it.childCount;
      int episodes = it.details.episodeCount > 0 ? it.details.episodeCount : seerrDetails().episodeCount;
      std::string count = seasons > 0 ? plural(seasons, "season", "seasons") : "";
      if (episodes > 0) count += (count.empty() ? "" : ", ") + plural(episodes, "episode", "episodes");
      text(count);
    } else {
      if (it.kind == ItemKind::Episode)
        text(media::dateText(it.premiereDate));
      else if (it.year)
        text(std::to_string(it.year));
      if (!it.officialRating.empty()) parts.push_back({K::Box, it.officialRating});
      text(media::runtimeText(it.runtime));
      if (!external_) {
        double left = it.runtime - (it.user.inProgress() ? it.user.position : 0);
        std::string ends = media::endsAtText(left);
        if (!ends.empty()) parts.push_back({K::Dim, ends});
      }
    }
    if (it.kind != ItemKind::Episode) {
      std::vector<std::string> g(it.genres.begin(), it.genres.begin() + std::min<size_t>(3, it.genres.size()));
      text(joined(g, 3));
    }
    meta_->setParts(std::move(parts));
    meta_->setVisible(!meta_->empty());

    std::vector<MetaRow::Part> rp;
    char buf[16];
    if (it.communityRating > 0) {
      std::snprintf(buf, sizeof buf, "%.1f", it.communityRating);
      rp.push_back({K::Star, buf});
    }
    if (ratings_v_.critics >= 0)
      rp.push_back({K::Tomato, std::to_string(ratings_v_.critics) + "%", ratings_v_.criticsFresh});
    else if (it.criticRating > 0)
      rp.push_back({K::Tomato, std::to_string(int(it.criticRating + 0.5)) + "%", it.criticRating >= 60});
    if (ratings_v_.audience >= 0)
      rp.push_back({K::Popcorn, std::to_string(ratings_v_.audience) + "%", ratings_v_.audienceUpright});
    if (ratings_v_.imdb > 0) {
      std::snprintf(buf, sizeof buf, "%.1f", ratings_v_.imdb);
      rp.push_back({K::Imdb, buf});
    }
    for (auto& b : media::techBadges(tech_info_)) rp.push_back({K::Badge, b});
    ratings_->setParts(std::move(rp));
    ratings_->setVisible(!ratings_->empty());
  }

  // Cast first, then guest stars and the crew; beside the synopsis, who
  // stars in it and who directed or created it.
  void fillPeople(const media::Item& it) {
    cast_items_.clear();
    for (const char* type : {"Actor", "GuestStar"})
      for (auto& p : it.people)
        if (p.type == type && cast_items_.size() < 30) cast_items_.push_back(p);
    std::vector<media::Person> crew = media::peopleOfType(it, {"Director", "Writer", "Producer"});
    for (auto& p : crew) {
      media::Person c = p;
      if (c.role.empty()) c.role = c.type;
      if (cast_items_.size() < 42) cast_items_.push_back(c);
    }
    castBox_->setVisible(!cast_items_.empty());
    cast_->setCount(int(cast_items_.size()));
    cast_->rebindAll();

    std::vector<media::Person> stars = media::peopleOfType(it, {"Actor"});
    if (stars.empty()) stars = media::peopleOfType(it, {"GuestStar"});
    std::vector<media::Person> directors = media::peopleOfType(it, {"Director"});
    std::vector<media::Person> creators;
    for (auto& p : it.people)
      if (p.role == "Creator") creators.push_back(p);
    std::vector<media::Person> writers = media::peopleOfType(it, {"Writer"});
    std::pair<std::string, std::string> lines[2];
    int n = 0;
    if (!stars.empty()) lines[n++] = {"Starring", media::joinNames(stars, 3)};
    if (!creators.empty())
      lines[n++] = {"Created by", media::joinNames(creators, 2)};
    else if (!directors.empty())
      lines[n++] = {directors.size() > 1 ? "Directors" : "Director", media::joinNames(directors, 2)};
    else if (!writers.empty())
      lines[n++] = {writers.size() > 1 ? "Writers" : "Writer", media::joinNames(writers, 2)};
    for (int i = 0; i < 2; ++i) {
      sideHead_[i]->setText(i < n ? lines[i].first : "");
      sideText_[i]->setText(i < n ? lines[i].second : "");
      sideHead_[i]->setVisible(i < n);
      sideText_[i]->setVisible(i < n);
    }
    side_->setVisible(n > 0);
  }

  // The columns at the bottom: dates, studio, money; languages; picture
  // and sound; links; tags.
  void fillInfo() {
    const media::Item& it = item_;
    const media::Details& sd = seerrDetails();
    facts_->clear();
    release_->clear();
    money_->clear();
    langs_->clear();
    tech_->clear();
    bool show = isShow(), episode = isEpisode();
    const auto& studios = !it.details.studios.empty() ? it.details.studios : sd.studios;
    facts_->add(show ? (studios.size() > 1 ? "Networks" : "Network") : (studios.size() > 1 ? "Studios" : "Studio"),
                joined(studios, 3));
    std::string released = media::dateText(it.premiereDate, true);
    std::string theatrical;
    for (auto& rd : sd.releases)
      if (rd.kind == "Theatrical") theatrical = media::dateText(rd.date, true);
    facts_->add(show ? "First aired" : episode ? "Aired" : "Released", released.empty() ? theatrical : released);
    if (show && it.status == "Ended") facts_->add("Last aired", media::dateText(it.endDate, true));
    if (show && !sd.nextAirDate.empty()) {
      std::string code;
      if (sd.nextSeason >= 0) code = "S" + std::to_string(sd.nextSeason);
      if (sd.nextEpisode >= 0) code += (code.empty() ? "E" : " E") + std::to_string(sd.nextEpisode);
      std::string date = media::dateText(sd.nextAirDate, true);
      facts_->add("Next episode", code.empty() ? date : code + ", " + date);
    }
    if (!show) facts_->add("Run time", media::runtimeText(it.runtime));
    facts_->add("Rated", it.officialRating);
    if (!sd.originalLanguage.empty()) facts_->add("Original language", media::langName(sd.originalLanguage));
    // The theatrical date once: under Released when that is the same day.
    std::string shownRelease = released.empty() ? theatrical : released;
    for (auto& rd : sd.releases) {
      std::string date = media::dateText(rd.date, true);
      if (rd.kind != "Theatrical" || date != shownRelease) release_->add(rd.kind, date);
    }
    money_->add("Budget", media::moneyText(sd.budget));
    money_->add("Worldwide", media::moneyText(sd.revenue));

    langs_->add("Audio", joined(tech_info_.audioLanguages, 6));
    langs_->add("Subtitles", joined(tech_info_.subtitleLanguages, 6));

    const media::TechInfo& t = tech_info_;
    std::string video = t.resolution;
    if (!t.videoCodec.empty()) video += (video.empty() ? "" : " ") + t.videoCodec;
    if (!t.hdr.empty()) video += (video.empty() ? "" : ", ") + t.hdr;
    tech_->add("Video", video);
    std::string audio = t.audio;
    if (!t.channels.empty()) audio += (audio.empty() ? "" : " ") + t.channels;
    tech_->add("Audio", audio);
    if (!it.sources.empty() && it.sources[0].size > 0) {
      char buf[48];
      double gb = double(it.sources[0].size) / double(1 << 30);
      std::snprintf(buf, sizeof buf, gb >= 1 ? "%.1f GB" : "%.0f MB", gb >= 1 ? gb : gb * 1024);
      std::string container = it.sources[0].container.substr(0, it.sources[0].container.find(','));
      for (char& c : container) c = char(std::toupper(static_cast<unsigned char>(c)));
      tech_->add("File", container.empty() ? std::string(buf) : container + ", " + buf);
    }

    // Links for a phone, not offline (there is no phone to hand them to
    // without a network either, but the codes need nothing).
    std::string imdb = !it.details.imdbId.empty() ? it.details.imdbId : sd.imdbId;
    std::vector<std::pair<std::string, std::string>> links;
    if (!imdb.empty() && !episode) links.push_back({"IMDb", imdbUrl(imdb)});
    if (std::string tmdb = tmdbUrl(it); !tmdb.empty()) links.push_back({"TMDB", tmdb});
    if (links != shownLinks_) {
      shownLinks_ = links;
      b_.focus().forgetWithin(linkRow_);
      linkRow_->clearChildren();
      for (auto& [name, url] : links) {
        auto* tile = linkRow_->add<LinkTile>(name, url);
        tile->onActivate = [this, tile] { openLink(tile); };
      }
      links_->setVisible(!links.empty());
    }
    tags_->setText(joined(it.details.tags, 12, "  \xC2\xB7  "));
    tags_->setVisible(!it.details.tags.empty());
    second_->setVisible(!release_->empty() || !money_->empty());
    third_->setVisible(!langs_->empty() || !tech_->empty());
    infoBox_->setVisible(!facts_->empty() || !release_->empty() || !money_->empty() || !langs_->empty() ||
                         !tech_->empty() || !links.empty());
  }

  // The rows that come from separate requests, each asked for once, when
  // what it needs is known. None of them holds up the page.
  void loadMore() {
    media::Repository* r = repo();
    if (!r) return;
    std::weak_ptr<bool> alive = alive_;
    bool film = item_.kind == ItemKind::Movie, show = isShow();
    if (!external_ && (film || show) && !askedSimilar_) {
      askedSimilar_ = true;
      r->similar(item_, [this, alive](const media::Result<std::vector<media::Item>>& res) {
        if (alive.expired() || !res.ok) return;
        similarRaw_ = res.value;
        updateSimilar();
      });
    }
    bool extras = item_.details.trailerCount != 0 || item_.details.extraCount != 0;
    if (!external_ && (film || show || (isEpisode() && item_.details.extraCount > 0)) && extras && !askedExtras_) {
      askedExtras_ = true;
      r->extras(item_, [this, alive](const media::Result<std::vector<media::Item>>& res) {
        if (alive.expired() || !res.ok) return;
        extras_.set(res.value);
      });
    }
    if (!external_ && film && !item_.details.collectionTmdbId.empty() && !askedCollection_) {
      askedCollection_ = true;
      r->collection(item_, [this, alive](const media::Result<media::Row>& res) {
        if (alive.expired() || !res.ok) return;
        // A box set of one says nothing.
        bool some = res.value.items.size() > 1;
        if (some) collection_.title->setText(res.value.title);
        collection_.set(some ? res.value.items : std::vector<media::Item>{});
        updateSimilar();
      });
    }
    if (!r->canRequest() || item_.tmdbId.empty() || !(film || show)) return;
    if (!askedRatings_) {
      askedRatings_ = true;
      r->ratings(item_, [this, alive](const media::Result<media::Ratings>& res) {
        if (alive.expired() || !res.ok) return;
        ratings_v_ = res.value;
        updateMeta();
      });
    }
    if (!askedRecommended_) {
      askedRecommended_ = true;
      r->recommended(item_, [this, alive](const media::Result<std::vector<media::Item>>& res) {
        if (alive.expired() || !res.ok) return;
        recommended_.set(res.value);
      });
    }
    // A library film: Seerr's facts (budget, release dates). Shows get
    // them with Seerr's view of their seasons (loadView).
    if (!external_ && film && !askedFacts_) {
      askedFacts_ = true;
      r->requestView(item_, [this, alive](const media::Result<media::Item>& res) {
        if (alive.expired() || !res.ok) return;
        seerrFacts_ = res.value;
        updateMeta();
        fillInfo();
      });
    }
  }

  // Similar titles without this one and the box set's films.
  void updateSimilar() {
    std::vector<media::Item> out;
    for (auto& it : similarRaw_) {
      bool dup = it.id == item_.id;
      for (auto& c : collection_.items) dup |= c.id == it.id;
      if (!dup) out.push_back(it);
    }
    similar_.set(std::move(out));
  }

  void openLink(LinkTile* tile) {
    closePopup();
    auto* scrim = root_->add<PageScrim>();
    scrim->width = 1920;
    scrim->height = 1080;
    scrim->axis = Axis::Stack;
    scrim->align = Align::Center;
    scrim->justify = Align::Center;
    auto* pop = scrim->add<LinkPopup>(tile->name(), tile->url());
    returnTo_ = tile;
    pop->onClose = [this] {
      // Closing destroys the popup that runs this: finish next frame.
      std::weak_ptr<bool> alive = alive_;
      b_.host().mainQueue().post([this, alive] {
        if (!alive.expired()) closePopup();
      });
    };
    scrim_ = scrim;
    linkPopup_ = pop;
    root_->invalidateLayout();
    b_.focus().setFocus(pop->closeButton());
  }

  void load() {
    media::Repository* r = repo();
    if (!r) return;
    std::weak_ptr<bool> alive = alive_;
    r->item(item_.id, [this, alive](const media::Result<media::Item>& res) {
      if (alive.expired() || !res.ok) return;
      item_ = res.value;
      show(item_);
      if (isEpisode() && item_.seasonId != rowSeason_) loadSeasonRow();
      // A library show: what Seerr has that the library lacks.
      if (!external_ && isShow() && res.final && !item_.tmdbId.empty()) loadView();
      loadMore();
    });
    loadAccess();
    if (isEpisode()) loadSeasonRow();
    if (!isShow()) return;
    r->seasons(item_.id, [this, alive](const media::Result<std::vector<media::Item>>& res) {
      if (alive.expired() || !res.ok) return;
      setSeasons(res.value);
    });
    if (external_) return;  // nothing to play until it is in the library
    r->nextUp(item_.id, [this, alive](const media::Result<media::Item>& res) {
      if (alive.expired()) return;
      if (res.ok) {
        nextUp_ = res.value;
        hasNextUp_ = true;
      } else if (res.final && !res.cached) {
        hasNextUp_ = false;
      }
      updateShowPlay();
      if (res.ok && !seasonChosen_ && focusSeason_.empty()) pickSeasonFor(nextUp_.seasonId);
    });
  }

  void setSeasons(const std::vector<media::Item>& seasons) {
    std::string current = seasonIndex_ >= 0 && seasonIndex_ < int(seasons_.size()) ? seasons_[seasonIndex_].id : "";
    bool same = seasons.size() == seasons_.size();
    for (size_t i = 0; same && i < seasons.size(); ++i)
      same = seasons[i].id == seasons_[i].id && seasons[i].name == seasons_[i].name &&
             seasons[i].request.status == seasons_[i].request.status;
    seasons_ = seasons;
    if (same && !seasonButtons_.empty()) {
      // Same seasons: progress or downloads may have changed.
      refreshEpisodes();
      return;
    }
    seasonTabs_->clearChildren();
    seasonButtons_.clear();
    for (size_t i = 0; i < seasons_.size(); ++i) {
      std::string name = seasons_[i].name.empty() ? "Season " + std::to_string(i + 1) : seasons_[i].name;
      auto* t = seasonTabs_->add<ActionButton>(seasonIcon(seasons_[i].request.status), name, ActionButton::Kind::Tab);
      int idx = int(i);
      t->onActivate = [this, idx] { selectSeason(idx); };
      seasonButtons_.push_back(t);
    }
    seasonsBox_->setVisible(!seasons_.empty());
    int keep = -1;
    for (size_t i = 0; i < seasons_.size(); ++i)
      if (seasons_[i].id == current) keep = int(i);
    seasonIndex_ = -1;
    int wanted = -1;
    for (size_t i = 0; i < seasons_.size(); ++i)
      if (seasons_[i].id == focusSeason_) wanted = int(i);
    if (keep >= 0)
      selectSeason(keep);
    else if (wanted >= 0)
      selectSeason(wanted);
    else if (hasNextUp_)
      pickSeasonFor(nextUp_.seasonId);
    else if (!seasons_.empty())
      selectSeason(firstUnwatchedSeason());
  }

  int firstUnwatchedSeason() const {
    for (size_t i = 0; i < seasons_.size(); ++i)
      if (!seasons_[i].user.played && seasons_[i].index != 0) return int(i);
    return 0;
  }

  void pickSeasonFor(const std::string& seasonId) {
    for (size_t i = 0; i < seasons_.size(); ++i)
      if (seasons_[i].id == seasonId) {
        selectSeason(int(i));
        return;
      }
  }

  void selectSeason(int idx) {
    if (idx < 0 || idx >= int(seasons_.size())) return;
    for (size_t i = 0; i < seasonButtons_.size(); ++i) seasonButtons_[i]->setSelected(int(i) == idx);
    if (idx == seasonIndex_) return;
    seasonChosen_ = seasonIndex_ >= 0;
    seasonIndex_ = idx;
    std::string seasonId = seasons_[idx].id;
    episodeItems_.clear();
    episodes_->setCount(0);
    shownEpisode_ = -1;
    episodeInfo_->setText("");
    std::weak_ptr<bool> alive = alive_;
    repo()->episodes(item_.id, seasonId, [this, alive, seasonId](const media::Result<std::vector<media::Item>>& res) {
      if (alive.expired() || !res.ok) return;
      if (seasonIndex_ < 0 || seasons_[seasonIndex_].id != seasonId) return;
      bool first = episodeItems_.empty();
      episodeItems_ = res.value;
      shownEpisode_ = -1;
      episodes_->setCount(int(episodeItems_.size()));
      if (first) {
        // Start the row at the episode asked for, else the next to watch.
        int at = 0;
        for (size_t i = 0; i < episodeItems_.size(); ++i)
          if (hasNextUp_ && episodeItems_[i].id == nextUp_.id) at = int(i);
        if (int want = episodeIndex(focusEpisode_); want >= 0) at = want;
        episodes_->scrollToIndex(at, true);
      }
      if (!hasNextUp_) updateShowPlay();
    });
  }

  void refreshEpisodes() {
    if (seasonIndex_ < 0 || seasonIndex_ >= int(seasons_.size()) || !repo()) return;
    std::string seasonId = seasons_[seasonIndex_].id;
    std::weak_ptr<bool> alive = alive_;
    repo()->episodes(item_.id, seasonId, [this, alive, seasonId](const media::Result<std::vector<media::Item>>& res) {
      if (alive.expired() || !res.ok) return;
      if (seasonIndex_ < 0 || seasons_[seasonIndex_].id != seasonId) return;
      episodeItems_ = res.value;
      shownEpisode_ = -1;
      episodes_->setCount(int(episodeItems_.size()));
      episodes_->rebindAll();
      if (!hasNextUp_) updateShowPlay();
    });
  }

  // Episode pages: the other episodes of the season, this one marked.
  void loadSeasonRow() {
    media::Repository* r = repo();
    if (!r || external_ || item_.seriesId.empty() || item_.seasonId.empty()) return;
    seasonTabs_->setVisible(false);
    seasonTitle_->setVisible(true);
    seasonTitle_->setText(!item_.seasonName.empty() ? item_.seasonName
                          : item_.parentIndex >= 0  ? "Season " + std::to_string(item_.parentIndex)
                                                    : "Episodes");
    bool newSeason = item_.seasonId != rowSeason_;
    rowSeason_ = item_.seasonId;
    if (newSeason) {
      episodeItems_.clear();
      episodes_->setCount(0);
    }
    std::string seasonId = item_.seasonId;
    std::weak_ptr<bool> alive = alive_;
    r->episodes(item_.seriesId, seasonId, [this, alive, seasonId](const media::Result<std::vector<media::Item>>& res) {
      if (alive.expired() || !res.ok || seasonId != rowSeason_) return;
      bool first = episodeItems_.empty();
      episodeItems_ = res.value;
      shownEpisode_ = -1;
      seasonsBox_->setVisible(!episodeItems_.empty());
      episodes_->setCount(int(episodeItems_.size()));
      episodes_->rebindAll();
      if (first)
        if (int at = episodeIndex(item_.id); at >= 0) episodes_->scrollToIndex(at, true);
    });
  }

  void updateShowPlay() {
    if (!isShow() || external_) return;
    const media::Item* target = hasNextUp_ ? &nextUp_ : nullptr;
    if (!target && !episodeItems_.empty()) target = &episodeItems_[0];
    play_->setVisible(target != nullptr);
    if (!target) return;
    bool resume = target->user.inProgress() && target->runtime > 0;
    std::string code = media::episodeCode(*target);
    play_->setLabel((resume ? "Resume " : "Play ") + code);
    play_->setProgress(resume ? float(target->user.position / target->runtime) : -1.f);
    playInfo_->setText(target->name);
  }

  void playMain(bool fromStart) {
    if (external_) {
      // In the library now: the library item plays (a show opens its page).
      if (item_.request.libraryId.empty()) return;
      media::Item lib;
      lib.id = item_.request.libraryId;
      lib.kind = item_.kind;
      lib.name = item_.name;
      lib.backdrop = item_.backdrop;
      lib.primary = item_.primary;
      if (isShow())
        b_.openItem(lib);
      else
        b_.host().play(lib, fromStart);
      return;
    }
    if (!isShow()) {
      b_.host().play(item_, fromStart);
      return;
    }
    if (hasNextUp_)
      b_.host().play(nextUp_, fromStart);
    else if (!episodeItems_.empty())
      b_.host().play(episodeItems_[0], fromStart);
  }

  // ---- downloads

  void syncDownload(float dt) {
    media::Repository* r = repo();
    if (!r) return;
    if (external_) {
      download_->setVisible(false);
      return;
    }
    if (confirm_ > 0) {
      confirm_ -= dt;
      if (confirm_ <= 0 || !download_->focused) {
        confirm_ = 0;
        dlVersion_ = 0;  // put the label back
      }
    }
    uint64_t v = r->downloadsVersion() + (r->canDownload() ? 1 : 0) * 1000003 + (r->offline() ? 7 : 0);
    if (v == dlVersion_) return;
    dlVersion_ = v;
    using media::DownloadState;
    media::DownloadInfo d = r->downloadInfo(item_);
    dl_ = d;
    bool can = r->canDownload();
    // Offline pages only show what can be done there.
    download_->setVisible(d.state != DownloadState::None || can);
    download_->setSelected(d.state == DownloadState::Done);
    download_->setRing(-1);
    Icon icon = Icon::Download;
    std::string label;
    switch (d.state) {
      case DownloadState::None: label = isShow() ? "Download" : ""; break;
      case DownloadState::Queued:
        label = "Queued";
        download_->setRing(d.progress);
        break;
      case DownloadState::Downloading:
        label = percent(d.progress);
        download_->setRing(d.progress);
        break;
      case DownloadState::Paused:
        icon = Icon::Pause;
        label = "Paused";
        download_->setRing(d.progress);
        break;
      case DownloadState::Done:
        label = isShow() ? std::to_string(d.done) + (d.done == 1 ? " episode" : " episodes") : "Downloaded";
        break;
      case DownloadState::Failed:
        icon = Icon::Warning;
        label = d.error.empty() ? "Retry" : d.error;
        break;
      case DownloadState::Unavailable:
        icon = Icon::Card;
        label = "Card not found";
        break;
    }
    if (confirm_ > 0) {
      icon = Icon::Trash;
      label = "Remove?";
    }
    download_->setIcon(icon);
    download_->setLabel(label);
    // A movie or episode on a card that is out cannot play.
    bool out = !isShow() && d.state == DownloadState::Unavailable && r->offline();
    if (play_->enabled == out) {
      play_->enabled = !out;
      restart_->enabled = !out;
      play_->invalidate();
      restart_->invalidate();
    }
    if (out) playInfo_->setText("Insert the card to play");
  }

  void downloadPressed() {
    media::Repository* r = repo();
    if (!r) return;
    if (isShow()) return openDownloadMenu();
    using media::DownloadState;
    switch (dl_.state) {
      case DownloadState::None:
      case DownloadState::Failed:
        if (r->canDownload()) r->download(item_);
        if (dl_.state == DownloadState::Failed) r->pauseDownload(item_, false);
        break;
      case DownloadState::Queued:
      case DownloadState::Downloading: r->pauseDownload(item_, true); break;
      case DownloadState::Paused: r->pauseDownload(item_, false); break;
      case DownloadState::Done:
      case DownloadState::Unavailable:
        // Removing takes a second press on the same button.
        if (confirm_ > 0) {
          confirm_ = 0;
          r->removeDownload(item_);
        } else {
          confirm_ = 4;
        }
        break;
    }
    dlVersion_ = 0;
  }

  void openDownloadMenu() {
    media::Repository* r = repo();
    std::vector<std::string> opts, details;
    std::vector<std::function<void()>> acts;
    // `count`: episodes in a season or show, to tell "all" from "some".
    auto state = [&](const media::Item& it, int count = 0) -> std::string {
      media::DownloadInfo d = r->downloadInfo(it);
      switch (d.state) {
        case media::DownloadState::None: return "";
        case media::DownloadState::Done:
          if (count > d.done) return std::to_string(d.done) + " of " + std::to_string(count) + " downloaded";
          return "Downloaded";
        case media::DownloadState::Downloading: return percent(d.progress);
        case media::DownloadState::Queued: return "Queued";
        case media::DownloadState::Paused: return "Paused";
        case media::DownloadState::Failed: return "Failed";
        case media::DownloadState::Unavailable: return "Card not found";
      }
      return "";
    };
    std::vector<SizeRow> sizeRows;
    // With nothing downloaded yet, the size goes after `base`, now if known
    // and else when it arrives.
    auto detail = [&](const media::Item& it, const std::string& st, const std::string& base) -> std::string {
      if (!st.empty()) return st;
      sizeRows.push_back({it.id, int(opts.size()) - 1, base});
      wantSize(it);
      auto found = sizes_.find(it.id);
      return found != sizes_.end() && found->second > 0 ? withSize(base, found->second) : base;
    };
    if (r->canDownload()) {
      if (seasonIndex_ >= 0 && seasonIndex_ < int(seasons_.size())) {
        const media::Item& season = seasons_[seasonIndex_];
        std::string n = season.childCount > 0 ? std::to_string(season.childCount) + " episodes" : "";
        opts.push_back(season.name.empty() ? "This season" : season.name);
        details.push_back(detail(season, state(season, season.childCount), n));
        acts.push_back([r, season] { r->download(season); });
      }
      opts.push_back("Whole show");
      int episodes = 0;
      for (auto& season : seasons_) episodes += std::max(0, season.childCount);
      std::string n = item_.childCount > 0
                          ? std::to_string(item_.childCount) + (item_.childCount == 1 ? " season" : " seasons")
                          : "";
      details.push_back(detail(item_, state(item_, episodes), n));
      media::Item show = item_;
      acts.push_back([r, show] { r->download(show); });
      if (shownEpisode_ >= 0 && shownEpisode_ < int(episodeItems_.size())) {
        const media::Item& ep = episodeItems_[shownEpisode_];
        opts.push_back(media::episodeCode(ep) + "  \xC2\xB7  " + ep.name);
        details.push_back(detail(ep, state(ep), media::runtimeText(ep.runtime)));
        acts.push_back([r, ep] { r->download(ep); });
      }
    }
    if (dl_.state != media::DownloadState::None) {
      opts.push_back("Manage downloads");
      details.push_back(std::to_string(dl_.items) + (dl_.items == 1 ? " episode" : " episodes"));
      media::Item show = item_;
      acts.push_back([this, show] { b_.openDownloads(&show); });
    }
    if (opts.empty()) return;
    closePopup();
    sizeRows_ = std::move(sizeRows);
    auto* scrim = root_->add<Scrim>();
    scrim->width = 1920;
    scrim->height = 1080;
    scrim->axis = Axis::Stack;
    float x = download_->frame.x, y = download_->frame.bottom() + 14;
    if (y > 1080 - 420) y = std::max(80.f, download_->frame.y - 420);
    scrim->padding = Insets{std::min(x, 1920.f - 580), y, 0, 0};
    // Picking destroys the popup that runs the callback: finish next frame.
    popup_ = scrim->add<Popup>("Download", opts, -1, [this, acts](int i) {
      std::weak_ptr<bool> alive = alive_;
      b_.host().mainQueue().post([this, alive, acts, i] {
        if (alive.expired()) return;
        closePopup();
        if (i >= 0 && i < int(acts.size())) acts[i]();
        dlVersion_ = 0;
      });
    }, details);
    scrim_ = scrim;
    root_->invalidateLayout();
    b_.focus().setFocus(popup_->selectedNode());
  }

  static std::string withSize(const std::string& base, int64_t bytes) {
    std::string size = media::bytesText(bytes);
    return base.empty() ? size : base + "  \xC2\xB7  " + size;
  }

  // Asks once per item for the bytes a download of it takes; the answer
  // fills in the open download menu.
  void wantSize(const media::Item& it) {
    media::Repository* r = repo();
    if (!r || it.id.empty() || sizes_.count(it.id)) return;
    sizes_[it.id] = -1;  // asked
    std::weak_ptr<bool> alive = alive_;
    std::string id = it.id;
    r->downloadSize(it, [this, alive, id](const media::Result<int64_t>& res) {
      if (alive.expired() || !res.final) return;
      sizes_[id] = res.ok ? res.value : 0;
      if (!res.ok || !popup_) return;
      for (auto& row : sizeRows_)
        if (row.id == id) popup_->setDetail(row.option, withSize(row.base, res.value));
    });
  }

  void closePopup() {
    if (!scrim_) return;
    bool picking = picker_ != nullptr;
    Node* back = linkPopup_ ? returnTo_ : picking ? static_cast<Node*>(request_) : download_;
    b_.focus().forgetWithin(scrim_);
    root_->removeChild(scrim_);
    scrim_ = nullptr;
    popup_ = nullptr;
    sizeRows_.clear();
    picker_ = nullptr;
    linkPopup_ = nullptr;
    returnTo_ = nullptr;
    b_.focus().setFocus(back);
  }

  // ---- requests (Seerr)

  // The request state this page acts on: the title itself, or Seerr's view
  // of a library show.
  const media::RequestInfo& reqState() const { return external_ ? item_.request : view_.request; }

  void loadAccess() {
    media::Repository* r = repo();
    if (!r || !r->canRequest()) return;
    std::weak_ptr<bool> alive = alive_;
    r->requestAccess([this, alive](const media::Result<media::RequestAccess>& res) {
      if (alive.expired() || !res.ok) return;
      access_ = res.value;
      hasAccess_ = true;
      updateRequest();
    });
  }

  void loadView() {
    media::Repository* r = repo();
    if (!r || !r->canRequest()) return;
    std::weak_ptr<bool> alive = alive_;
    r->requestView(item_, [this, alive](const media::Result<media::Item>& res) {
      if (alive.expired() || !res.ok) return;
      view_ = res.value;
      hasView_ = true;
      bool first = seerrFacts_.id.empty();
      seerrFacts_ = res.value;
      updateRequest();
      if (first) {
        updateMeta();
        fillInfo();
      }
    });
  }

  // Seasons that can be asked for (shows), or whether the movie can.
  std::vector<media::SeasonState> askable() const {
    std::vector<media::SeasonState> out;
    for (auto& st : reqState().seasons)
      if (canAsk(st.status)) out.push_back(st);
    return out;
  }

  bool requestable() const {
    if (!external_ && !hasView_) return false;
    if (isShow()) {
      const media::RequestInfo& st = reqState();
      if (st.seasons.empty()) return canAsk(st.status);
      return !askable().empty();
    }
    return canAsk(reqState().status);
  }

  void updateRequest() {
    media::Repository* r = repo();
    bool can = r && r->canRequest();
    using media::RequestStatus;
    const media::RequestInfo& st = reqState();
    if (external_) {
      bool inLib = !st.libraryId.empty() && (st.status == RequestStatus::Available || st.status == RequestStatus::Partial);
      play_->setVisible(inLib);
      play_->setLabel(isShow() ? "Watch" : "Play");
      play_->setProgress(-1);
      playInfo_->setText("");
    }
    // The request button.
    bool allowed = !hasAccess_ || (isShow() ? access_.shows : access_.movies);
    int left = !hasAccess_ ? -1 : isShow() ? access_.showsLeft : access_.moviesLeft;
    bool showReq = can && requestable() && allowed && !signedOut_;
    request_->setVisible(showReq);
    bool quota = left == 0 || quotaHit_;
    request_->enabled = !requesting_ && !quota;
    request_->setIcon(requesting_ ? Icon::Clock : quota ? Icon::Warning : Icon::Plus);
    request_->setLabel(requesting_ ? "Requesting" : quota ? "Quota reached" : failed_ ? "Retry" : "Request");
    request_->invalidate();
    // Words beside the buttons: why not, or how much is left.
    std::string info = message_;
    if (info.empty() && can && requestable() && hasAccess_ && !allowed) info = "No request permission";
    if (info.empty() && showReq && hasAccess_) {
      int limit = isShow() ? access_.showLimit : access_.movieLimit;
      int days = isShow() ? access_.showDays : access_.movieDays;
      if (limit > 0)
        info = quota ? std::to_string(limit) + " per " + std::to_string(days) + " days"
                     : std::to_string(left) + " of " + std::to_string(limit) + " left";
    }
    if (external_ || !info.empty() || showReq) playInfo_->setText(info);
    // Alone in the row (no permission), the words line up with the text above.
    bool alone = external_ && !showReq && !play_->visible && !state_->visible;
    float pad = alone ? 0.f : 10.f;
    if (playInfo_->padding.l != pad) {
      playInfo_->padding.l = pad;
      playInfo_->invalidateLayout();
    }
    // The state button.
    Icon icon = Icon::Clock;
    std::string label;
    float ring = -1;
    switch (signedOut_ ? RequestStatus::None : st.status) {
      case RequestStatus::Pending: label = "Requested"; break;
      case RequestStatus::Approved: label = "Approved"; break;
      case RequestStatus::Downloading:
        icon = Icon::Download;
        label = st.progress >= 0 ? percent(st.progress) : "Downloading";
        ring = std::max(0.f, st.progress);
        break;
      case RequestStatus::Partial:
        if (external_ || hasView_) {
          icon = Icon::Check;
          label = "Partly available";
        }
        break;
      case RequestStatus::Declined:
        icon = Icon::Close;
        label = "Declined";
        break;
      case RequestStatus::Failed:
        icon = Icon::Warning;
        label = "Failed";
        break;
      default: break;
    }
    if (!external_ && st.status == RequestStatus::Partial) label.clear();  // the library page says enough
    if (signedOut_) {
      icon = Icon::None;
      label = "Link Seerr";
    }
    state_->setVisible(!label.empty());
    state_->setIcon(icon);
    state_->setLabel(label);
    state_->setRing(ring);
    // Stale (Seerr did not answer): the state button fades.
    bool stale = st.stale && !signedOut_;
    if (state_->enabled == stale) {
      state_->enabled = !stale;
      state_->invalidate();
    }
    if (st.stale) request_->setVisible(false);
  }

  void syncRequest(float dt) {
    media::Repository* r = repo();
    if (!r || !(external_ || hasView_)) return;
    using media::RequestStatus;
    RequestStatus s = reqState().status;
    bool moving = s == RequestStatus::Pending || s == RequestStatus::Approved || s == RequestStatus::Downloading;
    // Moving requests change by themselves: look again now and then.
    if (!moving || !r->canRequest() || requesting_) {
      pollT_ = 0;
      return;
    }
    pollT_ += dt;
    if (pollT_ < kRequestPoll) return;
    pollT_ = 0;
    std::weak_ptr<bool> alive = alive_;
    if (external_) {
      r->item(item_.id, [this, alive](const media::Result<media::Item>& res) {
        if (alive.expired() || !res.ok || !res.final) return;
        item_ = res.value;
        show(item_);
      });
      if (isShow())
        r->seasons(item_.id, [this, alive](const media::Result<std::vector<media::Item>>& res) {
          if (!alive.expired() && res.ok && res.final) setSeasons(res.value);
        });
    } else {
      loadView();
    }
  }

  void statePressed() {
    if (signedOut_) {
      b_.openLinkSeerr();
      return;
    }
    b_.openRequests();
  }

  void requestPressed() {
    media::Repository* r = repo();
    if (!r || requesting_ || !request_->enabled) return;
    if (!isShow()) return sendRequest({});
    std::vector<media::SeasonState> seasons = askable();
    bool partial = !hasAccess_ || access_.partialRequests;
    // Nothing to choose: ask for all of it.
    if (seasons.size() <= 1 || !partial) {
      std::vector<int> pick;
      if (!external_ || (partial && reqState().status != media::RequestStatus::None))
        for (auto& st : seasons) pick.push_back(st.number);
      return sendRequest(pick);
    }
    openPicker(seasons);
  }

  void openPicker(const std::vector<media::SeasonState>& seasons) {
    closePopup();
    std::vector<SeasonPicker::Entry> entries;
    for (auto& st : seasons) {
      std::string detail = st.episodes > 0 ? std::to_string(st.episodes) + (st.episodes == 1 ? " episode" : " episodes") : "";
      if (st.status == media::RequestStatus::Declined) detail += detail.empty() ? "Declined" : ", declined before";
      entries.push_back({st.number, st.name, detail});
    }
    auto* scrim = root_->add<Scrim>();
    scrim->width = 1920;
    scrim->height = 1080;
    scrim->axis = Axis::Stack;
    float x = request_->frame.x, y = request_->frame.bottom() + 14;
    float h = 200 + 76 * float(entries.size() + 1);
    if (y + h > 1060) y = std::max(60.f, request_->frame.y - h - 14);
    scrim->padding = Insets{std::min(x, 1920.f - 640), y, 0, 0};
    size_t total = entries.size();
    picker_ = scrim->add<SeasonPicker>(entries, [this, total](std::vector<int> picked) {
      // Picking destroys the picker that runs the callback: finish next frame.
      std::weak_ptr<bool> alive = alive_;
      b_.host().mainQueue().post([this, alive, picked, total] {
        if (alive.expired()) return;
        closePopup();
        // Every season of a show Seerr has nothing of yet: ask for "all".
        bool all = external_ && picked.size() == total && reqState().status == media::RequestStatus::None;
        sendRequest(all ? std::vector<int>{} : picked);
      });
    });
    scrim_ = scrim;
    root_->invalidateLayout();
    b_.focus().setFocus(picker_->firstNode());
  }

  void sendRequest(const std::vector<int>& seasons) {
    media::Repository* r = repo();
    if (!r) return;
    requesting_ = true;
    message_.clear();
    updateRequest();
    media::Item target = external_ ? item_ : view_;
    std::weak_ptr<bool> alive = alive_;
    r->request(target, seasons, [this, alive](const media::Result<media::RequestOutcome>& res) {
      if (alive.expired()) return;
      requesting_ = false;
      failed_ = false;
      using K = media::RequestOutcome::Kind;
      const media::RequestOutcome& o = res.value;
      switch (o.kind) {
        case K::Ok: {
          media::RequestInfo& st = external_ ? item_.request : view_.request;
          st = o.info;
          break;
        }
        case K::Exists: message_ = "Already requested"; break;
        case K::Quota: quotaHit_ = true; break;
        case K::NoPermission:
          hasAccess_ = true;
          (isShow() ? access_.shows : access_.movies) = false;
          break;
        case K::Nothing: message_ = "Nothing left to request"; break;
        case K::Blocked: message_ = "Blocked on Seerr"; break;
        case K::SignedOut: signedOut_ = true; break;
        case K::Failed:
          failed_ = true;
          message_ = o.message.empty() ? "Request failed" : o.message;
          break;
      }
      // Seasons and their marks, quota left.
      if (o.kind == K::Ok || o.kind == K::Exists) {
        if (external_ && isShow()) load();
        if (!external_) loadView();
        loadAccess();
      }
      updateRequest();
      if (request_->visible && request_->enabled)
        b_.focus().setFocus(request_);
      else if (state_->visible)
        b_.focus().setFocus(state_);
      else if (play_->visible)
        b_.focus().setFocus(play_);
    });
  }

  void toggleWatched() {
    media::Repository* r = repo();
    if (!r) return;
    bool target = !item_.user.played;
    item_.user.played = target;
    watched_->setSelected(target);
    watched_->setLabel(target ? "Watched" : "");
    std::weak_ptr<bool> alive = alive_;
    r->setPlayed(item_.id, target, [this, alive](const media::Result<media::UserState>& res) {
      if (alive.expired()) return;
      load();
    });
  }

  media::Item item_;
  bool external_ = false;  // from Seerr, not in the library
  Backdrop* backdrop_ = nullptr;
  ScrollList* page_ = nullptr;
  Node *header_ = nullptr, *seasonsBox_ = nullptr, *seasonTabs_ = nullptr, *castBox_ = nullptr;
  Image* logo_ = nullptr;
  Label* original_ = nullptr;
  Label *title_ = nullptr, *tagline_ = nullptr, *overview_ = nullptr, *playInfo_ = nullptr,
        *episodeInfo_ = nullptr;
  MetaRow *meta_ = nullptr, *ratings_ = nullptr;
  Node* side_ = nullptr;
  Label *sideHead_[2] = {}, *sideText_[2] = {};
  CardRow extras_, chapters_, collection_, similar_, recommended_;
  std::vector<media::Item> similarRaw_;
  Node *infoBox_ = nullptr, *links_ = nullptr, *linkRow_ = nullptr, *second_ = nullptr, *third_ = nullptr;
  FactColumn *facts_ = nullptr, *release_ = nullptr, *money_ = nullptr, *langs_ = nullptr, *tech_ = nullptr;
  Label* tags_ = nullptr;
  std::vector<std::pair<std::string, std::string>> shownLinks_;
  LinkPopup* linkPopup_ = nullptr;
  Node* returnTo_ = nullptr;  // focus after the link popup
  media::TechInfo tech_info_;
  media::Ratings ratings_v_;
  media::Item seerrFacts_;  // Seerr's view of a library title
  bool askedSimilar_ = false, askedExtras_ = false, askedCollection_ = false, askedRatings_ = false,
       askedRecommended_ = false, askedFacts_ = false;
  float clockT_ = 0;
  ActionButton *play_ = nullptr, *restart_ = nullptr, *watched_ = nullptr, *download_ = nullptr;
  ActionButton *request_ = nullptr, *state_ = nullptr, *show_ = nullptr;
  Label* seasonTitle_ = nullptr;
  std::string focusSeason_, focusEpisode_;  // show pages opened on an episode
  bool wantEpisode_ = false;                // focus that episode once built
  float wantT_ = 0;
  std::string rowSeason_;                   // episode pages: the season in the row
  Node* scrim_ = nullptr;
  Popup* popup_ = nullptr;
  // Download sizes by item id: -1 asked, 0 unknown. The rows of the open
  // download menu that wait for one.
  std::map<std::string, int64_t> sizes_;
  struct SizeRow {
    std::string id;
    int option;
    std::string base;
  };
  std::vector<SizeRow> sizeRows_;
  SeasonPicker* picker_ = nullptr;
  media::Item view_;  // Seerr's view of a library show
  bool hasView_ = false;
  media::RequestAccess access_;
  bool hasAccess_ = false;
  bool requesting_ = false, quotaHit_ = false, signedOut_ = false, failed_ = false;
  std::string message_;
  float pollT_ = 0;
  media::DownloadInfo dl_;
  uint64_t dlVersion_ = 0;
  float confirm_ = 0;
  VirtualList *episodes_ = nullptr, *cast_ = nullptr;
  std::vector<ActionButton*> seasonButtons_;
  std::vector<media::Item> seasons_, episodeItems_;
  std::vector<media::Person> cast_items_;
  media::Item nextUp_;
  bool hasNextUp_ = false, seasonChosen_ = false;
  int seasonIndex_ = -1, shownEpisode_ = -1, lastTab_ = -1;
  float tabDwell_ = 0;
  Node* firstFocus_ = nullptr;
  bool movedFocus_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeDetailScreen(Browser& b, const media::Item& item) {
  return std::make_unique<DetailScreen>(b, item);
}

std::unique_ptr<Screen> makeShowScreen(Browser& b, const media::Item& show, const std::string& seasonId,
                                       const std::string& episodeId) {
  return std::make_unique<DetailScreen>(b, show, seasonId, episodeId);
}

}  // namespace mt::browse
