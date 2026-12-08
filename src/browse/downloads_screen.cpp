// Downloads: what is queued and what is on the device, where it goes, and
// how much room it takes. The storage bar shows downloads, other files and
// free space on the chosen volume; the location button picks another one
// (internal storage or a card). Downloaded movies and shows are listed by
// size, biggest first; a show opens its own list by season. A line by the
// title counts what finished in the background since the app last ran
// (media/background.h). Removing takes
// a second press on the same button, so the stick can always reach it and
// nothing opens over the page.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

#include "browse/cards.h"
#include "browse/screens.h"
#include "media/media_url.h"

namespace mt::browse {

using namespace ui;
using media::DownloadEntry;
using media::DownloadState;
using media::ItemKind;

namespace {

constexpr float kConfirmSeconds = 4;
const Vec2 kThumb{192, 108};

std::string bytesText(int64_t b) {
  char buf[32];
  double gb = double(b) / 1e9;
  if (gb >= 100) std::snprintf(buf, sizeof buf, "%.0f GB", gb);
  else if (gb >= 1) std::snprintf(buf, sizeof buf, "%.1f GB", gb);
  else std::snprintf(buf, sizeof buf, "%.0f MB", b <= 0 ? 0.0 : std::max(1.0, double(b) / 1e6));
  return buf;
}

std::string join(const std::vector<std::string>& parts) {
  std::string s;
  for (auto& p : parts)
    if (!p.empty()) s += (s.empty() ? "" : "  \xC2\xB7  ") + p;
  return s;
}

bool active(DownloadState s) {
  return s == DownloadState::Queued || s == DownloadState::Downloading || s == DownloadState::Paused ||
         s == DownloadState::Failed;
}

// One line in the list: artwork, title, a detail line, and for transfers a
// progress bar. Focusable; activating it opens the item.
class EntryRow : public Node {
 public:
  EntryRow() {
    focusable = true;
    height = 132;
    grow = 1;
  }
  void set(const std::string& title, const std::string& detail, const std::string& size, float progress,
           bool dim, const media::ImageRequest& art, const media::DownloadInfo& badge) {
    bool changed = title != title_ || detail != detail_ || size != size_ || progress != progress_ || dim != dim_ ||
                   badge.state != badge_.state || std::fabs(badge.progress - badge_.progress) > 0.002f;
    if (title != title_ || detail != detail_ || size != size_) shaped_ = false;
    title_ = title;
    detail_ = detail;
    size_ = size;
    progress_ = progress;
    dim_ = dim;
    badge_ = badge;
    if (image_.set(art)) changed = true;
    if (changed) invalidate();
  }
  bool animateSelf(float dt) override {
    bool redraw = false;
    bool fading = image_.step(redraw);
    if (redraw) invalidate();
    return fading;
  }
  void drawSelf(Painter& p) override {
    const Theme& th = theme();
    Look k = lookOf(*this);
    float f = k.lift;
    Rect r = liftedRect(frame.inset(2), k, th.liftRow);
    float radius = th.radiusCard;
    // A row of the list on its own surface; the ray lifts and lightens it.
    drawElevation(p, r, radius, f);
    p.rect(r, radius, mix(th.group, th.rowHover, f));
    drawSheen(p, r, radius, f * 0.6f);
    drawFlash(p, r, radius, k.press);
    drawFocusRing(p, r, radius, k.focus);
    Rect img{r.x + 14, r.center().y - kThumb.y * 0.5f, kThumb.x, kThumb.y};
    if (image_.alpha < 1) p.rect(img, 10, th.placeholder);
    image_.draw(p, img, 10, Color{1, 1, 1, dim_ ? 0.45f + 0.4f * f : 1.f});
    if (badge_.state != DownloadState::None) drawDownloadBadge(p, {img.x + 22, img.y + 22}, 15, badge_);
    if (!shaped_) {
      titleS_ = p.fonts().shape(title_, 26, FontWeight::SemiBold);
      detailS_ = p.fonts().shape(detail_, 21, FontWeight::Regular);
      sizeS_ = p.fonts().shape(size_, 24, FontWeight::Medium);
      shaped_ = true;
    }
    Color fg = dim_ ? mix(th.textDim, th.text, f) : th.text;
    Color sub = th.textDim;
    float x = img.right() + 28;
    float right = r.right() - 28;
    bool bar = progress_ >= 0;
    float ty = r.center().y + (bar ? -14 : -4);
    p.pushClip({x, r.y, right - x - sizeS_.width - 30, r.h});
    p.text(titleS_, {std::round(x), std::round(ty)}, fg);
    p.text(detailS_, {std::round(x), std::round(ty + 34)}, sub);
    p.popClip();
    p.text(sizeS_, {std::round(right - sizeS_.width), std::round(r.center().y + 9)}, th.text);
    if (bar) {
      Rect b{x, ty + 54, std::min(760.f, right - x - sizeS_.width - 40), 6};
      p.rect(b, 3, Color::hex(0xFFFFFF26));
      p.rect({b.x, b.y, std::max(b.h, b.w * clampf(progress_, 0, 1)), b.h}, 3, dim_ ? th.textDim : th.accent);
    }
  }

