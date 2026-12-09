// A signed-in YouTube list as a grid: one of the account's feeds (Home,
// Subscriptions, Watch Later, Playlists, History) or a playlist's page.
// More loads as the grid scrolls. Signed out or offline it says so; the
// YouTube tab hides the ways here then.
#include "browse/screens.h"
#include "browse/youtube_look.h"
#include "media/media_url.h"

namespace mt::browse {

using namespace ui;

namespace {

const Vec2 kImage{400, 225};
constexpr int kColumns = 4;
constexpr size_t kMaxItems = 500;

class YoutubeFeedScreen : public Screen {
 public:
  // A feed, or with `playlist` set, that playlist.
  YoutubeFeedScreen(Browser& b, media::YtFeedKind kind, media::Item playlist)
      : Screen(b), kind_(kind), playlist_(std::move(playlist)) {}

  void build() override {
    root_->axis = Axis::Column;
    root_->align = Align::Stretch;
    root_->width = 1920;
    root_->height = 1080;

    Node* head = root_->add<Node>();
    head->axis = Axis::Column;
    head->gap = 10;
    head->padding = Insets{look::kSide, 56, look::kSide, 0};
    title_ = head->add<Label>(isPlaylist() ? playlist_.name : media::feedTitle(kind_), look::kTitle,
                              FontWeight::SemiBold);
    title_->setWrap(1700, 1);
    meta_ = head->add<Label>("", look::kMeta, FontWeight::Medium);
    meta_->color = theme().textDim;
    meta_->setVisible(false);
    if (isPlaylist()) showMeta(playlist_);

    Vec2 cell = Card::sizeFor(Card::Style::Video, kImage);
    float gap = (1920 - 2 * look::kSide - kColumns * kImage.x) / (kColumns - 1);
    grid_ = root_->add<VirtualList>(cell, gap, kColumns);
    grid_->width = 1920;
    grid_->grow = 1;
    grid_->padding = Insets{look::kSide, 30, look::kSide, 60};
    grid_->revealMargin = 30;
    grid_->margin = 1;
    grid_->create = [] { return std::make_unique<Card>(Card::Style::Video, kImage); };
    grid_->bind = [this](Node* n, int i) {
      auto* c = static_cast<Card*>(n);
      if (i >= int(items_.size())) return c->bindPlaceholder();
      media::Item it = items_[i];
      c->bindItem(it, repo());
      c->onActivate = [this, it] { b_.openItem(it); };
    };
    grid_->onRange = [this](int, int last) {
      if (last >= int(items_.size()) - kColumns * 2) loadMore();
    };
    status_ = root_->add<Label>("", look::kBody);
    status_->color = theme().textDim;
    status_->padding = Insets{look::kSide, 40, 0, 0};
    status_->setWrap(1400, 2);
    status_->setVisible(false);
    load();
  }

  Node* initialFocus() override {
    if (Node* n = grid_->built(std::max(0, grid_->focusedIndex())); n && n->visible) return n;
    return nullptr;
  }

  void refresh() override {
    if (auto* y = yt::youtube(repo())) {
      y->apply(items_);
      grid_->rebindAll();
    }
  }

 private:
  bool isPlaylist() const { return !playlist_.id.empty(); }

  void showMeta(const media::Item& p) {
    std::string m;
    for (const std::string& s : {p.channel, p.views})
      if (!s.empty()) m += (m.empty() ? "" : "  \xC2\xB7  ") + s;
    meta_->setText(m);
    meta_->setVisible(!m.empty());
  }

  void showStatus(const std::string& s) {
    status_->setText(s);
    status_->setVisible(!s.empty());
    // With nothing to show the grid steps aside, so the line sits under
    // the title rather than at the foot of the page.
    grid_->setVisible(!items_.empty());
  }

  void apply(std::vector<media::Item> items, const std::string& more) {
    items_ = std::move(items);
    more_ = more;
    loadingMore_ = false;
    grid_->setCount(int(items_.size()));
    grid_->rebindAll();
    showStatus(items_.empty() ? (isPlaylist() ? "This playlist is empty." : "Nothing here yet.") : "");
    if (!placedFocus_ && !items_.empty()) {
      placedFocus_ = true;
      if (Node* n = grid_->built(0)) b_.focus().setFocus(n);
    }
  }

  void load() {
    auto* y = yt::youtube(repo());
    if (!y || !y->online() || !y->signedIn()) {
      showStatus(!y || !y->online() ? "Offline. Your YouTube lists show when online."
                                    : "Sign in to YouTube to see your lists.");
      return;
    }
    std::weak_ptr<bool> alive = alive_;
    auto failed = [this](const std::string& error) {
      if (items_.empty()) showStatus(error.empty() ? "Can't reach YouTube" : error);
    };
    if (isPlaylist()) {
      y->playlist(playlist_.id.substr(4),
                  [this, alive, failed](const media::Result<media::YtPlaylistPage>& r) {
                    if (alive.expired()) return;
                    if (!r.ok) {
                      if (r.final && !r.cached) failed(r.error);
                      return;
                    }
                    media::Item p = r.value.playlist;
                    if (!p.name.empty()) title_->setText(p.name);
                    if (p.channel.empty()) p.channel = playlist_.channel;
                    showMeta(p);
                    apply(r.value.videos, r.value.more);
                  });
      return;
    }
    y->feed(kind_, [this, alive, failed](const media::Result<media::YtFeed>& r) {
      if (alive.expired()) return;
      if (!r.ok) {
        if (r.final && !r.cached) failed(r.error);
        return;
      }
      apply(r.value.items, r.value.more);
    });
  }

  void loadMore() {
    auto* y = yt::youtube(repo());
    if (!y || more_.empty() || loadingMore_ || items_.size() >= kMaxItems) return;
    loadingMore_ = true;
    std::weak_ptr<bool> alive = alive_;
    bool lists = !isPlaylist() && kind_ == media::YtFeedKind::Playlists;
    y->feedMore(more_, [this, alive, lists](const media::Result<media::YtFeed>& r) {
      if (alive.expired()) return;
      loadingMore_ = false;
      if (!r.ok) {
        more_.clear();
        return;
      }
      for (auto& it : r.value.items) {
        if (lists ? it.kind != media::ItemKind::Playlist : it.kind != media::ItemKind::Video) continue;
        bool dup = false;
        for (auto& have : items_) dup |= have.id == it.id;
        if (!dup) items_.push_back(it);
      }
      more_ = r.value.more;
      grid_->setCount(int(items_.size()));
    });
  }

  media::YtFeedKind kind_;
  media::Item playlist_;
  Label *title_ = nullptr, *meta_ = nullptr, *status_ = nullptr;
  VirtualList* grid_ = nullptr;
  std::vector<media::Item> items_;
  std::string more_;
  bool loadingMore_ = false, placedFocus_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeYoutubeFeedScreen(Browser& b, media::YtFeedKind kind) {
  return std::make_unique<YoutubeFeedScreen>(b, kind, media::Item{});
}

std::unique_ptr<Screen> makeYoutubePlaylistScreen(Browser& b, const media::Item& playlist) {
  return std::make_unique<YoutubeFeedScreen>(b, media::YtFeedKind::Playlists, playlist);
}

}  // namespace mt::browse
