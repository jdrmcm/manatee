// One library as a poster grid, with sort and filters (genre, decade,
// watched state). Pages load as the grid scrolls; cached pages show at once.
// Two more chips set the library's default audio and subtitle language
// (kept on this device; see media/tracks.h).
#include <algorithm>
#include <ctime>
#include <map>
#include <set>

#include "browse/cards.h"
#include "browse/screens.h"
#include "media/tracks.h"
#include "ui/collections.h"

namespace mt::browse {

using namespace ui;

namespace {

const Vec2 kPoster{190, 285};
constexpr int kColumns = 8;
constexpr int kPage = 64;

const char* kSortNames[] = {"A\xE2\x80\x93Z", "Added", "Year", "Rating"};
const char* kWatchNames[] = {"All", "Unwatched", "Watched", "Started"};

// Dims the page and holds a popup at a position.
class Scrim : public Node {
 public:
  void drawSelf(Painter& p) override { p.rect(frame, 0, Color::hex(0x00000099)); }
};

class LibraryScreen : public Screen {
 public:
  LibraryScreen(Browser& b, media::Item lib) : Screen(b), lib_(std::move(lib)) {
    query_.libraryId = lib_.id;
    query_.collectionType = lib_.collectionType;
    query_.limit = kPage;
  }

  void build() override {
    root_->axis = Axis::Stack;
    content_ = root_->add<Node>();
    content_->axis = Axis::Column;
    content_->align = Align::Stretch;
    content_->width = 1920;
    content_->height = 1080;
    Node* head = content_->add<Node>();
    head->axis = Axis::Row;
    head->align = Align::Center;
    head->padding = Insets{look::kSide, 52, look::kSide, 0};
    head->gap = 24;
    auto* title = head->add<Label>(lib_.name, look::kTitle, FontWeight::SemiBold);
    (void)title;
    count_ = head->add<Label>("", look::kMeta, FontWeight::Medium);
    count_->color = theme().textDim;
    count_->padding = Insets{0, 10, 0, 0};

    Node* bar = content_->add<Node>();
    bar->axis = Axis::Row;
    bar->gap = 14;
    bar->padding = Insets{look::kSide - 4, 22, look::kSide, 10};
    sortBtn_ = bar->add<ActionButton>(Icon::Sort, "", ActionButton::Kind::Pill);
    sortBtn_->onActivate = [this] { openSort(); };
    genreBtn_ = bar->add<ActionButton>(Icon::Filter, "Genre", ActionButton::Kind::Pill);
    genreBtn_->onActivate = [this] { openGenres(); };
    yearBtn_ = bar->add<ActionButton>(Icon::None, "Year", ActionButton::Kind::Pill);
    yearBtn_->onActivate = [this] { openYears(); };
    watchBtn_ = bar->add<ActionButton>(Icon::Check, "", ActionButton::Kind::Pill);
    watchBtn_->onActivate = [this] { openWatched(); };
    // Server libraries only: the offline grids mix every library.
    bool server = lib_.id.rfind("offline:", 0) != 0;
    audioBtn_ = bar->add<ActionButton>(Icon::Audio, "", ActionButton::Kind::Pill);
    audioBtn_->onActivate = [this] { openAudio(); };
    audioBtn_->setVisible(server);
    subsBtn_ = bar->add<ActionButton>(Icon::Subtitles, "", ActionButton::Kind::Pill);
    subsBtn_->onActivate = [this] { openSubtitles(); };
    subsBtn_->setVisible(server);
    if (repo() && server) {
      tracks_ = repo()->trackPrefs(media::libraryScope(lib_.id));
      std::weak_ptr<bool> alive = alive_;
      repo()->languages(lib_.id, [this, alive](const media::Result<media::LibraryLanguages>& r) {
        if (!alive.expired() && r.ok) langs_ = r.value;
      });
    }

    Vec2 cell = Card::sizeFor(Card::Style::Poster, kPoster);
    float gap = (1920 - 2 * look::kSide - kColumns * kPoster.x) / (kColumns - 1);
    grid_ = content_->add<VirtualList>(cell, gap, kColumns);
    grid_->width = 1920;
    grid_->grow = 1;
    grid_->padding = Insets{look::kSide, 26, look::kSide, 60};
    grid_->revealMargin = 30;
    grid_->margin = 1;
    grid_->create = [] { return std::make_unique<Card>(Card::Style::Poster, kPoster); };
    grid_->bind = [this](Node* n, int i) { bindCard(static_cast<Card*>(n), i); };
    grid_->onRange = [this](int first, int last) { ensurePages(first, last); };

    empty_ = content_->add<Label>("", look::kBody);
    empty_->color = theme().textDim;
    empty_->padding = Insets{look::kSide, 0, 0, 0};
    empty_->setVisible(false);

    syncButtons();
    reload();
    std::weak_ptr<bool> alive = alive_;
    if (repo())
      repo()->genres(lib_.id, [this, alive](const media::Result<std::vector<std::string>>& r) {
        if (!alive.expired() && r.ok) genres_ = r.value;
      });
  }

