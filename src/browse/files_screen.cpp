// Files: video files on the headset, a microSD card or a USB drive
// (media/local_files.h). Places on the left, the open folder on the
// right; a folder opens in place, a file plays. Back goes up a folder,
// then leaves the page. Under the places, a still from the middle of the
// video pointed at (video/still_cache.h).
#include <cmath>
#include <cstdio>

#include "browse/screens.h"
#include "media/item_facts.h"
#include "media/local_files.h"
#include "video/still_cache.h"

namespace mt::browse {

using namespace ui;

namespace {

// The still in a dark well, whole, whatever its shape. A new one fades in
// over the last; a film icon shows where there is none.
class StillView : public Node {
 public:
  void show(const media::ImageRequest& r) {
    if (r.key == now_.req.key) return;
    if (nowAlpha_.value > 0) {
      before_ = now_;
      beforeAlpha_.snap(nowAlpha_.value);
    }
    beforeAlpha_.set(0);
    now_.set(r);
    nowAlpha_.snap(0);
    invalidate();
  }

  bool animateSelf(float dt) override {
    bool redraw = false;
    now_.step(redraw);
    // The fade here replaces the slot's own, which skips pictures that are
    // already in memory.
    bool ready = now_.alpha > 0;
    if (ready) now_.alpha = 1;
    nowAlpha_.set(ready ? 1.f : 0.f);
    bool moving = nowAlpha_.step(dt);
    moving |= beforeAlpha_.step(dt);
    if (moving) invalidate();
    return moving;
  }

  void drawSelf(Painter& p) override {
    const float radius = theme().radiusCard;
    drawWell(p, frame, radius);
    drawIcon(p, Icon::Film, frame.center(), 56, theme().textFaint.withAlpha(0.45f));
    drawStill(p, before_, beforeAlpha_);
    drawStill(p, now_, nowAlpha_);
  }

 private:
  void drawStill(Painter& p, const ImageSlot& s, float alpha) {
    unsigned tex = 0;
    Rect dst, uv;
    if (alpha <= 0 || !s.resolve(frame, true, {0.5f, 0.5f}, tex, dst, uv)) return;
    p.image(tex, dst, Color{1, 1, 1, alpha}, theme().radiusCard, uv);
    drawRim(p, dst, theme().radiusCard, 0.5f * alpha);
  }

  ImageSlot now_, before_;
  Smoothed nowAlpha_{0, 0.08f}, beforeAlpha_{0, 0.08f};
};

// The still with the facts and the whole file name under it, faded as one.
class StillPanel : public Node {
 public:
  static constexpr float kWidth = 480, kHeight = 270;

  StillPanel() {
    axis = Axis::Column;
    gap = 10;
    width = kWidth;
    still_ = add<StillView>();
    still_->width = kWidth;
    still_->height = kHeight;
    facts_ = add<Label>("", look::kMeta);
    facts_->color = theme().textDim;
    facts_->height = 32;  // the name stays put while they are not known
    name_ = add<Label>("", look::kMeta, FontWeight::Medium);
    name_->setWrap(kWidth, 5);
  }

  void show(const std::string& name) {
    name_->setText(name);
    fade_.set(1);
  }
  void hide() { fade_.set(0); }
  void setStill(const StillInfo* s) {
    media::ImageRequest r;
    std::string facts;
    if (s) {
      if (s->ok) r = {s->key, s->file, {}};
      if (s->duration > 0) facts = formatTime(s->duration);
      if (s->videoWidth > 0 && s->videoHeight > 0)
        facts += (facts.empty() ? "" : " \xC2\xB7 ") + std::to_string(s->videoWidth) + " \xC3\x97 " +
                 std::to_string(s->videoHeight);
    }
    still_->show(r);
    facts_->setText(facts);
  }

  bool animateSelf(float dt) override {
    bool moving = fade_.step(dt);
    if (moving) invalidate();
    return moving;
  }
  void draw(Painter& p) override {
    if (fade_.value <= 0.002f) return;
    p.pushOpacity(fade_.value);
    Node::draw(p);
    p.popOpacity();
  }

 private:
  StillView* still_;
  Label *facts_, *name_;
  Smoothed fade_{0, 0.08f};
};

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

    Node* left = cols->add<Node>();
    left->axis = Axis::Column;
    left->gap = 28;
    // Scrolls when there are many places, so the still keeps its room.
    auto* placeList = left->add<ScrollList>();
    placeList->maxHeight = 330;
    placeList->align = Align::Stretch;
    places_ = placeList->add<Group>(480, "Places");
    places_->revealTarget = false;
    if (b_.host().stills()) panel_ = left->add<StillPanel>();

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
      r->revealTarget = true;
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

  // The way a file is shown may have been picked in the player.
  void played(const media::Item& item) override {
    if (target_ >= 0) pickTarget(target_);
  }

  void update(float dt) override {
    if (!panel_) return;
    // The row the ray came to last, or the one the stick went to. Off the
    // list the still stays, so it does not come and go with the ray.
    int hovered = -1, focused = -1;
    for (size_t k = 0; k < entryRows_.size(); ++k) {
      if (entryRows_[k]->hovered) hovered = int(k);
      if (entryRows_[k]->focused) focused = int(k);
    }
    int to = target_;
    if (focused >= 0 && focused != focusedWas_ && (entryRows_[size_t(focused)]->focusShown || target_ < 0)) to = focused;
    if (hovered >= 0 && hovered != hoveredWas_) to = hovered;
    hoveredWas_ = hovered;
    focusedWas_ = focused;
    if (to != target_) pickTarget(to);
    if (target_ < 0 || shown_[size_t(target_)].folder) return;
    const media::LocalEntry& e = shown_[size_t(target_)];
    panel_->setStill(b_.host().stills()->get(e.path, e.size, e.modified, layout_));
  }

  std::vector<media::LocalPlace> places;

 private:
  void pickTarget(int k) {
    target_ = k;
    if (!panel_) return;
    if (k < 0 || shown_[size_t(k)].folder) return panel_->hide();
    layout_ = b_.host().pickedLayout(shown_[size_t(k)].path);
    panel_->show(shown_[size_t(k)].name);
  }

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
    hoveredWas_ = focusedWas_ = -1;
    Row* focus = nullptr;
    for (size_t k = 0; k < shown_.size(); ++k) {
      const media::LocalEntry& e = shown_[k];
      Row* r = entries_->addRow(e.name, Row::Kind::Chevron, e.folder ? Icon::Folder : Icon::Film);
      r->revealTarget = true;
      if (!e.folder) r->setValue(media::bytesText(e.size));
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
    pickTarget(-1);
    if (focus) b_.focus().setFocus(focus);
    else if (!entryRows_.empty() && b_.focus().focused() && !b_.focus().reachable(b_.focus().focused()))
      b_.focus().setFocus(entryRows_.front());
  }

  Group *places_ = nullptr, *entries_ = nullptr;
  ScrollList* list_ = nullptr;
  Label *where_ = nullptr, *emptyTitle_ = nullptr, *emptyNote_ = nullptr;
  Node* empty_ = nullptr;
  StillPanel* panel_ = nullptr;
  int target_ = -1;  // the entry the still is of
  int hoveredWas_ = -1, focusedWas_ = -1;
  std::string layout_;  // picked for it in the player
  std::vector<Row*> placeRows_, entryRows_;
  std::vector<media::LocalEntry> shown_;
  std::string path_;
  size_t place_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeFilesScreen(Browser& b) { return std::make_unique<FilesScreen>(b); }

}  // namespace mt::browse