 private:
  std::string title_, detail_, size_;
  float progress_ = -1;
  bool dim_ = false;
  media::DownloadInfo badge_;
  ImageSlot image_;
  ShapedText titleS_, detailS_, sizeS_;
  bool shaped_ = false;
};

// Downloads, other files and free space on one volume.
class StorageBar : public Node {
 public:
  StorageBar() {
    height = 14;
    grow = 1;
  }
  void set(double mine, double other) {
    if (mine == mine_ && other == other_) return;
    mine_ = mine;
    other_ = other;
    invalidate();
  }
  void drawSelf(Painter& p) override {
    const Theme& th = theme();
    Rect r = frame;
    p.rect(r, r.h * 0.5f, Color::hex(0xFFFFFF1A));
    float o = float(clampf(float(other_ + mine_), 0, 1)) * r.w;
    if (o > 0) p.rect({r.x, r.y, std::max(o, r.h), r.h}, r.h * 0.5f, Color::hex(0xFFFFFF52));
    float m = float(clampf(float(mine_), 0, 1)) * r.w;
    if (m > 0) p.rect({r.x, r.y, std::max(m, r.h), r.h}, r.h * 0.5f, th.accent);
  }

 private:
  double mine_ = 0, other_ = 0;
};

// Section heading with an optional trailing button.
Label* heading(Node* parent, const std::string& text) {
  auto* l = parent->add<Label>(text, look::kRowTitle, FontWeight::SemiBold);
  l->padding = Insets{look::kSide, 30, 0, 10};
  return l;
}

class Scrim : public Node {
 public:
  void drawSelf(Painter& p) override { p.rect(frame, 0, Color::hex(0x00000099)); }
};

struct Line {
  std::string key;  // stable across refreshes: focus follows it
  enum class Kind { Item, Show, Season } kind = Kind::Item;
  media::Item item;  // the download, or the show / season it stands for
  std::vector<DownloadEntry> entries;
  int64_t bytes = 0;
};

class DownloadsScreen : public Screen {
 public:
  DownloadsScreen(Browser& b, const media::Item* show) : Screen(b) {
    if (show) {
      show_ = *show;
      scoped_ = true;
    }
  }

