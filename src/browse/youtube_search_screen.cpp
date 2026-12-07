// YouTube search: the on-screen keyboard on the left, videos and channels
// on the right, updating as you type, more as the grid scrolls. Offline it
// searches the titles and channels of the downloads.
#include "browse/screens.h"
#include "browse/youtube_look.h"
#include "ui/keyboard.h"

namespace mt::browse {

using namespace ui;

namespace {

const Vec2 kImage{300, 169};
constexpr int kColumns = 2;
constexpr float kDebounce = 0.5f;  // a little longer than library search: each one asks YouTube

class YoutubeSearchScreen : public Screen {
 public:
  explicit YoutubeSearchScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Row;
    root_->padding = Insets{look::kSide, 56, 0, 0};
    root_->gap = 56;

    Node* left = root_->add<Node>();
    left->axis = Axis::Column;
    left->gap = 30;
    left->width = 1080;
    title_ = left->add<Label>("Search YouTube", look::kTitle, FontWeight::SemiBold);
    field_ = left->add<TextField>("Videos and channels");
    field_->width = 1072;
    field_->icon = Icon::Search;
    field_->onChange = [this](const std::string&) { pending_ = kDebounce; };
    kb_ = left->add<Keyboard>(Keyboard::Layout::Search, std::vector<std::string>{}, 72);
    kb_->onText = [this](const std::string& s) { field_->insert(s); };
    kb_->onErase = [this] { field_->erase(); };
    kb_->onClear = [this] { field_->setText(""); };
    kb_->onDone = [this] {
      pending_ = 0;
      run();
      if (Node* n = grid_->built(0); n && n->visible) b_.focus().setFocus(n);
    };

    Node* right = root_->add<Node>();
    right->axis = Axis::Column;
    right->gap = 6;
    right->grow = 1;
    status_ = right->add<Label>("", look::kBody);
    status_->color = theme().textDim;
    status_->padding = Insets{8, 112, 0, 0};
    status_->setWrap(600, 3);
    Vec2 cell = Card::sizeFor(Card::Style::Video, kImage);
    grid_ = right->add<VirtualList>(cell, 24.f, kColumns);
    grid_->width = kColumns * kImage.x + (kColumns - 1) * 24 + 60;
    grid_->height = 1080 - 56 - 60;
    grid_->padding = Insets{24, 30, 36, 60};
    grid_->revealMargin = 30;
    grid_->create = [] { return std::make_unique<Card>(Card::Style::Video, kImage); };
    grid_->bind = [this](Node* n, int i) {
      auto* c = static_cast<Card*>(n);
      if (i >= int(results_.size())) return c->bindPlaceholder();
      media::Item it = results_[i];
      c->bindItem(it, repo());
      c->onActivate = [this, it] { b_.openItem(it); };
    };
    grid_->onRange = [this](int, int last) {
      if (last >= int(results_.size()) - 4) loadMore();
    };
    grid_->setVisible(false);
    syncMode();
  }

  Node* initialFocus() override { return kb_->firstKey(); }
  bool wantsText() const override { return true; }
  void text(const std::string& s) override { field_->insert(s); }
  void erase() override { field_->erase(); }

  void refresh() override {
    if (auto* y = yt::youtube(repo())) {
      y->apply(results_);
      grid_->rebindAll();
    }
  }

  void update(float dt) override {
    if (pending_ > 0) {
      pending_ -= dt;
      if (pending_ <= 0) run();
    }
    if (auto* y = yt::youtube(repo()); y && y->online() != online_) {
      syncMode();
      lastQuery_.clear();
      pending_ = 0.01f;
    }
  }

 private:
  void syncMode() {
    auto* y = yt::youtube(repo());
    online_ = y && y->online();
    title_->setText(online_ ? "Search YouTube" : "Search downloads");
    if (results_.empty()) status_->setText(hint());
  }

  std::string hint() const {
    return online_ ? "Type to search YouTube." : "Offline: type to search downloaded videos by title or channel.";
  }

  void run() {
    std::string q = field_->text();
    while (!q.empty() && q.back() == ' ') q.pop_back();
    if (q == lastQuery_) return;
    lastQuery_ = q;
    more_.clear();
    if (q.size() < 2) {
      results_.clear();
      grid_->setCount(0);
      grid_->setVisible(false);
      status_->setText(q.empty() ? hint() : "Keep typing.");
      status_->setVisible(true);
      return;
    }
    auto* y = yt::youtube(repo());
    if (!y) return;
    ++generation_;
    int gen = generation_;
    std::weak_ptr<bool> alive = alive_;
    y->search(q, [this, alive, q, gen](const media::Result<media::YtFeed>& res) {
      if (alive.expired() || gen != generation_) return;
      if (!res.ok) {
        if (res.final && !res.cached && results_.empty()) {
          status_->setText(res.error.empty() ? "Can't reach YouTube" : res.error);
          status_->setVisible(true);
        }
        return;
      }
      results_ = res.value.items;
      more_ = res.value.more;
      loadingMore_ = false;
      grid_->setCount(int(results_.size()));
      grid_->rebindAll();
      grid_->setVisible(!results_.empty());
      if (results_.empty()) status_->setText("Nothing found for \xE2\x80\x9C" + q + "\xE2\x80\x9D");
      status_->setVisible(results_.empty());
      if (!grid_->focused) grid_->scroll.snap(0);
    });
  }

  void loadMore() {
    auto* y = yt::youtube(repo());
    if (!y || more_.empty() || loadingMore_ || results_.size() >= 300) return;
    loadingMore_ = true;
    int gen = generation_;
    std::weak_ptr<bool> alive = alive_;
    y->more("search", more_, nullptr, [this, alive, gen](const media::Result<media::YtFeed>& res) {
      if (alive.expired() || gen != generation_) return;
      loadingMore_ = false;
      if (!res.ok) {
        more_.clear();
        return;
      }
      for (auto& it : res.value.items) {
        bool dup = false;
        for (auto& have : results_) dup |= have.id == it.id;
        if (!dup) results_.push_back(it);
      }
      more_ = res.value.more;
      grid_->setCount(int(results_.size()));
    });
  }

  Label *title_ = nullptr, *status_ = nullptr;
  TextField* field_ = nullptr;
  Keyboard* kb_ = nullptr;
  VirtualList* grid_ = nullptr;
  std::vector<media::Item> results_;
  std::string lastQuery_, more_;
  float pending_ = 0;
  int generation_ = 0;
  bool online_ = false, loadingMore_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeYoutubeSearchScreen(Browser& b) { return std::make_unique<YoutubeSearchScreen>(b); }

}  // namespace mt::browse
