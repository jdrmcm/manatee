// The user's Seerr requests, newest first, as a poster grid. Each card shows
// the request state as a badge and in words under the title. The list
// refreshes while it is open, since requests move on by themselves.
#include <cmath>

#include "browse/cards.h"
#include "browse/screens.h"
#include "media/seerr_api.h"
#include "ui/collections.h"

namespace mt::browse {

using namespace ui;

namespace {

const Vec2 kPoster{190, 285};
constexpr int kColumns = 8;
constexpr float kRefresh = 15;

std::string stateText(const media::RequestInfo& r) {
  if (r.status == media::RequestStatus::Downloading && r.progress >= 0)
    return std::to_string(int(std::floor(r.progress * 100))) + "%";
  return media::seerr::statusWord(r.status);
}

class RequestsScreen : public Screen {
 public:
  explicit RequestsScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Column;
    root_->align = Align::Stretch;
    Node* head = root_->add<Node>();
    head->axis = Axis::Row;
    head->align = Align::Center;
    head->padding = Insets{look::kSide, 52, look::kSide, 0};
    head->gap = 24;
    head->add<Label>("Requests", look::kTitle, FontWeight::SemiBold);
    count_ = head->add<Label>("", look::kMeta, FontWeight::Medium);
    count_->color = theme().textDim;
    count_->padding = Insets{0, 10, 0, 0};

    Vec2 cell = Card::sizeFor(Card::Style::Poster, kPoster);
    float gap = (1920 - 2 * look::kSide - kColumns * kPoster.x) / (kColumns - 1);
    grid_ = root_->add<VirtualList>(cell, gap, kColumns);
    grid_->width = 1920;
    grid_->grow = 1;
    grid_->padding = Insets{look::kSide, 40, look::kSide, 60};
    grid_->revealMargin = 30;
    grid_->margin = 1;
    grid_->create = [] { return std::make_unique<Card>(Card::Style::Poster, kPoster); };
    grid_->bind = [this](Node* n, int i) {
      auto* c = static_cast<Card*>(n);
      if (i >= int(items_.size())) return c->bindPlaceholder();
      const media::Item& it = items_[i];
      c->bindItem(it, repo());
      c->setSubtitle(stateText(it.request));
      media::Item item = it;
      c->onActivate = [this, item] { open(item); };
    };
    status_ = root_->add<Label>("", look::kBody);
    status_->color = theme().textDim;
    status_->padding = Insets{look::kSide, 0, 0, 0};
    status_->setVisible(false);
    load();
  }

  Node* initialFocus() override {
    if (Node* n = grid_->built(std::max(0, grid_->focusedIndex())); n && n->visible) return n;
    return nullptr;
  }

  void refresh() override { load(); }
  void resumed() override { load(); }

  void update(float dt) override {
    since_ += dt;
    if (since_ > kRefresh && !loading_) load();
  }

 private:
  void load() {
    media::Repository* r = repo();
    if (!r) return;
    since_ = 0;
    loading_ = true;
    std::weak_ptr<bool> alive = alive_;
    r->requests([this, alive](const media::Result<std::vector<media::Item>>& res) {
      if (alive.expired()) return;
      if (res.final) loading_ = false;
      if (!res.ok) {
        if (res.final && items_.empty()) showStatus("Can't reach Seerr");
        return;
      }
      items_ = res.value;
      grid_->setCount(int(items_.size()));
      grid_->rebindAll();
      count_->setText(items_.empty() ? "" : std::to_string(items_.size()));
      if (items_.empty())
        showStatus("Nothing requested yet. Search for a title and press Request.");
      else
        status_->setVisible(false);
      grid_->setVisible(!items_.empty());
    });
  }

  void showStatus(const std::string& text) {
    status_->setText(text);
    status_->setVisible(true);
  }

  void open(const media::Item& it) {
    // In the library now: its library page, where it plays.
    if (!it.request.libraryId.empty() &&
        (it.request.status == media::RequestStatus::Available || it.request.status == media::RequestStatus::Partial)) {
      media::Item lib = it;
      lib.id = it.request.libraryId;
      lib.request = {};
      b_.openItem(lib);
      return;
    }
    b_.openItem(it);
  }

  Label *count_ = nullptr, *status_ = nullptr;
  VirtualList* grid_ = nullptr;
  std::vector<media::Item> items_;
  float since_ = 0;
  bool loading_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeRequestsScreen(Browser& b) { return std::make_unique<RequestsScreen>(b); }

}  // namespace mt::browse