  void build() override {
    root_->axis = Axis::Stack;
    page_ = root_->add<ScrollList>();
    page_->width = 1920;
    page_->maxHeight = 1080;
    page_->align = Align::Stretch;
    page_->scroll.tau = 0.12f;
    page_->margin = 60;

    Node* head = page_->add<Node>();
    head->axis = Axis::Row;
    head->align = Align::Center;
    head->padding = Insets{look::kSide, 52, look::kSide, 0};
    head->gap = 24;
    head->add<Label>(scoped_ ? show_.name : "Downloads", look::kTitle, FontWeight::SemiBold);
    count_ = head->add<Label>("", look::kMeta, FontWeight::Medium);
    count_->color = theme().textDim;
    count_->padding = Insets{0, 10, 0, 0};
    if (!scoped_) {
      background_ = head->add<Label>("", look::kMeta, FontWeight::Medium);
      background_->accentColor = true;
      background_->padding = Insets{0, 10, 0, 0};
      background_->setVisible(false);
    }

    if (!scoped_) {
      Node* storage = page_->add<Node>();
      storage->axis = Axis::Column;
      storage->align = Align::Stretch;
      storage->padding = Insets{look::kSide, 30, look::kSide, 0};
      storage->gap = 14;
      bar_ = storage->add<StorageBar>();
      storageText_ = storage->add<Label>("", look::kMeta);
      storageText_->color = Color::hex(0xC9CED6FF);

      Node* actions = page_->add<Node>();
      actions->axis = Axis::Row;
      actions->gap = 14;
      actions->padding = Insets{look::kSide - 4, 26, look::kSide, 6};
      location_ = actions->add<ActionButton>(Icon::Card, "", ActionButton::Kind::Pill);
      location_->onActivate = [this] { openVolumes(); };
      pauseAll_ = actions->add<ActionButton>(Icon::Pause, "Pause all", ActionButton::Kind::Pill);
      pauseAll_->onActivate = [this] {
        if (auto* r = repo()) r->pauseDownload(media::Item{}, !allPaused_);
      };
      removeWatched_ = actions->add<ActionButton>(Icon::Trash, "Remove watched", ActionButton::Kind::Pill);
      removeWatched_->onActivate = [this] { removeWatchedPressed(); };
      // Rarely used: the last pill in the row.
      pasteUrl_ = actions->add<ActionButton>(Icon::Globe, "Paste media URL", ActionButton::Kind::Pill);
      pasteUrl_->onActivate = [this] { b_.openMediaUrl(); };
    }
    list_ = page_->add<Node>();
    list_->axis = Axis::Column;
    list_->align = Align::Stretch;
    empty_ = page_->add<Label>("", look::kBody);
    empty_->color = theme().textDim;
    empty_->padding = Insets{look::kSide, 40, 0, 0};
    page_->add<Node>()->height = 80;
    refreshAll(true);
  }

  Node* initialFocus() override {
    if (scrim_) return popup_ ? popup_->selectedNode() : nullptr;
    // The top row.
    for (auto& line : list_->children)
      for (auto& c : line->children)
        if (dynamic_cast<EntryRow*>(c.get()) && c->shown()) return c.get();
    if (location_) return location_;
    return nullptr;
  }

  Node* focusRoot() override { return scrim_ ? scrim_ : root_; }

  ~DownloadsScreen() override {
    if (backgroundShown_ > 0) b_.host().backgroundSeen();
  }

  bool back() override {
    if (scrim_) {
      closePopup();
      return true;
    }
    return false;
  }

  void resumed() override { refreshAll(true); }

  void update(float dt) override {
    media::Repository* r = repo();
    if (!r) return;
    for (auto& [btn, t] : confirms_) {
      if (t <= 0) continue;
      t -= dt;
      if (t <= 0 || !btn->focused) {
        t = 0;
        dataVersion_ = 0;  // labels back
      }
    }
    storageClock_ += dt;
    if (r->downloadsVersion() != dataVersion_) refreshAll(storageClock_ > 2);
  }

 private:
  // ---- data

  void refreshAll(bool withStorage) {
    media::Repository* r = repo();
    if (!r) return;
    dataVersion_ = r->downloadsVersion();
    std::vector<DownloadEntry> all = r->downloadEntries();
    if (scoped_) {
      std::vector<DownloadEntry> mine;
      for (auto& e : all)
        if (e.item.seriesId == show_.id) mine.push_back(e);
      all = std::move(mine);
    }
    entries_ = all;
    if (withStorage && !scoped_) {
      storageClock_ = 0;
      storage_ = r->storage();
    }
    buildLines();
    sync();
  }

