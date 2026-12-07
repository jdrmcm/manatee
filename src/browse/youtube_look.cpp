#include "browse/youtube_look.h"

#include <cstdio>

#include "gfx/texture_cache.h"
#include "media/media_url.h"

namespace mt::browse::yt {

using namespace ui;

void VideoBackdrop::show(Backdrop* b, const media::Repository* repo, const media::Item& it) {
  if (!repo) return;
  fellBack_ = false;
  media::ImageRef card = it.thumb.valid() ? it.thumb : it.primary;
  fallback_ = repo->image(card, 1920);
  main_ = {};
  if (it.backdrop.valid()) {
    main_ = repo->image(it.backdrop, 1920);
  } else if (std::string id = media::youtubeIdOf(it.id); !id.empty()) {
    media::ImageRef big{"web", media::ImageKind::Backdrop, "https://i.ytimg.com/vi/" + id + "/maxresdefault.jpg", 0};
    main_ = repo->image(big, 1920);
  }
  if (!main_.valid()) {
    main_ = fallback_;
    fellBack_ = true;
  }
  b->show(main_);
}

void VideoBackdrop::step(Backdrop* b) {
  if (fellBack_ || !main_.valid()) return;
  TextureCache* tc = TextureCache::instance();
  if (tc && tc->failed(main_)) {
    fellBack_ = true;
    b->show(fallback_);
  }
}

VideoRow makeVideoRow(Browser& b, Node* parent, const std::string& id, const std::string& title,
                      std::function<const std::vector<media::Item>*()> items, bool showChannel,
                      std::function<void()> seeAll) {
  VideoRow rv;
  rv.id = id;
  rv.box = parent->add<Node>();
  rv.box->revealTarget = true;
  rv.box->axis = Axis::Column;
  rv.box->align = Align::Stretch;
  rv.title = rv.box->add<Label>(title, look::kRowTitle, FontWeight::SemiBold);
  rv.title->padding = Insets{look::kSide, 0, 0, 0};
  Vec2 cell = Card::sizeFor(Card::Style::Video, kRowImage);
  auto* list = rv.box->add<VirtualList>(cell, 32.f);
  list->width = 1920;
  list->height = cell.y + 64;
  list->padding = Insets{look::kSide, 26, look::kSide, 38};
  list->revealMargin = look::kSide;
  rv.list = list;
  list->create = [showChannel]() -> std::unique_ptr<Node> {
    auto c = std::make_unique<Card>(Card::Style::Video, kRowImage);
    c->showChannel = showChannel;
    return c;
  };
  Browser* br = &b;
  list->bind = [br, items, seeAll](Node* n, int i) {
    auto* c = static_cast<Card*>(n);
    const std::vector<media::Item>* v = items();
    if (v && seeAll && i == int(v->size())) {
      c->bindMore("See all");
      c->onActivate = seeAll;
      return;
    }
    if (!v || i >= int(v->size())) return c->bindPlaceholder();
    media::Item it = (*v)[i];
    c->bindItem(it, br->host().repo());
    c->onActivate = [br, it] { br->openItem(it); };
  };
  return rv;
}

std::string clockText(double seconds) {
  int s = int(seconds + 0.5);
  char buf[32];
  if (s >= 3600)
    std::snprintf(buf, sizeof buf, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
  else
    std::snprintf(buf, sizeof buf, "%d:%02d", s / 60, s % 60);
  return buf;
}

std::string sizeText(int64_t b) {
  char buf[32];
  double gb = double(b) / 1e9;
  if (gb >= 1)
    std::snprintf(buf, sizeof buf, "%.1f GB", gb);
  else
    std::snprintf(buf, sizeof buf, "%.0f MB", b <= 0 ? 0.0 : std::max(1.0, double(b) / 1e6));
  return buf;
}

bool toolsMayHelp(const std::string& e) {
  return e.find("yt-dlp") != std::string::npos || e.find("Deno") != std::string::npos ||
         e.find("sign-in from this network") != std::string::npos || e.find("No stream") != std::string::npos ||
         e.find("open the stream") != std::string::npos;
}

media::YoutubeRepository* youtube(media::Repository* r) { return r ? r->youtube() : nullptr; }

}  // namespace mt::browse::yt
