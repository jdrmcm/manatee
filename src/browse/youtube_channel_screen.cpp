// A YouTube channel: its banner across the top, the picture, name,
// handle, subscribers and description, then its videos as a grid, newest
// first. Latest, Popular and Oldest switch the order (YouTube's own
// sorts); more videos load as the grid scrolls. Offline the grid holds
// the channel's downloads.
#include "browse/screens.h"
#include "browse/youtube_look.h"
#include "media/media_url.h"

namespace mt::browse {

using namespace ui;

namespace {

const Vec2 kImage{400, 225};
constexpr int kColumns = 4;
constexpr float kBannerH = 300;

// The banner fades into the page.
class BannerFade : public Node {
 public:
  void drawSelf(Painter& p) override {
    // Tide darkens the banner instead of frosting it.
    if (scrimsImages())
      p.rect(frame, 0, scrimColor().withAlpha(0.55f));
    else
      drawPageVeil(p, frame, 0.8f, 0.8f, true);
    drawPageVeil(p, {frame.x, frame.y + frame.h * 0.35f, frame.w, frame.h * 0.65f + 1}, 0, 1, true);
  }
};

class Avatar : public Image {
 public:
  void drawSelf(Painter& p) override {
    radius = frame.w * 0.5f;
    Image::drawSelf(p);
  }
};

class YoutubeChannelScreen : public Screen {
 public:
  YoutubeChannelScreen(Browser& b, media::Item channel) : Screen(b), channel_(std::move(channel)) {}

  void build() override {
    root_->axis = Axis::Stack;
    Node* top = root_->add<Node>();
    top->axis = Axis::Stack;
    top->width = 1920;
    top->height = kBannerH;
    banner_ = top->add<Image>();
    banner_->width = 1920;
    banner_->height = kBannerH;
    banner_->placeholder = {0, 0, 0, 0};
    auto* fade = top->add<BannerFade>();
    fade->width = 1920;
    fade->height = kBannerH;

    Node* content = root_->add<Node>();
    content->axis = Axis::Column;
    content->align = Align::Stretch;
    content->width = 1920;
    content->height = 1080;

    Node* head = content->add<Node>();
    head->axis = Axis::Row;
    head->align = Align::Center;
    head->gap = 32;
    head->padding = Insets{look::kSide, 96, look::kSide, 0};
    avatar_ = head->add<Avatar>();
    avatar_->width = avatar_->height = 132;
    avatar_->placeholder = Color::hex(0x2A2E35FF);
    Node* text = head->add<Node>();
    text->axis = Axis::Column;
    text->gap = 8;
    name_ = text->add<Label>("", look::kTitle, FontWeight::SemiBold);
    meta_ = text->add<Label>("", look::kMeta, FontWeight::Medium);
    meta_->color = Color::hex(0xC4CAD3FF);
    about_ = text->add<Label>("", look::kBody);
    about_->color = theme().textDim;
    about_->setWrap(1300, 1);

    bar_ = content->add<Node>();
    bar_->axis = Axis::Row;
    bar_->gap = 14;
    bar_->align = Align::Center;
    bar_->padding = Insets{look::kSide - 4, 26, look::kSide, 6};
    offlineNote_ = bar_->add<Label>("Downloaded videos from this channel", look::kMeta, FontWeight::Medium);
    offlineNote_->color = theme().textDim;
    offlineNote_->padding = Insets{8, 16, 0, 16};
    offlineNote_->setVisible(false);

    Vec2 cell = Card::sizeFor(Card::Style::Video, kImage);
    float gap = (1920 - 2 * look::kSide - kColumns * kImage.x) / (kColumns - 1);
    grid_ = content->add<VirtualList>(cell, gap, kColumns);
    grid_->width = 1920;
    grid_->grow = 1;
    grid_->padding = Insets{look::kSide, 22, look::kSide, 60};
    grid_->revealMargin = 30;
    grid_->margin = 1;
    grid_->create = [] {
      auto c = std::make_unique<Card>(Card::Style::Video, kImage);
      c->showChannel = false;
      return c;
    };
    grid_->bind = [this](Node* n, int i) {
      auto* c = static_cast<Card*>(n);
      if (i >= int(videos_.size())) return c->bindPlaceholder();
      media::Item it = videos_[i];
      c->bindItem(it, repo());
      c->onActivate = [this, it] { b_.openItem(it); };
    };
    grid_->onRange = [this](int, int last) {
      if (last >= int(videos_.size()) - kColumns * 2) loadMore();
    };
    empty_ = content->add<Label>("", look::kBody);
    empty_->color = theme().textDim;
    empty_->padding = Insets{look::kSide, 40, 0, 0};
    empty_->setVisible(false);

    showChannel(channel_);
    load();
  }

  Node* initialFocus() override {
    if (Node* n = grid_->built(std::max(0, grid_->focusedIndex())); n && n->visible) return n;
    for (auto* s : sortButtons_)
      if (s->visible) return s;
    return nullptr;
  }

  void refresh() override {
    if (auto* y = yt::youtube(repo())) {
      y->apply(videos_);
      grid_->rebindAll();
    }
  }