  void buildLines() {
    queue_.clear();
    done_.clear();
    std::map<std::string, Line> shows, seasons;
    for (auto& e : entries_) {
      if (active(e.state)) {
        Line l;
        l.key = "q/" + e.item.id;
        l.item = e.item;
        l.entries = {e};
        l.bytes = e.total;
        queue_.push_back(l);
        continue;
      }
      int64_t size = e.total + e.extra;
      if (e.item.kind == ItemKind::Episode && !scoped_) {
        Line& l = shows[e.item.seriesId];
        l.key = "s/" + e.item.seriesId;
        l.kind = Line::Kind::Show;
        l.item.id = e.item.seriesId;
        l.item.kind = ItemKind::Series;
        l.item.name = e.item.seriesName;
        l.item.thumb = e.item.thumb;
        l.item.backdrop = e.item.backdrop;
        l.item.primary = e.item.seriesPrimary;
        l.entries.push_back(e);
        l.bytes += size;
      } else if (e.item.kind == ItemKind::Episode) {
        Line& l = seasons[e.item.seasonId];
        l.key = "season/" + e.item.seasonId;
        l.kind = Line::Kind::Season;
        l.item.id = e.item.seasonId;
        l.item.kind = ItemKind::Season;
        l.item.name = e.item.seasonName.empty() ? "Season " + std::to_string(e.item.parentIndex) : e.item.seasonName;
        l.item.parentIndex = e.item.parentIndex;
        l.entries.push_back(e);
        l.bytes += size;
      } else {
        Line l;
        l.key = "i/" + e.item.id;
        l.item = e.item;
        l.entries = {e};
        l.bytes = size;
        done_.push_back(l);
      }
    }
    for (auto& [id, l] : shows) done_.push_back(l);
    if (scoped_) {
      // Seasons in order, each followed by its episodes.
      std::vector<Line> ss;
      for (auto& [id, l] : seasons) ss.push_back(l);
      std::sort(ss.begin(), ss.end(), [](auto& a, auto& b) { return a.item.parentIndex < b.item.parentIndex; });
      for (auto& s : ss) {
        std::sort(s.entries.begin(), s.entries.end(), [](auto& a, auto& b) { return a.item.index < b.item.index; });
        done_.push_back(s);
        for (auto& e : s.entries) {
          Line l;
          l.key = "i/" + e.item.id;
          l.item = e.item;
          l.entries = {e};
          l.bytes = e.total + e.extra;
          done_.push_back(l);
        }
      }
    } else {
      // What takes the most room first.
      std::stable_sort(done_.begin(), done_.end(), [](auto& a, auto& b) { return a.bytes > b.bytes; });
    }
  }

  std::string structureKey() const {
    std::string k;
    for (auto& l : queue_) k += l.key + ";";
    k += "|";
    for (auto& l : done_) k += l.key + ";";
    return k;
  }

  // ---- view

  void sync() {
    int64_t totalBytes = 0;
    allPaused_ = !queue_.empty();
    for (auto& l : queue_) {
      const DownloadEntry& e = l.entries[0];
      allPaused_ &= e.state == DownloadState::Paused || e.state == DownloadState::Failed;
    }
    for (auto& e : entries_) totalBytes += e.state == DownloadState::Done || e.state == DownloadState::Unavailable
                                               ? e.total + e.extra
                                               : 0;
    int stored = int(entries_.size() - queue_.size()), queued = int(queue_.size());
    count_->setText(join({stored ? std::to_string(stored) + " downloaded" : "",
                          queued ? std::to_string(queued) + " in queue" : "",
                          totalBytes > 0 ? bytesText(totalBytes) : ""}));
    if (background_) {
      int64_t since = b_.host().backgroundSince();
      int n = 0;
      if (since > 0)
        for (auto& e : entries_) n += e.state == DownloadState::Done && e.completed >= since ? 1 : 0;
      if (n > 0) backgroundShown_ = n;
      background_->setText(n == 1 ? "1 finished while matinee was closed"
                                  : std::to_string(n) + " finished while matinee was closed");
      background_->setVisible(n > 0);
    }

    if (!scoped_) {
      const media::Volume& v = storage_.current;
      location_->setIcon(v.removable ? Icon::Card : Icon::Download);
      location_->setLabel(v.label.empty() ? "Internal storage" : v.label);
      if (v.available && v.total > 0) {
        double other = double(v.total - v.free - storage_.used) / double(v.total);
        bar_->set(double(storage_.used) / double(v.total), std::max(0.0, other));
        storageText_->setText(join({bytesText(storage_.used) + " downloads", bytesText(v.free) + " free of " +
                                                                                 bytesText(v.total)}));
      } else {
        bar_->set(0, 0);
        storageText_->setText("The card is not in. Downloads on it are kept.");
      }
      pauseAll_->setVisible(!queue_.empty());
      pauseAll_->setIcon(allPaused_ ? Icon::Play : Icon::Pause);
      pauseAll_->setLabel(allPaused_ ? "Resume all" : "Pause all");
      int watched = 0;
      for (auto& e : entries_) watched += e.watched && e.state == DownloadState::Done ? 1 : 0;
      watchedCount_ = watched;
      removeWatched_->setVisible(watched > 0);
      bool confirming = confirms_[removeWatched_] > 0;
      removeWatched_->setLabel(confirming ? "Remove " + std::to_string(watched) + "?" : "Remove watched");
    }

    std::string key = structureKey();
    if (key != builtKey_) rebuild();
    builtKey_ = key;

    // Fill rows in place.
    for (auto* lines : {&queue_, &done_})
      for (auto& l : *lines) {
        auto it = rowNodes_.find(l.key);
        if (it == rowNodes_.end()) continue;
        fillRow(static_cast<EntryRow*>(it->second), l, lines == &queue_);
        if (auto b = pauseBtns_.find(l.key); b != pauseBtns_.end()) {
          DownloadState s = l.entries[0].state;
          bool resume = s == DownloadState::Paused || s == DownloadState::Failed;
          b->second->setIcon(resume ? Icon::Play : Icon::Pause);
        }
        if (auto b = removeBtns_.find(l.key); b != removeBtns_.end()) {
          bool confirming = confirms_[b->second] > 0;
          b->second->setLabel(confirming ? "Remove?" : "");
        }
      }
    empty_->setText(entries_.empty() ? (scoped_ ? "Nothing from this show is downloaded."
                                                : "Nothing downloaded yet. Use the download button on a movie or show.")
                                     : "");
    empty_->setVisible(entries_.empty());
  }

