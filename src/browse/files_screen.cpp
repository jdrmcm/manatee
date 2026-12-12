// Files: video files on the headset, a microSD card or a USB drive
// (media/local_files.h). Places on the left, the open folder on the
// right; a folder opens in place, a file plays. Back goes up a folder,
// then leaves the page.
#include <cmath>
#include <cstdio>

#include "browse/screens.h"
#include "media/local_files.h"

namespace mt::browse {

using namespace ui;

namespace {

std::string sizeOf(int64_t b) {
  char buf[32];
  double gb = double(b) / 1e9;
  if (gb >= 100) std::snprintf(buf, sizeof buf, "%.0f GB", gb);
  else if (gb >= 1) std::snprintf(buf, sizeof buf, "%.1f GB", gb);
  else std::snprintf(buf, sizeof buf, "%.0f MB", b <= 0 ? 0.0 : std::max(1.0, double(b) / 1e6));
  return buf;
}

class FilesScreen : public Screen {
 public:
  explicit FilesScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Column;
    root_->padding = Insets{look::kSide, 56, look::kSide, 0};
    root_->gap = 10;
    root_->add<Label>("Files", look::kTitle, FontWeight::SemiBold);
    where_ = root_->add<Label>("", look::kMeta);
    where_->color = theme().textDim;
    Node* cols = root_->add<Node>();
    cols->axis = Axis::Row;
    cols->gap = 48;
    cols->padding = Insets{0, 18, 0, 0};

    places_ = cols->add<Group>(480, "Places");
    places_->revealTarget = false;

    Node* right = cols->add<Node>();
    right->axis = Axis::Column;
    right->gap = 10;
    list_ = right->add<ScrollList>();
    list_->maxHeight = 1080 - 56 - 160;
    list_->align = Align::Stretch;
    list_->margin = 60;
    entries_ = list_->add<Group>(1150, "Videos and folders");
    entries_->revealTarget = false;
    empty_ = right->add<Node>();
    empty_->axis = Axis::Column;
    empty_->gap = 12;
    empty_->padding = Insets{28, 40, 0, 0};
    emptyTitle_ = empty_->add<Label>("", look::kRowTitle, FontWeight::SemiBold);
    emptyNote_ = empty_->add<Label>("", look::kBody);
    emptyNote_->setWrap(1000, 3);
    emptyNote_->color = theme().textDim;
    empty_->setVisible(false);

    places = b_.host().localPlaces();
    for (size_t i = 0; i < places.size(); ++i) {
      const media::LocalPlace& pl = places[i];
      Row* r = places_->addRow(pl.name, Row::Kind::Chevron, pl.card ? Icon::Card : pl.removable ? Icon::Download : Icon::Folder);
      r->onActivate = [this, i] { openPlace(i); };
      placeRows_.push_back(r);
    }
    if (!places.empty()) openPlace(0, false);
  }

  Node* initialFocus() override {
    if (!entryRows_.empty()) return entryRows_.front();
    return placeRows_.empty() ? nullptr : placeRows_[std::min(place_, placeRows_.size() - 1)];
  }

  bool back() override {
    // Up one folder while inside a place.
    if (place_ < places.size() && path_ != places[place_].path) {
      std::string up = path_.substr(0, path_.find_last_of('/'));
      std::string from = path_;
      open(up, from);
      return true;
    }
    return false;
  }

  void resumed() override {
    // A card may have come or gone, a file been added.
    open(path_, focusedPath());
  }

  std::vector<media::LocalPlace> places;

 private:
  void openPlace(size_t i, bool focusList = true) {
    place_ = i;
    for (size_t k = 0; k < placeRows_.size(); ++k) placeRows_[k]->setValue(k == i ? "Open" : "");
    open(places[i].path, {});
    if (focusList && !entryRows_.empty()) b_.focus().setFocus(entryRows_.front());
  }

  std::string focusedPath() const {
    for (size_t k = 0; k < entryRows_.size(); ++k)
      if (entryRows_[k]->focused) return shown_[k].path;
    return {};
  }

  // Lists `path`, focusing the entry at `focusPath` if it is there. Takes
  // copies: a row's own callback calls this, and clearing the rows frees it.
  void open(std::string path, std::string focusPath) {
    path_ = path;
    std::string error;
    bool ok = media::listFolder(path, shown_, error);
    entries_->rows->clearChildren();
    entryRows_.clear();
    Row* focus = nullptr;
    for (size_t k = 0; k < shown_.size(); ++k) {
      const media::LocalEntry& e = shown_[k];
      Row* r = entries_->addRow(e.name, Row::Kind::Chevron, e.folder ? Icon::Folder : Icon::Film);
      r->revealTarget = true;
      if (!e.folder) r->setValue(sizeOf(e.size));
      std::string p = e.path;
      bool folder = e.folder;
      r->onActivate = [this, p, folder] {
        if (folder)
          open(p, {});
        else
          b_.host().playFile(p);
      };
      if (e.path == focusPath) focus = r;
      entryRows_.push_back(r);
    }
    list_->scroll.snap(0);
    std::string shownPath = path;
    if (place_ < places.size() && path.rfind(places[place_].path, 0) == 0)
      shownPath = places[place_].name + path.substr(places[place_].path.size());
    where_->setText(shownPath);
    bool none = shown_.empty();
    list_->setVisible(!none);
    empty_->setVisible(none);
    if (!ok) {
      emptyTitle_->setText(error);
      emptyNote_->setText(place_ < places.size() && places[place_].removable
                              ? "Check that the card or drive is in."
                              : "Copy videos to the Videos folder in the home folder, or onto a microSD card.");
    } else if (none) {
      emptyTitle_->setText("No videos here");
      emptyNote_->setText("Copy videos (.mkv, .mp4 and the like) here, or onto a microSD card or USB drive.");
    }
    root_->invalidateLayout();
    if (focus) b_.focus().setFocus(focus);
    else if (!entryRows_.empty() && b_.focus().focused() && !b_.focus().reachable(b_.focus().focused()))
      b_.focus().setFocus(entryRows_.front());
  }

  Group *places_ = nullptr, *entries_ = nullptr;
  ScrollList* list_ = nullptr;
  Label *where_ = nullptr, *emptyTitle_ = nullptr, *emptyNote_ = nullptr;
  Node* empty_ = nullptr;
  std::vector<Row*> placeRows_, entryRows_;
  std::vector<media::LocalEntry> shown_;
  std::string path_;
  size_t place_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeFilesScreen(Browser& b) { return std::make_unique<FilesScreen>(b); }

}  // namespace mt::browse