 private:
  void showChannel(const media::Item& c) {
    media::Repository* r = repo();
    name_->setText(c.name);
    std::string meta;
    for (const std::string& s : {c.tagline, c.views, c.published})
      if (!s.empty()) meta += (meta.empty() ? "" : "  \xC2\xB7  ") + s;
    meta_->setText(meta);
    meta_->setVisible(!meta.empty());
    std::string about = c.overview;
    for (char& ch : about)
      if (ch == '\n' || ch == '\r') ch = ' ';
    about_->setText(about);
    about_->setVisible(!about.empty());
    if (r && c.primary.valid()) avatar_->setRequest(r->image(c.primary, 320));
    if (r && c.backdrop.valid()) banner_->setRequest(r->image(c.backdrop, 1920));
  }

  void load() {
    auto* y = yt::youtube(repo());
    if (!y) return;
    online_ = y->online();
    offlineNote_->setVisible(!online_);
    std::weak_ptr<bool> alive = alive_;
    ++generation_;
    int gen = generation_;
    y->channel(channel_.channelId, [this, alive, gen](const media::Result<media::YtChannelPage>& res) {
      if (alive.expired() || gen != generation_) return;
      if (!res.ok) {
        if (res.final && !res.cached && videos_.empty()) {
          empty_->setText(res.error.empty() ? "Can't reach YouTube" : res.error);
          empty_->setVisible(true);
        }
        return;
      }
      const media::YtChannelPage& p = res.value;
      media::Item c = p.channel;
      if (c.name.empty()) c.name = channel_.name;
      if (!c.primary.valid()) c.primary = channel_.primary;
      if (c.channelId.empty()) c.channelId = channel_.channelId;
      if (c.id.empty()) c.id = channel_.id;
      channel_ = c;
      showChannel(channel_);
      if (res.final && online_)
        if (auto* yy = yt::youtube(repo())) yy->rememberChannel(channel_);
      if (sortGen_ == 0) {
        videos_ = p.videos;
        more_ = p.more;
        setSorts(p.sorts);
      }
      empty_->setText("No videos");
      empty_->setVisible(videos_.empty());
      grid_->setCount(int(videos_.size()));
      grid_->rebindAll();
    });
  }

  void setSorts(const std::vector<media::YtSort>& sorts) {
    if (!sortButtons_.empty() && sorts.size() == sorts_.size()) return;
    sorts_ = sorts;
    for (auto* b : sortButtons_) bar_->removeChild(b);
    sortButtons_.clear();
    for (size_t i = 0; i < sorts_.size(); ++i) {
      auto* btn = bar_->add<ActionButton>(Icon::None, sorts_[i].label, ActionButton::Kind::Choice);
      btn->setSelected(sorts_[i].selected);
      int idx = int(i);
      btn->onActivate = [this, idx] { pickSort(idx); };
      sortButtons_.push_back(btn);
    }
    bar_->invalidateLayout();
  }

  void pickSort(int idx) {
    auto* y = yt::youtube(repo());
    if (!y || idx < 0 || idx >= int(sorts_.size()) || sorts_[idx].selected || sorts_[idx].token.empty()) return;
    for (size_t i = 0; i < sorts_.size(); ++i) {
      sorts_[i].selected = int(i) == idx;
      sortButtons_[i]->setSelected(sorts_[i].selected);
    }
    ++sortGen_;
    int gen = sortGen_;
    loadingMore_ = true;
    std::weak_ptr<bool> alive = alive_;
    y->more("browse", sorts_[idx].token, &channel_, [this, alive, gen](const media::Result<media::YtFeed>& res) {
      if (alive.expired() || gen != sortGen_) return;
      loadingMore_ = false;
      if (!res.ok) return;
      videos_ = res.value.items;
      more_ = res.value.more;
      grid_->scroll.snap(0);
      grid_->setCount(int(videos_.size()));
      grid_->rebindAll();
    });
  }

  void loadMore() {
    auto* y = yt::youtube(repo());
    if (!y || more_.empty() || loadingMore_ || videos_.size() >= 600) return;
    loadingMore_ = true;
    int gen = sortGen_;
    std::weak_ptr<bool> alive = alive_;
    y->more("browse", more_, &channel_, [this, alive, gen](const media::Result<media::YtFeed>& res) {
      if (alive.expired() || gen != sortGen_) return;
      loadingMore_ = false;
      if (!res.ok) {
        more_.clear();
        return;
      }
      for (auto& it : res.value.items) {
        bool dup = false;
        for (auto& have : videos_) dup |= have.id == it.id;
        if (!dup) videos_.push_back(it);
      }
      more_ = res.value.more;
      grid_->setCount(int(videos_.size()));
    });
  }

  media::Item channel_;
  Image* banner_ = nullptr;
  Avatar* avatar_ = nullptr;
  Label *name_ = nullptr, *meta_ = nullptr, *about_ = nullptr, *empty_ = nullptr, *offlineNote_ = nullptr;
  Node* bar_ = nullptr;
  VirtualList* grid_ = nullptr;
  std::vector<media::YtSort> sorts_;
  std::vector<ActionButton*> sortButtons_;
  std::vector<media::Item> videos_;
  std::string more_;
  int generation_ = 0, sortGen_ = 0;
  bool online_ = false, loadingMore_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeYoutubeChannelScreen(Browser& b, const media::Item& channel) {
  media::Item c = channel;
  if (c.channelId.empty() && media::isYoutubeChannelId(c.id)) c.channelId = c.id.substr(4);
  return std::make_unique<YoutubeChannelScreen>(b, c);
}

}  // namespace mt::browse