  void fillRow(EntryRow* row, const Line& l, bool queued) {
    media::Repository* r = repo();
    const DownloadEntry& e = l.entries[0];
    const media::Item& it = l.item;
    std::string title, detail, size;
    float progress = -1;
    bool dim = false;
    media::DownloadInfo badge;
    media::ImageRef art = it.thumb.valid() ? it.thumb : it.backdrop.valid() ? it.backdrop : it.primary;
    if (it.kind == ItemKind::Episode && !scoped_) art = it.thumb.valid() ? it.thumb : it.backdrop;
    if (it.kind == ItemKind::Episode && scoped_) art = it.primary.valid() ? it.primary : it.thumb;
    if (queued) {
      title = it.kind == ItemKind::Episode ? it.seriesName : it.name;
      std::string code = it.kind == ItemKind::Episode ? media::episodeCode(it) + "  " + it.name : "";
      float k = e.total > 0 ? float(double(e.done) / double(e.total)) : 0.f;
      std::string status;
      switch (e.state) {
        case DownloadState::Downloading:
          // Size unknown: only what has arrived.
          status = e.total > 0 ? join({std::to_string(int(k * 100)) + "%", bytesText(e.done) + " of " + bytesText(e.total),
                                       e.rate > 0 ? bytesText(int64_t(e.rate)) + "/s" : ""})
                               : join({bytesText(e.done), e.rate > 0 ? bytesText(int64_t(e.rate)) + "/s" : ""});
          break;
        case DownloadState::Queued: {
          status = e.error.empty() ? "Queued" : e.error + ", trying again";
          bool mounted = false;
          for (auto& v : storage_.volumes) mounted |= v.id == e.volumeId && v.available;
          if (!mounted && !storage_.volumes.empty()) status = "Waiting for the card";
          else if (r && !r->canDownload() && !media::isWebId(it.id)) status = "Waiting for the server";
          break;
        }
        case DownloadState::Paused:
          status = e.total > 0 ? "Paused  \xC2\xB7  " + std::to_string(int(k * 100)) + "%" : "Paused";
          break;
        case DownloadState::Failed: status = e.error.empty() ? "Failed" : e.error; break;
        default: break;
      }
      detail = join({code, status});
      progress = e.state == DownloadState::Downloading || e.done > 0 ? k : -1.f;
      dim = e.state != DownloadState::Downloading;
      if (e.state == DownloadState::Failed) badge.state = DownloadState::Failed;
      size = e.total > 0 ? bytesText(e.total) : "";
    } else if (l.kind == Line::Kind::Show) {
      title = it.name;
      std::map<std::string, int> seasons;
      int out = 0;
      for (auto& x : l.entries) {
        seasons[x.item.seasonId]++;
        out += x.state == DownloadState::Unavailable ? 1 : 0;
      }
      int n = int(l.entries.size());
      bool allOut = out == n;
      detail = join({std::to_string(n) + (n == 1 ? " episode" : " episodes"),
                     seasons.size() > 1 ? std::to_string(seasons.size()) + " seasons" : "",
                     allOut ? "Card not found" : out ? std::to_string(out) + " on the missing card" : ""});
      size = bytesText(l.bytes);
      dim = allOut;
      if (allOut) badge.state = DownloadState::Unavailable;
    } else if (l.kind == Line::Kind::Season) {
      title = it.name;
      int n = int(l.entries.size());
      detail = std::to_string(n) + (n == 1 ? " episode" : " episodes");
      size = bytesText(l.bytes);
      art = {};
      if (!l.entries.empty()) {
        const media::Item& first = l.entries[0].item;
        art = first.thumb.valid() ? first.thumb : first.backdrop;
      }
    } else {
      bool out = e.state == DownloadState::Unavailable;
      if (it.kind == ItemKind::Episode) {
        title = media::episodeCode(it) + "  " + it.name;
        detail = join({media::runtimeText(it.runtime), e.watched ? "Watched" : "", out ? "Card not found" : ""});
      } else if (media::isWebId(it.id)) {
        title = it.name;
        detail = join({it.channel, media::runtimeText(it.runtime), e.watched ? "Watched" : "",
                       out ? "Card not found" : ""});
      } else {
        title = it.name;
        detail = join({it.year ? std::to_string(it.year) : "", media::runtimeText(it.runtime),
                       e.watched ? "Watched" : "", out ? "Card not found" : ""});
      }
      size = bytesText(l.bytes);
      dim = out;
      if (out) badge.state = DownloadState::Unavailable;
    }
    row->set(title, detail, size, progress, dim, r ? r->image(art, 240) : media::ImageRequest{}, badge);
  }

