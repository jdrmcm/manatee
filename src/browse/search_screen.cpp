// Search across every library and, with Seerr linked, everything Seerr can
// find: on-screen keyboard on the left, results on the right, updating as
// you type. Library results come first; titles not in the library carry
// their request state and open a page with Request.
#include "browse/cards.h"
#include "browse/screens.h"
#include "ui/collections.h"
#include "ui/keyboard.h"

namespace mt::browse {

using namespace ui;

namespace {

const Vec2 kPoster{180, 270};
constexpr int kColumns = 3;
constexpr float kDebounce = 0.3f;

class SearchScreen : public Screen {
 public:
  explicit SearchScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Row;
    root_->padding = Insets{look::kSide, 56, 0, 0};
    root_->gap = 56;

    Node* left = root_->add<Node>();
    left->axis = Axis::Column;
    left->gap = 30;
    left->width = 1080;
    auto* title = left->add<Label>("Search", look::kTitle, FontWeight::SemiBold);
    (void)title;
    field_ = left->add<TextField>("Titles, people, episodes");
    field_->width = 1072;
    field_->icon = Icon::Search;
    field_->onChange = [this](const std::string&) { pending_ = kDebounce; };
    kb_ = left->add<Keyboard>(Keyboard::Layout::Search, std::vector<std::string>{}, 72);
    kb_->onText = [this](const std::string& s) { field_->insert(s); };
    kb_->onErase = [this] { field_->erase(); };
    kb_->onClear = [this] { field_->setText(""); };
    kb_->onDone = [this] {
      if (Node* n = grid_->built(0); n && n->visible) b_.focus().setFocus(n);
    };

    Node* right = root_->add<Node>();
    right->axis = Axis::Column;
    right->gap = 6;
    right->grow = 1;
    status_ = right->add<Label>(hint(), look::kBody);
    status_->color = theme().textDim;
    status_->padding = Insets{8, 112, 0, 0};
    Vec2 cell = Card::sizeFor(Card::Style::Poster, kPoster);
    grid_ = right->add<VirtualList>(cell, 26.f, kColumns);
    grid_->width = kColumns * kPoster.x + (kColumns - 1) * 26 + 60;
    grid_->height = 1080 - 56 - 60;
    grid_->padding = Insets{24, 30, 36, 60};
    grid_->revealMargin = 30;
    grid_->create = [] { return std::make_unique<Card>(Card::Style::Poster, kPoster); };
    grid_->bind = [this](Node* n, int i) {
      auto* c = static_cast<Card*>(n);
      if (i >= int(results_.size())) return c->bindPlaceholder();
      c->bindItem(results_[i].item, repo());
      media::Item item = results_[i].item;
      using media::RequestStatus;
      if (!item.request.libraryId.empty() &&
          (item.request.status == RequestStatus::Available || item.request.status == RequestStatus::Partial)) {
        // In the library under another name: open the library's page.
        item.id = item.request.libraryId;
        item.request = {};
      }
      c->onActivate = [this, item] { b_.openItem(item); };
    };
    grid_->setVisible(false);
  }

  Node* initialFocus() override { return kb_->firstKey(); }
  bool wantsText() const override { return true; }
  void text(const std::string& s) override { field_->insert(s); }
  void erase() override { field_->erase(); }

  void update(float dt) override {
    if (pending_ > 0) {
      pending_ -= dt;
      if (pending_ <= 0) run();
    }
  }

 private:
  void run() {
    std::string q = field_->text();
    while (!q.empty() && q.back() == ' ') q.pop_back();
    if (q == lastQuery_) return;
    lastQuery_ = q;
    if (q.size() < 2) {
      results_.clear();
      grid_->setCount(0);
      grid_->setVisible(false);
      status_->setText(q.empty() ? hint() : "Keep typing.");
      status_->setVisible(true);
      return;
    }
    media::Repository* r = repo();
    if (!r) return;
    std::weak_ptr<bool> alive = alive_;
    r->search(q, [this, alive, q](const media::Result<std::vector<media::SearchResult>>& res) {
      if (alive.expired() || q != lastQuery_) return;
      if (!res.ok) {
        if (res.final && !res.cached && results_.empty()) {
          status_->setText("Can't reach the server");
          status_->setVisible(true);
        }
        return;
      }
      results_ = res.value;
      grid_->setCount(int(results_.size()));
      grid_->setVisible(!results_.empty());
      if (results_.empty()) status_->setText("No results for \xE2\x80\x9C" + q + "\xE2\x80\x9D");
      status_->setVisible(results_.empty());
      if (!grid_->focused) grid_->scroll.snap(0);
    });
  }

  std::string hint() {
    media::Repository* r = repo();
    return r && r->canRequest() ? "Type to search the library and Seerr." : "Type to search the library.";
  }

  TextField* field_ = nullptr;
  Keyboard* kb_ = nullptr;
  Label* status_ = nullptr;
  VirtualList* grid_ = nullptr;
  std::vector<media::SearchResult> results_;
  std::string lastQuery_;
  float pending_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeSearchScreen(Browser& b) { return std::make_unique<SearchScreen>(b); }

}  // namespace mt::browse