  Node* initialFocus() override {
    if (popupScrim_) return popup_ ? popup_->selectedNode() : nullptr;
    if (Node* n = grid_->built(std::max(0, grid_->focusedIndex())); n && n->visible) return n;
    return sortBtn_;
  }

  Node* focusRoot() override { return popupScrim_ ? popupScrim_ : root_; }

  bool back() override {
    if (popupScrim_) {
      closePopup();
      return true;
    }
    return false;
  }

  void refresh() override {
    // Played state changed: fetch loaded pages again in place.
    std::set<int> pages;
    for (auto& [p, items] : pages_) pages.insert(p);
    for (int p : pages) fetchPage(p, true);
  }

 private:
  void syncButtons() {
    sortBtn_->setLabel(kSortNames[int(query_.sort)]);
    genreBtn_->setLabel(query_.genre.empty() ? "Genre" : query_.genre);
    genreBtn_->setSelected(!query_.genre.empty());
    yearBtn_->setLabel(query_.decade ? std::to_string(query_.decade) + "s" : "Year");
    watchBtn_->setLabel(kWatchNames[int(query_.watched)]);
    audioBtn_->setLabel(tracks_.audio.empty() ? "Auto" : media::langName(tracks_.audio));
    audioBtn_->setSelected(!tracks_.audio.empty());
    subsBtn_->setLabel(tracks_.subtitles.empty()   ? "Auto"
                       : tracks_.subtitles == "off" ? "Off"
                                                    : media::langName(tracks_.subtitles));
    subsBtn_->setSelected(!tracks_.subtitles.empty());
  }

  // Languages to offer: those found in the library that have a name, else
  // common ones; the current choice is always there.
  std::vector<std::string> offered(const std::vector<std::string>& found, const std::string& current) {
    std::vector<std::string> v;
    for (auto& l : found)
      if (media::langName(l) != l) v.push_back(l);  // codes with no name are left out
    if (v.empty()) v = media::commonLanguages();
    if (!current.empty() && current != "off" && std::find(v.begin(), v.end(), current) == v.end())
      v.insert(v.begin(), current);
    return v;
  }

  void saveTracks() {
    if (media::Repository* r = repo()) r->setTrackPrefs(media::libraryScope(lib_.id), tracks_);
    syncButtons();
  }

  void openAudio() {
    popupAnchor_ = audioBtn_;
    std::vector<std::string> langs = offered(langs_.audio, tracks_.audio);
    std::vector<std::string> opts = {"Auto"}, details = {"File default"};
    int sel = 0;
    for (size_t i = 0; i < langs.size(); ++i) {
      opts.push_back(media::langName(langs[i]));
      if (langs[i] == tracks_.audio) sel = int(i) + 1;
    }
    openPopup("Audio", opts, sel, audioBtn_, [this, langs](int i) {
      tracks_.audio = i == 0 ? "" : langs[i - 1];
      saveTracks();
    }, details);
  }

  void openSubtitles() {
    popupAnchor_ = subsBtn_;
    std::vector<std::string> langs = offered(langs_.subtitles, tracks_.subtitles);
    std::vector<std::string> opts = {"Auto", "Off"}, details = {"On for foreign audio", ""};
    int sel = tracks_.subtitles == "off" ? 1 : 0;
    for (size_t i = 0; i < langs.size(); ++i) {
      opts.push_back(media::langName(langs[i]));
      if (langs[i] == tracks_.subtitles) sel = int(i) + 2;
    }
    openPopup("Subtitles", opts, sel, subsBtn_, [this, langs](int i) {
      tracks_.subtitles = i == 0 ? "" : i == 1 ? "off" : langs[i - 2];
      saveTracks();
    }, details);
  }

  void reload() {
    ++generation_;
    pages_.clear();
    inFlight_.clear();
    total_ = -1;
    grid_->setCount(0);
    grid_->scroll.snap(0);
    count_->setText("");
    empty_->setVisible(false);
    fetchPage(0, false);
  }

  void fetchPage(int page, bool refresh) {
    media::Repository* r = repo();
    if (!r || (inFlight_.count(page) && !refresh)) return;
    inFlight_.insert(page);
    media::LibraryQuery q = query_;
    q.start = page * kPage;
    int gen = generation_;
    std::weak_ptr<bool> alive = alive_;
    r->libraryPage(q, [this, alive, gen, page](const media::Result<media::ItemPage>& res) {
      if (alive.expired() || gen != generation_) return;
      if (!res.ok) {
        if (res.final) inFlight_.erase(page);
        if (res.final && total_ < 0 && !res.cached) {
          empty_->setText("Can't reach the server");
          empty_->setVisible(true);
        }
        return;
      }
      pages_[page] = res.value.items;
      if (res.final) inFlight_.erase(page);
      if (res.value.total != total_) {
        total_ = res.value.total;
        grid_->setCount(total_);
        count_->setText(std::to_string(total_) + (total_ == 1 ? " title" : " titles"));
        empty_->setText("Nothing matches");
        empty_->setVisible(total_ == 0);
      } else {
        grid_->rebindAll();
      }
    });
  }