  void rebuild() {
    std::string focusKey;
    Node* f = b_.focus().focused();
    for (auto& [k, n] : rowNodes_)
      for (Node* x = f; x; x = x->parent)
        if (x == n || x == n->parent) focusKey = k;
    for (auto& [k, n] : removeBtns_)
      if (n == f) focusKey = "rm/" + k;
    for (auto& [k, n] : pauseBtns_)
      if (n == f) focusKey = "pa/" + k;
    b_.focus().forgetWithin(list_);
    list_->clearChildren();
    rowNodes_.clear();
    removeBtns_.clear();
    pauseBtns_.clear();
    std::map<ActionButton*, float> keep;
    for (auto& [btn, t] : confirms_)
      if (btn == removeWatched_) keep[btn] = t;
    confirms_ = keep;

    if (!queue_.empty()) {
      heading(list_, "Queue");
      for (auto& l : queue_) addRow(l, true);
    }
    if (!done_.empty()) {
      if (!scoped_) heading(list_, "On this device");
      for (auto& l : done_) addRow(l, false);
    }
    page_->invalidateLayout();
    Node* target = nullptr;
    if (!focusKey.empty()) {
      if (focusKey.rfind("rm/", 0) == 0 && removeBtns_.count(focusKey.substr(3))) target = removeBtns_[focusKey.substr(3)];
      else if (focusKey.rfind("pa/", 0) == 0 && pauseBtns_.count(focusKey.substr(3))) target = pauseBtns_[focusKey.substr(3)];
      else if (rowNodes_.count(focusKey)) target = rowNodes_[focusKey];
    }
    if (target) b_.focus().setFocus(target);
  }

  void addRow(const Line& l, bool queued) {
    Node* line = list_->add<Node>();
    line->axis = Axis::Row;
    line->align = Align::Center;
    line->gap = 14;
    bool season = l.kind == Line::Kind::Season;
    float indent = scoped_ && !season && !queued ? 48.f : 0.f;
    line->padding = Insets{look::kSide - 16 + indent, season ? 22.f : 4.f, look::kSide, 4};
    auto* row = line->add<EntryRow>();
    row->revealTarget = true;
    rowNodes_[l.key] = row;
    media::Item item = l.item;
    Line::Kind kind = l.kind;
    row->onActivate = [this, item, kind] {
      if (kind == Line::Kind::Show) {
        b_.openDownloads(&item);
      } else if (kind == Line::Kind::Item && media::isWebId(item.id) && !media::isYoutubeId(item.id)) {
        b_.host().play(item, false);  // other sites have no page of their own
      } else if (kind == Line::Kind::Item) {
        b_.openItem(item);
      }
    };
    if (season) row->onActivate = nullptr;
    if (queued) {
      auto* pause = line->add<ActionButton>(Icon::Pause, "", ActionButton::Kind::Secondary);
      pause->onActivate = [this, item, l] {
        media::Repository* r = repo();
        if (!r) return;
        DownloadState s = l.entries[0].state;
        r->pauseDownload(item, !(s == DownloadState::Paused || s == DownloadState::Failed));
      };
      pauseBtns_[l.key] = pause;
    }
    auto* rm = line->add<ActionButton>(queued ? Icon::Close : Icon::Trash, "", ActionButton::Kind::Secondary);
    rm->onActivate = [this, rm, item, kind] {
      float& t = confirms_[rm];
      if (t > 0) {
        t = 0;
        media::Item target = item;
        if (kind == Line::Kind::Show) target.kind = ItemKind::Series;
        if (kind == Line::Kind::Season) target.kind = ItemKind::Season;
        if (auto* r = repo()) r->removeDownload(target);
      } else {
        t = kConfirmSeconds;
        dataVersion_ = 0;
      }
    };
    removeBtns_[l.key] = rm;
  }