  void ensurePages(int first, int last) {
    if (total_ <= 0) return;
    for (int p = first / kPage; p <= last / kPage; ++p)
      if (!pages_.count(p)) fetchPage(p, false);
  }

  void bindCard(Card* c, int i) {
    int page = i / kPage, off = i % kPage;
    auto it = pages_.find(page);
    if (it == pages_.end() || off >= int(it->second.size())) {
      c->bindPlaceholder();
      c->onActivate = nullptr;
      return;
    }
    const media::Item& item = it->second[off];
    c->bindItem(item, repo());
    media::Item copy = item;
    c->onActivate = [this, copy] { b_.openItem(copy); };
  }

  void openPopup(const std::string& title, std::vector<std::string> options, int selected, Node* anchor,
                 std::function<void(int)> onPick, const std::vector<std::string>& details = {}) {
    closePopup();
    auto* scrim = root_->add<Scrim>();
    scrim->width = 1920;
    scrim->height = 1080;
    scrim->axis = Axis::Stack;
    float x = anchor ? anchor->frame.x : look::kSide;
    float y = anchor ? anchor->frame.bottom() + 14 : 200;
    scrim->padding = Insets{std::min(x, 1920.f - 580), y, 0, 0};
    // Picking destroys the popup that runs the callback: finish next frame.
    popup_ = scrim->add<Popup>(title, options, selected, [this, onPick](int i) {
      std::weak_ptr<bool> alive = alive_;
      b_.host().mainQueue().post([this, alive, onPick, i] {
        if (alive.expired()) return;
        closePopup();
        onPick(i);
      });
    }, details);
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

  void openSort() {
    popupAnchor_ = sortBtn_;
    std::vector<std::string> opts(std::begin(kSortNames), std::end(kSortNames));
    openPopup("Sort", opts, int(query_.sort), sortBtn_, [this](int i) {
      query_.sort = media::SortBy(i);
      query_.descending = query_.sort != media::SortBy::Name;
      syncButtons();
      reload();
    });
  }

  void openGenres() {
    popupAnchor_ = genreBtn_;
    std::vector<std::string> opts = {"Any genre"};
    int sel = 0;
    for (size_t i = 0; i < genres_.size(); ++i) {
      opts.push_back(genres_[i]);
      if (genres_[i] == query_.genre) sel = int(i) + 1;
    }
    openPopup("Genre", opts, sel, genreBtn_, [this](int i) {
      query_.genre = i == 0 ? "" : genres_[i - 1];
      syncButtons();
      reload();
    });
  }

  void openYears() {
    popupAnchor_ = yearBtn_;
    std::time_t now = std::time(nullptr);
    int thisYear = std::localtime(&now)->tm_year + 1900;
    std::vector<int> decades;
    for (int d = thisYear / 10 * 10; d >= 1920; d -= 10) decades.push_back(d);
    std::vector<std::string> opts = {"Any year"};
    int sel = 0;
    for (size_t i = 0; i < decades.size(); ++i) {
      opts.push_back(std::to_string(decades[i]) + "s");
      if (decades[i] == query_.decade) sel = int(i) + 1;
    }
    openPopup("Year", opts, sel, yearBtn_, [this, decades](int i) {
      query_.decade = i == 0 ? 0 : decades[i - 1];
      syncButtons();
      reload();
    });
  }

  void openWatched() {
    popupAnchor_ = watchBtn_;
    std::vector<std::string> opts(std::begin(kWatchNames), std::end(kWatchNames));
    openPopup("Show", opts, int(query_.watched), watchBtn_, [this](int i) {
      query_.watched = media::WatchFilter(i);
      syncButtons();
      reload();
    });
  }

  media::Item lib_;
  media::LibraryQuery query_;
  Label *count_ = nullptr, *empty_ = nullptr;
  ActionButton *sortBtn_ = nullptr, *genreBtn_ = nullptr, *yearBtn_ = nullptr, *watchBtn_ = nullptr;
  ActionButton *audioBtn_ = nullptr, *subsBtn_ = nullptr;
  media::TrackPrefs tracks_;       // this library's defaults
  media::LibraryLanguages langs_;  // found in its files
  VirtualList* grid_ = nullptr;
  Node* content_ = nullptr;
  Node* popupScrim_ = nullptr;
  Node* popupAnchor_ = nullptr;
  Popup* popup_ = nullptr;
  std::map<int, std::vector<media::Item>> pages_;
  std::set<int> inFlight_;
  std::vector<std::string> genres_;
  int total_ = -1;
  int generation_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeLibraryScreen(Browser& b, const media::Item& library) {
  return std::make_unique<LibraryScreen>(b, library);
}

}  // namespace mt::browse