  void removeWatchedPressed() {
    float& t = confirms_[removeWatched_];
    if (t > 0) {
      t = 0;
      if (auto* r = repo()) r->removeWatchedDownloads();
      b_.focus().setFocus(location_);
    } else if (watchedCount_ > 0) {
      t = kConfirmSeconds;
    }
    dataVersion_ = 0;
  }

  // ---- volume picker

  void openVolumes() {
    media::Repository* r = repo();
    if (!r) return;
    storage_ = r->storage();
    std::vector<std::string> opts, details;
    std::vector<std::string> ids;
    int sel = -1;
    for (auto& v : storage_.volumes) {
      opts.push_back(v.label);
      details.push_back(v.available ? bytesText(v.free) + " free of " + bytesText(v.total) : "Not found");
      ids.push_back(v.id);
      if (v.id == storage_.current.id) sel = int(ids.size()) - 1;
    }
    closePopup();
    auto* scrim = root_->add<Scrim>();
    scrim->width = 1920;
    scrim->height = 1080;
    scrim->axis = Axis::Stack;
    scrim->padding = Insets{std::min(location_->frame.x, 1920.f - 580), location_->frame.bottom() + 14, 0, 0};
    popup_ = scrim->add<Popup>("Download to", opts, sel, [this, ids](int i) {
      std::weak_ptr<bool> alive = alive_;
      b_.host().mainQueue().post([this, alive, ids, i] {
        if (alive.expired()) return;
        closePopup();
        if (auto* r = repo(); r && i >= 0 && i < int(ids.size())) r->setDownloadVolume(ids[i]);
        refreshAll(true);
      });
    }, details);
    scrim_ = scrim;
    root_->invalidateLayout();
    b_.focus().setFocus(popup_->selectedNode());
  }

  void closePopup() {
    if (!scrim_) return;
    b_.focus().forgetWithin(scrim_);
    root_->removeChild(scrim_);
    scrim_ = nullptr;
    popup_ = nullptr;
    if (location_) b_.focus().setFocus(location_);
  }

  media::Item show_;
  bool scoped_ = false;
  ScrollList* page_ = nullptr;
  Label *count_ = nullptr, *storageText_ = nullptr, *empty_ = nullptr;
  Label* background_ = nullptr;  // finished in the background
  int backgroundShown_ = 0;
  StorageBar* bar_ = nullptr;
  ActionButton *location_ = nullptr, *pauseAll_ = nullptr, *removeWatched_ = nullptr, *pasteUrl_ = nullptr;
  Node* list_ = nullptr;
  Node* scrim_ = nullptr;
  Popup* popup_ = nullptr;
  std::vector<DownloadEntry> entries_;
  std::vector<Line> queue_, done_;
  media::StorageInfo storage_;
  std::map<std::string, Node*> rowNodes_;
  std::map<std::string, ActionButton*> removeBtns_, pauseBtns_;
  std::map<ActionButton*, float> confirms_;
  std::string builtKey_;
  uint64_t dataVersion_ = 0;
  float storageClock_ = 0;
  bool allPaused_ = false;
  int watchedCount_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeDownloadsScreen(Browser& b, const media::Item* show) {
  return std::make_unique<DownloadsScreen>(b, show);
}

}  // namespace mt::browse
