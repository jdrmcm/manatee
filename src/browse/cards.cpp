#include "browse/cards.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>

#include "browse/browser.h"
#include "media/item_facts.h"
#include "ui/text.h"

namespace mt::browse {

using namespace ui;
using media::ItemKind;

namespace {

constexpr float kTextGap = 14;
constexpr float kTitlePx = 23, kSubPx = 20;

ShapedText oneLine(FontSystem& fonts, const std::string& s, int px, FontWeight w, float maxW) {
  TextLayout tl = layoutText(fonts, s, px, w, maxW, 1);
  return tl.lines.empty() ? ShapedText{} : tl.lines[0];
}

}  // namespace

Card::Card(Style style, Vec2 imageSize, float cellWidth)
    : style_(style), imageSize_(imageSize), cellWidth_(std::max(cellWidth, imageSize.x)) {
  focusable = true;
  Vec2 s = sizeFor(style, imageSize);
  width = cellWidth_;
  height = s.y;
}

Vec2 Card::sizeFor(Style style, Vec2 img) {
  float text = style == Style::More ? 0 : kTextGap + kTitlePx * 1.3f + kSubPx * 1.3f;
  if (style == Style::Video) text += kTitlePx * 1.3f + kSubPx * 1.3f;  // a second title line, views and age
  return {img.x, std::ceil(img.y + text)};
}

void Card::setTexts(std::string title, std::string subtitle) {
  if (title == title_ && subtitle == subtitle_ && shaped_) return;
  title_ = std::move(title);
  subtitle_ = std::move(subtitle);
  shaped_ = false;
  invalidate();
}

void Card::bindItem(const media::Item& it, const media::Repository* repo) {
  if (it.id != item_.id || repo != repo_) {
    dlVersion_ = 0;
    dl_ = {};
    requestChecked_ = false;
  }
  repo_ = repo;
  item_ = it;
  more_ = false;
  hasItem_ = true;
  placeholder_ = false;
  enabled = true;
  media::ImageRef ref;
  std::string title = it.name, sub;
  length_.clear();
  lengthShaped_ = {};
  std::string extra;
  if (style_ == Style::Video) {
    // The channel, then "1.2M views · 3 years ago"; a channel: its
    // subscribers.
    auto add = [&](const std::string& part) {
      if (part.empty()) return;
      extra += (extra.empty() ? "" : "  \xC2\xB7  ") + part;
    };
    if (it.kind == ItemKind::Channel) {
      ref = it.primary;
      sub = it.views;
    } else {
      ref = it.thumb.valid() ? it.thumb : it.backdrop.valid() ? it.backdrop : it.primary;
      add(it.views);
      add(it.published);
      if (showChannel) sub = it.channel;
      else sub.swap(extra);
      if (it.runtime > 0) {
        int t = int(it.runtime + 0.5);
        char buf[32];
        if (t >= 3600)
          std::snprintf(buf, sizeof buf, "%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
        else
          std::snprintf(buf, sizeof buf, "%d:%02d", t / 60, t % 60);
        length_ = buf;
      } else if (it.published == "Live") {
        length_ = "LIVE";
      }
    }
  } else if (style_ == Style::Poster) {
    ref = it.primary;
    if (it.kind == ItemKind::Episode) {
      ref = it.seriesPrimary.valid() ? it.seriesPrimary : it.primary;
      title = it.seriesName.empty() ? it.name : it.seriesName;
      sub = media::episodeCode(it);
    } else if (it.kind == ItemKind::Series) {
      sub = it.year ? std::to_string(it.year) : "";
      if (it.status == "Continuing" && it.year) sub += " \xE2\x80\x93";  // en dash: still running
    } else {
      sub = it.year ? std::to_string(it.year) : "";
    }
    // Person pages: their part in it after the year.
    if (!it.details.credit.empty()) sub += (sub.empty() ? "" : "  \xC2\xB7  ") + it.details.credit;
    // No poster: crop the landscape art rather than show a blank card.
    if (!ref.valid()) ref = it.thumb.valid() ? it.thumb : it.backdrop;
  } else {
    if (it.kind == ItemKind::Episode) {
      // Rows show the show's landscape art; episode stills may be blurred
      // by the server to avoid spoilers.
      ref = it.thumb.valid() ? it.thumb : it.backdrop.valid() ? it.backdrop : it.primary;
      title = it.seriesName.empty() ? it.name : it.seriesName;
      std::string code = media::episodeCode(it);
      // Skip placeholder names like "Episode 3" that repeat the code.
      bool generic = it.name.rfind("Episode ", 0) == 0 || it.name.rfind("Season ", 0) == 0;
      sub = code.empty() ? it.name : generic ? code : code + "  \xC2\xB7  " + it.name;
    } else {
      ref = it.thumb.valid() ? it.thumb : it.backdrop.valid() ? it.backdrop : it.primary;
      if (it.user.inProgress() && it.runtime > 0) {
        int left = int((it.runtime - it.user.position) / 60 + 0.5);
        sub = left > 0 ? std::to_string(left) + " min left" : "";
      } else {
        sub = it.year ? std::to_string(it.year) : "";
      }
    }
  }
  float scale = 1.1f;  // focus growth
  image_.set(repo ? repo->image(ref, look::bucketWidth(imageSize_.x * scale)) : media::ImageRequest{});
  fallbackText_ = ref.valid() ? "" : title;
  fallbackShaped_ = {};
  if (extra != extra_) {
    extra_ = extra;
    shaped_ = false;
  }
  setTexts(title, sub);
  invalidate();
}

void Card::bindPerson(const media::Person& p, const media::Repository* repo) {
  extra_.clear();
  length_.clear();
  repo_ = nullptr;
  dl_ = {};
  hasItem_ = false;
  more_ = false;
  placeholder_ = false;
  enabled = true;
  item_ = {};
  image_.set(repo ? repo->image(p.image, look::bucketWidth(imageSize_.x * 1.1f)) : media::ImageRequest{});
  fallbackText_.clear();
  std::string initials;
  for (size_t i = 0; i < p.name.size(); ++i)
    if ((i == 0 || p.name[i - 1] == ' ') && p.name[i] != ' ' && initials.size() < 2) initials += p.name[i];
  if (!p.image.valid()) fallbackText_ = initials;
  fallbackShaped_ = {};
  setTexts(p.name, p.role);
}

void Card::bindPlaceholder() {
  extra_.clear();
  length_.clear();
  repo_ = nullptr;
  dl_ = {};
  hasItem_ = false;
  more_ = false;
  placeholder_ = true;
  item_ = {};
  image_.set({});
  fallbackText_.clear();
  setTexts("", "");
}

void Card::bindMore(const std::string& label) {
  extra_.clear();
  length_.clear();
  repo_ = nullptr;
  dl_ = {};
  hasItem_ = false;
  placeholder_ = false;
  more_ = true;
  item_ = {};
  image_.set({});
  fallbackText_ = label;
  fallbackShaped_ = {};
  setTexts("", "");
}

void Card::bindEpisode(const media::Item& it, const media::Repository* repo) {
  bindItem(it, repo);
  media::ImageRef ref = it.primary.valid() ? it.primary : it.thumb;
  image_.set(repo ? repo->image(ref, look::bucketWidth(imageSize_.x * 1.1f)) : media::ImageRequest{});
  std::string title = it.index >= 0 ? std::to_string(it.index) + ". " + it.name : it.name;
  std::string sub = media::runtimeText(it.runtime);
  if (it.user.inProgress() && it.runtime > 0) {
    int left = int((it.runtime - it.user.position) / 60 + 0.5);
    if (left > 0) sub = std::to_string(left) + " min left";
  }
  setTexts(title, sub);
}

void Card::bindChapter(const media::Item& it, int chapter, const media::Repository* repo) {
  bindPlaceholder();
  placeholder_ = false;
  if (chapter < 0 || chapter >= int(it.details.chapters.size())) return;
  const media::Chapter& c = it.details.chapters[chapter];
  image_.set(repo ? repo->image(c.image, look::bucketWidth(imageSize_.x * 1.1f)) : media::ImageRequest{});
  int t = int(c.start + 0.5);
  char buf[32];
  if (t >= 3600)
    std::snprintf(buf, sizeof buf, "%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
  else
    std::snprintf(buf, sizeof buf, "%d:%02d", t / 60, t % 60);
  std::string name = c.name.empty() ? "Chapter " + std::to_string(chapter + 1) : c.name;
  fallbackText_ = c.image.valid() ? "" : name;
  fallbackShaped_ = {};
  setTexts(name, buf);
}

void Card::bindExtra(const media::Item& it, const media::Repository* repo) {
  bindItem(it, repo);
  media::ImageRef ref = it.primary.valid() ? it.primary : it.thumb.valid() ? it.thumb : it.backdrop;
  image_.set(repo ? repo->image(ref, look::bucketWidth(imageSize_.x * 1.1f)) : media::ImageRequest{});
  std::string sub = media::extraTypeName(it.details.extraType);
  if (std::string len = media::runtimeText(it.runtime); !len.empty()) sub += "  \xC2\xB7  " + len;
  setTexts(it.name, sub);
}

Vec2 Card::measureContent(FontSystem&) { return {cellWidth_, sizeFor(style_, imageSize_).y}; }

bool Card::animateSelf(float dt) {
  bool redraw = false;
  if (repo_ && hasItem_ && repo_->downloadsVersion() != dlVersion_) {
    dlVersion_ = repo_->downloadsVersion();
    media::DownloadInfo d = repo_->downloadInfo(item_);
    if (d.state != dl_.state || std::fabs(d.progress - dl_.progress) > 0.004f) redraw = true;
    dl_ = d;
  }
  if (repo_ && hasItem_ && !requestChecked_ && item_.request.status == media::RequestStatus::Approved &&
      media::isRequestItem(item_)) {
    requestChecked_ = true;
    std::weak_ptr<bool> alive = alive_;
    std::string id = item_.id;
    const_cast<media::Repository*>(repo_)->item(id, [this, alive, id](const media::Result<media::Item>& r) {
      if (alive.expired() || !r.ok || !hasItem_ || item_.id != id) return;
      if (r.value.request.status != item_.request.status) {
        item_.request = r.value.request;
        invalidate();
      }
    });
  }
  bool fading = image_.step(redraw);
  if (redraw) invalidate();
  return fading;
}

void Card::drawSelf(Painter& p) {
  const Theme& th = theme();
  // Hover and shown focus lift the card alike; focus adds a ring.
  Look k = lookOf(*this);
  float f = k.focus, lift = k.lift;
  float grow = 1.0f + (th.liftCard - 1.0f) * lift - th.pressDip * k.press;
  bool channel = style_ == Style::Video && hasItem_ && item_.kind == ItemKind::Channel;
  bool round = style_ == Style::Person || channel;
  Rect base{frame.x + (frame.w - imageSize_.x) * 0.5f, frame.y, imageSize_.x, imageSize_.y};
  if (channel) {
    // A round picture in the middle of the video's place.
    float d = std::round(imageSize_.y * 0.92f);
    base = {base.center().x - d * 0.5f, base.y + (imageSize_.y - d) * 0.5f, d, d};
  }
  Vec2 c = base.center();
  Rect r{c.x - base.w * 0.5f * grow, c.y - base.h * 0.5f * grow, base.w * grow, base.h * grow};
  float radius = round ? r.w * 0.5f : th.radiusCard * grow;

  drawCardUnder(p, r, radius, k, frame);
  if (image_.alpha < 1) p.rect(r, radius, placeholder_ && ui::style() == ui::StyleId::Current ? Color::hex(0x16181CFF) : th.placeholder);
  bool more = style_ == Style::More || more_;
  if (more) drawIcon(p, Icon::Grid, {c.x, c.y - 22}, 40, mix(th.textDim, th.text, lift));
  if (!fallbackText_.empty() && image_.alpha < 1) {
    if (fallbackShaped_.glyphs.empty()) {
      int px = style_ == Style::Person ? 44 : style_ == Style::More ? 26 : 26;
      fallbackShaped_ = oneLine(p.fonts(), fallbackText_, px, FontWeight::SemiBold, r.w - 32);
    }
    float y = more ? c.y + 38 : c.y + 10;
    p.text(fallbackShaped_, {std::round(c.x - fallbackShaped_.width * 0.5f), std::round(y)},
           more ? mix(th.textDim, th.text, lift) : th.textDim);
  }
  image_.draw(p, r, radius, Color{1, 1, 1, 1});
  // A soft light across the top of a lifted card, and the press flash.
  drawCardOver(p, r, radius, k);

  // Watched state.
  if (hasItem_) {
    const media::UserState& u = item_.user;
    float s = grow;
    if (u.played) {
      Vec2 bc{r.right() - 24 * s, r.y + 24 * s};
      p.shadow({bc.x - 15 * s, bc.y - 15 * s, 30 * s, 30 * s}, 15 * s, 10, Color::hex(0x00000080));
      p.circle(bc, 17 * s, th.accent);
      drawIcon(p, Icon::Check, bc, 22 * s, th.textOnAccent);
    } else if ((item_.kind == ItemKind::Series || item_.kind == ItemKind::Season) && u.unplayedCount > 0) {
      std::string n = u.unplayedCount > 99 ? "99+" : std::to_string(u.unplayedCount);
      ShapedText t = p.fonts().shape(n, 20, FontWeight::SemiBold);
      float w = std::max(34.f, t.width + 20) * s, hh = 34 * s;
      Rect b{r.right() - 10 * s - w, r.y + 10 * s, w, hh};
      p.shadow(b, hh * 0.5f, 10, Color::hex(0x00000080));
      p.rect(b, hh * 0.5f, th.accent);
      p.text(t, {std::round(b.center().x - t.width * 0.5f), std::round(b.center().y + 7)}, th.textOnAccent);
    }
    double frac = u.playedPercent > 0 ? u.playedPercent / 100.0
                  : (item_.runtime > 0 ? u.position / item_.runtime : 0);
    if (u.inProgress() && frac > 0.005) {
      Rect bar{r.x + 14 * s, r.bottom() - 18 * s, r.w - 28 * s, 6 * s};
      p.rect(bar.inset(-2), 5 * s, Color::hex(0x000000A0));
      p.rect(bar, 3 * s, Color::hex(0xFFFFFF40));
      p.rect({bar.x, bar.y, std::max(bar.h, bar.w * float(std::min(frac, 1.0))), bar.h}, 3 * s, th.accent);
    }
  }
  if (hasItem_ && dl_.state != media::DownloadState::None)
    drawDownloadBadge(p, {r.x + 24 * grow, r.y + 24 * grow}, 17 * grow, dl_);
  // A video's length, bottom right on the picture (above the progress bar).
  if (!length_.empty() && !channel) {
    if (lengthShaped_.glyphs.empty()) lengthShaped_ = p.fonts().shape(length_, 19, FontWeight::SemiBold);
    float s = grow, padX = 9 * s, bh = 28 * s;
    bool started = item_.user.inProgress() && item_.runtime > 0;
    float bottom = r.bottom() - (started ? 30 : 10) * s;
    Rect b{r.right() - 10 * s - lengthShaped_.width * s - 2 * padX, bottom - bh, lengthShaped_.width * s + 2 * padX, bh};
    p.rect(b, 7 * s, Color::hex(0x000000C8));
    p.text(lengthShaped_, {std::round(b.x + padX), std::round(b.center().y + 7 * s)}, Color::hex(0xF2F4F7FF));
  }
  // Request state where library items show watched state; titles from the
  // request service have none.
  if (hasItem_ && item_.request.status != media::RequestStatus::None && !item_.user.played)
    drawRequestBadge(p, {r.right() - 24 * grow, r.y + 24 * grow}, 17 * grow, item_.request);
  else if (hasItem_ && markRequestable && media::isRequestItem(item_) && !item_.request.stale) {
    // Not asked for yet: a plus says Request is one press away.
    Vec2 bc{r.right() - 24 * grow, r.y + 24 * grow};
    float br = 17 * grow;
    p.shadow({bc.x - br * 0.9f, bc.y - br * 0.9f, br * 1.8f, br * 1.8f}, br * 0.9f, 10, Color::hex(0x00000080));
    p.circle(bc, br, Color::hex(0x101215E0));
    drawIcon(p, Icon::Plus, bc, br * 1.0f, Color::hex(0xF2F4F7FF));
  }
  // The episode whose page this is: an accent ring, under focus.
  if (marked_ && f < 0.999f) p.stroke(r.inset(-5 * grow), radius + 5 * grow, 3.5f, th.accent.withAlpha(1 - f));
  drawFocusRing(p, r, radius, f);

  // Title and subtitle.
  if (!title_.empty() || !subtitle_.empty()) {
    bool video = style_ == Style::Video;
    if (!shaped_) {
      titleLines_.clear();
      if (video) {
        titleLines_ = layoutText(p.fonts(), title_, int(kTitlePx), FontWeight::Medium, cellWidth_, 2).lines;
      } else {
        titleShaped_ = oneLine(p.fonts(), title_, int(kTitlePx), FontWeight::Medium, cellWidth_);
      }
      subtitleShaped_ = oneLine(p.fonts(), subtitle_, int(kSubPx), FontWeight::Regular, cellWidth_);
      extraShaped_ = oneLine(p.fonts(), extra_, int(kSubPx), FontWeight::Regular, cellWidth_);
      shaped_ = true;
    }
    // Video cards keep their text under the 16:9 place, also for channels.
    float imageBottom = video ? frame.y + imageSize_.y : base.bottom();
    float ty = imageBottom + kTextGap + 6 * lift;
    float cx = round ? base.center().x : base.x;
    auto at = [&](const ShapedText& t, float y) {
      float x = round ? cx - t.width * 0.5f : cx;
      return Vec2{std::round(x), std::round(y)};
    };
    Color titleCol = mix(th.textCard, th.text, lift);
    float y = ty + kTitlePx;
    if (video) {
      for (auto& line : titleLines_) {
        p.text(line, at(line, y), titleCol);
        y += kTitlePx * 1.3f;
      }
      if (titleLines_.empty()) y += kTitlePx * 1.3f;
      y += kSubPx - kTitlePx;
    } else {
      p.text(titleShaped_, at(titleShaped_, y), titleCol);
      y += kTitlePx * 1.3f + kSubPx - kTitlePx;
    }
    p.text(subtitleShaped_, at(subtitleShaped_, y), video && !extra_.empty() ? Color::hex(0xB9C0CAFF) : th.textDim);
    if (video && !extra_.empty()) p.text(extraShaped_, at(extraShaped_, y + kSubPx * 1.3f), th.textDim);
  }
}

void drawRequestBadge(Painter& p, Vec2 c, float r, const media::RequestInfo& info) {
  using media::RequestStatus;
  const Theme& th = theme();
  Color white = Color::hex(0xF2F4F7FF);
  if (info.stale) p.pushOpacity(0.45f);
  p.shadow({c.x - r * 0.9f, c.y - r * 0.9f, r * 1.8f, r * 1.8f}, r * 0.9f, 10, Color::hex(0x00000080));
  p.circle(c, r, Color::hex(0x101215E0));
  float ring = r * 0.74f, w = r * 0.13f;
  switch (info.status) {
    case RequestStatus::None: break;
    case RequestStatus::Pending: drawIcon(p, Icon::Clock, c, r * 1.05f, th.textDim); break;
    case RequestStatus::Approved: drawIcon(p, Icon::Clock, c, r * 1.05f, th.accent); break;
    case RequestStatus::Downloading: {
      float k = clampf(info.progress, 0, 1);
      p.arc(c, ring, w, 0, kPi, white.withAlpha(0.22f));
      if (k > 0.004f) p.arc(c, ring, w, -kPi * 0.5f + k * kPi, k * kPi, th.accent);
      drawIcon(p, Icon::Download, c, r * 0.8f, white);
      break;
    }
    case RequestStatus::Partial:
      p.arc(c, ring, w, 0, kPi, white.withAlpha(0.22f));
      p.arc(c, ring, w, 0, kPi * 0.5f, th.accent);  // the right half
      drawIcon(p, Icon::Play, {c.x + r * 0.06f, c.y}, r * 0.72f, white);
      break;
    case RequestStatus::Available: drawIcon(p, Icon::Play, {c.x + r * 0.08f, c.y}, r * 0.95f, th.accent); break;
    case RequestStatus::Declined: drawIcon(p, Icon::Close, c, r * 0.9f, th.textDim); break;
    case RequestStatus::Failed: drawIcon(p, Icon::Warning, c, r * 1.05f, th.accent); break;
  }
  if (info.stale) p.popOpacity();
}

void drawDownloadBadge(Painter& p, Vec2 c, float r, const media::DownloadInfo& d) {
  using media::DownloadState;
  const Theme& th = theme();
  Color white = Color::hex(0xF2F4F7FF);
  p.shadow({c.x - r * 0.9f, c.y - r * 0.9f, r * 1.8f, r * 1.8f}, r * 0.9f, 10, Color::hex(0x00000080));
  p.circle(c, r, Color::hex(0x101215E0));
  float ring = r * 0.74f, w = r * 0.13f, k = clampf(d.progress, 0, 1);
  switch (d.state) {
    case DownloadState::None: break;
    case DownloadState::Done: drawIcon(p, Icon::Download, c, r * 1.15f, white); break;
    case DownloadState::Downloading:
    case DownloadState::Queued:
    case DownloadState::Paused: {
      bool active = d.state == DownloadState::Downloading;
      p.arc(c, ring, w, 0, kPi, white.withAlpha(0.22f));
      if (k > 0.004f) p.arc(c, ring, w, -kPi * 0.5f + k * kPi, k * kPi, active ? th.accent : th.accentDim);
      drawIcon(p, d.state == DownloadState::Paused ? Icon::Pause : Icon::Download, c, r * 0.8f,
               active ? white : th.textDim);
      break;
    }
    case DownloadState::Failed: drawIcon(p, Icon::Warning, c, r * 1.05f, th.accent); break;
    case DownloadState::Unavailable: drawIcon(p, Icon::Card, c, r * 0.95f, th.textDim); break;
  }
}

}  // namespace mt::browse

namespace mt::browse {

// ---------------------------------------------------------------- Backdrop

Backdrop::Backdrop() {
  width = 1920;
  height = 1080;
}

void Backdrop::show(const media::ImageRequest& r) {
  if (r.key == cur_.req.key) return;
  prev_ = cur_;
  cur_ = {};
  cur_.set(r);
  fade_.start(0, 1, 0.6f);
  invalidate();
}

void Backdrop::setDim(float d) {
  if (std::fabs(d - dim_) < 0.002f) return;
  dim_ = d;
  invalidate();
}

bool Backdrop::animateSelf(float dt) {
  bool redraw = false;
  bool moving = cur_.step(redraw);
  prev_.step(redraw);
  if (fade_.step(dt)) moving = redraw = true;
  if (redraw) invalidate();
  return moving;
}

namespace {

// Blending is in linear light, where a dark veil reads weaker than its
// alpha: keep the text side close to solid and ease out from there.
const float kVeilStops[][2] = {{0, 0.97f}, {560, 0.93f}, {900, 0.72f}, {1180, 0.35f}, {1450, 0.0f}};

// How much of the page covers the picture at x (the text side).
float veilAt(float x) {
  for (int i = 0; i + 1 < 5; ++i)
    if (x <= kVeilStops[i + 1][0]) {
      float t = (x - kVeilStops[i][0]) / (kVeilStops[i + 1][0] - kVeilStops[i][0]);
      return lerpf(kVeilStops[i][1], kVeilStops[i + 1][1], clampf(t, 0, 1));
    }
  return 0;
}

// The picture fading out by its own alpha where the page would cover it:
// on pages that show the world behind them nothing can cover it.
void drawFaded(Painter& p, const ui::ImageSlot& slot, float alpha, float solidFrom) {
  unsigned tex = 0;
  Rect dst, uv;
  if (!slot.resolve({0, 0, 1920, 1080}, false, {0.5f, 0.2f}, tex, dst, uv)) return;
  alpha *= slot.alpha;
  float top = std::max(221.f, solidFrom - 420);
  const float xs[] = {0, 560, 900, 1180, 1450, 1920};
  const float ys[] = {0, 220, top, solidFrom};
  auto vAt = [&](float y) {
    if (y <= 220) return 0.65f * (1 - y / 220);
    if (y <= top) return 0.f;
    return clampf((y - top) / std::max(1.f, solidFrom - top), 0, 1);
  };
  for (int j = 0; j < 3; ++j)
    for (int i = 0; i < 5; ++i) {
      Rect cell{xs[i], ys[j], xs[i + 1] - xs[i], ys[j + 1] - ys[j]};
      if (cell.w <= 0 || cell.h <= 0) continue;
      auto a = [&](float x, float y) { return Color{1, 1, 1, alpha * (1 - veilAt(x)) * (1 - vAt(y))}; };
      Color cs[4] = {a(cell.x, cell.y), a(cell.right(), cell.y), a(cell.right(), cell.bottom()), a(cell.x, cell.bottom())};
      if (cs[0].a + cs[1].a + cs[2].a + cs[3].a < 0.004f) continue;
      Rect cuv{uv.x + (cell.x - dst.x) / dst.w * uv.w, uv.y + (cell.y - dst.y) / dst.h * uv.h, cell.w / dst.w * uv.w,
               cell.h / dst.h * uv.h};
      p.image(tex, cell, cs, 0, cuv);
    }
}

// How far the scrim darkens the picture at x: near solid where the text
// sits, gone at the right. Linear light again, so it stays high on the
// text side.
const float kScrimStops[][2] = {{0, 0.93f}, {560, 0.88f}, {900, 0.66f}, {1180, 0.3f}, {1450, 0.0f}};
float scrimAt(float x) {
  for (int i = 0; i + 1 < 5; ++i)
    if (x <= kScrimStops[i + 1][0]) {
      float t = (x - kScrimStops[i][0]) / (kScrimStops[i + 1][0] - kScrimStops[i][0]);
      return lerpf(kScrimStops[i][1], kScrimStops[i + 1][1], clampf(t, 0, 1));
    }
  return 0;
}

// The picture at full color, fading out by its own alpha only at the
// bottom where the page takes over; `ys` and `bottom` give that fade.
void drawWhole(Painter& p, const ui::ImageSlot& slot, float alpha, const float* ys, int rows,
               const std::function<float(float)>& bottom) {
  unsigned tex = 0;
  Rect dst, uv;
  if (!slot.resolve({0, 0, 1920, 1080}, false, {0.5f, 0.2f}, tex, dst, uv)) return;
  alpha *= slot.alpha;
  for (int j = 0; j < rows; ++j) {
    Rect cell{0, ys[j], 1920, ys[j + 1] - ys[j]};
    if (cell.h <= 0) continue;
    float a0 = alpha * bottom(cell.y), a1 = alpha * bottom(cell.bottom());
    if (a0 + a1 < 0.004f) continue;
    Color cs[4] = {{1, 1, 1, a0}, {1, 1, 1, a0}, {1, 1, 1, a1}, {1, 1, 1, a1}};
    Rect cuv{uv.x + (cell.x - dst.x) / dst.w * uv.w, uv.y + (cell.y - dst.y) / dst.h * uv.h, cell.w / dst.w * uv.w,
             cell.h / dst.h * uv.h};
    p.image(tex, cell, cs, 0, cuv);
  }
}

// Tide: the picture keeps its color and contrast. A dark scrim comes in
// from the text side, the top and the bottom, and only past the middle of
// the bottom fade does the picture give way to the page; nothing light
// lies over it.
void drawScrimmed(Painter& p, const ui::ImageSlot& cur, const ui::ImageSlot& prev, float k, float vis,
                  float solidFrom) {
  float top = std::max(221.f, solidFrom - 420);
  float mid = (top + solidFrom) * 0.5f;
  const float ys[] = {0, 220, top, mid, solidFrom};
  auto bottom = [&](float y) { return y <= mid ? 1.f : 1 - clampf((y - mid) / std::max(1.f, solidFrom - mid), 0, 1); };
  float shown = std::max(cur.alpha * k, k < 1 ? prev.alpha : 0.f);
  if (k < 1) drawWhole(p, prev, vis, ys, 4, bottom);
  drawWhole(p, cur, vis * k, ys, 4, bottom);
  if (shown < 0.004f) return;
  const float xs[] = {0, 560, 900, 1180, 1450, 1920};
  auto topAt = [&](float y) { return y <= 220 ? 0.6f * (1 - y / 220) : 0.f; };
  auto lowAt = [&](float y) { return y <= top ? 0.f : 0.7f * clampf((y - top) / std::max(1.f, mid - top), 0, 1); };
  Color sc = ui::scrimColor();
  for (int j = 0; j < 4; ++j)
    for (int i = 0; i < 5; ++i) {
      Rect cell{xs[i], ys[j], xs[i + 1] - xs[i], ys[j + 1] - ys[j]};
      if (cell.w <= 0 || cell.h <= 0) continue;
      auto a = [&](float x, float y) {
        float s = 1 - (1 - scrimAt(x)) * (1 - topAt(y)) * (1 - lowAt(y));
        return sc.withAlpha(shown * s * bottom(y));
      };
      Color cs[4] = {a(cell.x, cell.y), a(cell.right(), cell.y), a(cell.right(), cell.bottom()), a(cell.x, cell.bottom())};
      if (cs[0].a + cs[1].a + cs[2].a + cs[3].a < 0.004f) continue;
      p.gradient(cell, cs);
    }
}

}  // namespace

void Backdrop::drawSelf(Painter& p) {
  Rect r{0, 0, 1920, 1080};
  float k = fade_.running() ? fade_.value() : 1.f;
  float vis = 1.f - 0.6f * dim_;
  if (fadesImages()) {
    if (k < 1) drawFaded(p, prev_, vis, solidFrom);
    drawFaded(p, cur_, vis * k, solidFrom);
    return;
  }
  if (scrimsImages()) {
    drawScrimmed(p, cur_, prev_, k, vis, solidFrom);
    return;
  }
  if (k < 1) prev_.draw(p, r, 0, Color{1, 1, 1, vis}, false, {0.5f, 0.2f});
  p.pushOpacity(k);
  cur_.draw(p, r, 0, Color{1, 1, 1, vis}, false, {0.5f, 0.2f});
  p.popOpacity();
  for (int i = 0; i + 1 < 5; ++i)
    drawPageVeil(p, {kVeilStops[i][0], 0, kVeilStops[i + 1][0] - kVeilStops[i][0], 1080}, kVeilStops[i][1],
                 kVeilStops[i + 1][1], false);
  drawPageVeil(p, {0, 0, 1920, 220}, 0.65f, 0.0f, true);
  drawPageVeil(p, {0, solidFrom - 420, 1920, 420}, 0.0f, 1.f, true);
  drawPageVeil(p, {0, solidFrom, 1920, 1080 - solidFrom}, 1, 1, true);
}

// ---------------------------------------------------------------- MetaRow

void MetaRow::setParts(std::vector<Part> parts) {
  parts_ = std::move(parts);
  shapedValid_ = false;
  invalidateLayout();
}

Vec2 MetaRow::measureContent(FontSystem& fonts) {
  if (!shapedValid_) {
    shaped_.clear();
    width_ = 0;
    imdb_ = fonts.shape("IMDb", 18, FontWeight::SemiBold);
    dot_ = fonts.shape("\xC2\xB7", 24, FontWeight::SemiBold);
    for (auto& part : parts_) {
      bool small = part.kind == Kind::Box || part.kind == Kind::Badge;
      shaped_.push_back(fonts.shape(part.text, small ? 20 : 24, small ? FontWeight::SemiBold : FontWeight::Medium));
      float w = shaped_.back().width;
      if (part.kind == Kind::Box || part.kind == Kind::Badge) w += 20;
      if (part.kind == Kind::Star) w += 30;
      if (part.kind == Kind::Tomato || part.kind == Kind::Popcorn) w += 32;
      if (part.kind == Kind::Imdb) w += imdb_.width + 18 + 9;
      width_ += w + gapWidth();
    }
    if (!parts_.empty()) width_ -= gapWidth();
    shapedValid_ = true;
  }
  return {std::ceil(width_), 40};
}

void MetaRow::drawSelf(Painter& p) {
  const Theme& th = theme();
  float x = frame.x;
  float cy = frame.center().y;
  Color text = th.textMeta;
  for (size_t i = 0; i < parts_.size() && i < shaped_.size(); ++i) {
    const ShapedText& t = shaped_[i];
    float base = std::round(cy + (t.ascender + t.descender) * 0.5f);
    switch (parts_[i].kind) {
      case Kind::Text:
        p.text(t, {std::round(x), base}, text);
        x += t.width;
        break;
      case Kind::Box: {
        Rect b{x, cy - 16, t.width + 20, 32};
        p.stroke(b, 6, 2, th.chipBorder);
        p.text(t, {std::round(x + 10), base}, text);
        x += b.w;
        break;
      }
      case Kind::Badge: {
        Rect b{x, cy - 16, t.width + 20, 32};
        p.rect(b, 6, th.chip);
        p.text(t, {std::round(x + 10), base}, th.text);
        x += b.w;
        break;
      }
      case Kind::Star:
        drawIcon(p, Icon::Star, {x + 11, cy - 1}, 24, th.accent);
        p.text(t, {std::round(x + 30), base}, text);
        x += t.width + 30;
        break;
      case Kind::Dim:
        p.text(t, {std::round(x), base}, th.textDim);
        x += t.width;
        break;
      case Kind::Tomato:
      case Kind::Popcorn:
        if (parts_[i].kind == Kind::Tomato)
          drawTomato(p, {x + 13, cy}, 26, parts_[i].good);
        else
          drawPopcorn(p, {x + 13, cy}, 26, parts_[i].good);
        p.text(t, {std::round(x + 32), base}, text);
        x += t.width + 32;
        break;
      case Kind::Imdb: {
        Rect b{x, cy - 14, imdb_.width + 18, 28};
        p.rect(b, 5, Color::hex(0xF5C518FF));
        float ib = std::round(cy + (imdb_.ascender + imdb_.descender) * 0.5f);
        p.text(imdb_, {std::round(x + 9), ib}, Color::hex(0x000000FF));
        p.text(t, {std::round(b.right() + 9), base}, text);
        x += b.w + 9 + t.width;
        break;
      }
    }
    if (dots && i + 1 < parts_.size()) {
      float db = std::round(cy + (dot_.ascender + dot_.descender) * 0.5f);
      p.text(dot_, {std::round(x + 13), db}, th.textFaint);
    }
    x += gapWidth();
  }
}

void drawTomato(Painter& p, Vec2 c, float s, bool fresh) {
  if (fresh) {
    // A red tomato with a green crown.
    float r = s * 0.4f;
    Vec2 body{c.x, c.y + s * 0.06f};
    p.circle(body, r, Color::hex(0xE8381FFF));
    p.circle({body.x - r * 0.35f, body.y - r * 0.35f}, r * 0.22f, Color::hex(0xFFFFFF40));
    Color leaf = Color::hex(0x3FA34DFF);
    float top = body.y - r * 0.85f;
    p.triangle({c.x - s * 0.24f, top - s * 0.02f}, {c.x, top + s * 0.1f}, {c.x - s * 0.02f, top - s * 0.12f}, leaf, 1);
    p.triangle({c.x + s * 0.24f, top - s * 0.02f}, {c.x, top + s * 0.1f}, {c.x + s * 0.02f, top - s * 0.12f}, leaf, 1);
    p.line({c.x, top + s * 0.02f}, {c.x + s * 0.05f, top - s * 0.16f}, s * 0.06f, leaf);
  } else {
    // A green splat.
    Color g = Color::hex(0x6BBF59FF);
    float r = s * 0.3f;
    p.circle(c, r, g);
    for (int k = 0; k < 6; ++k) {
      float a = float(k) * 1.047f + 0.3f;
      float d = r * (k % 2 ? 1.05f : 1.25f);
      p.circle({c.x + std::cos(a) * d, c.y + std::sin(a) * d}, r * (k % 2 ? 0.28f : 0.2f), g);
    }
  }
}

void drawPopcorn(Painter& p, Vec2 c, float s, bool upright) {
  // A striped bucket with popcorn on top; spilled ones are green and empty.
  float topW = s * 0.72f, botW = s * 0.5f, h = s * 0.55f;
  float y0 = c.y - h * 0.25f, y1 = y0 + h;
  Color red = upright ? Color::hex(0xE8381FFF) : Color::hex(0x6BBF59FF);
  Color white = upright ? Color::hex(0xF4F1EAFF) : Color::hex(0xD8EFD2FF);
  if (upright) {
    Color corn = Color::hex(0xF8E7B0FF);
    for (int k = 0; k < 3; ++k) p.circle({c.x + (float(k) - 1) * topW * 0.3f, y0 - s * 0.08f}, s * 0.15f, corn);
    p.circle({c.x, y0 - s * 0.2f}, s * 0.13f, corn);
  }
  auto quad = [&](float a0, float a1, Color col) {
    // A slice of the bucket between fractions a0 and a1 of its width.
    float tl = c.x - topW * 0.5f + topW * a0, tr = c.x - topW * 0.5f + topW * a1;
    float bl = c.x - botW * 0.5f + botW * a0, br = c.x - botW * 0.5f + botW * a1;
    p.triangle({tl, y0}, {tr, y0}, {br, y1}, col);
    p.triangle({tl, y0}, {br, y1}, {bl, y1}, col);
  };
  for (int k = 0; k < 5; ++k) quad(float(k) / 5, float(k + 1) / 5, k % 2 ? white : red);
}

std::vector<MetaRow::Part> metaParts(const media::Item& it, bool withGenres) {
  using K = MetaRow::Kind;
  std::vector<MetaRow::Part> out;
  if (it.kind == ItemKind::Series && it.year) {
    std::string y = std::to_string(it.year);
    if (it.status == "Continuing") y += " \xE2\x80\x93";
    else if (it.endDate.size() >= 4 && it.endDate.substr(0, 4) != y) y += "\xE2\x80\x93" + it.endDate.substr(0, 4);
    out.push_back({K::Text, y});
  } else if (it.kind == ItemKind::Episode && it.premiereDate.size() >= 10) {
    // Air date: "12 Mar 2021".
    static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int y = std::atoi(it.premiereDate.c_str()), m = std::atoi(it.premiereDate.c_str() + 5),
        d = std::atoi(it.premiereDate.c_str() + 8);
    if (m >= 1 && m <= 12 && d >= 1)
      out.push_back({K::Text, std::to_string(d) + " " + months[m - 1] + " " + std::to_string(y)});
    else if (it.year)
      out.push_back({K::Text, std::to_string(it.year)});
  } else if (it.year) {
    out.push_back({K::Text, std::to_string(it.year)});
  }
  if (!it.officialRating.empty()) out.push_back({K::Box, it.officialRating});
  if (it.communityRating > 0) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%.1f", it.communityRating);
    out.push_back({K::Star, buf});
  }
  if (it.kind != ItemKind::Series && it.runtime > 0) out.push_back({K::Text, media::runtimeText(it.runtime)});
  if (it.kind == ItemKind::Series && it.childCount > 0)
    out.push_back({K::Text, std::to_string(it.childCount) + (it.childCount == 1 ? " season" : " seasons")});
  if (!it.sources.empty()) {
    int w = 0;
    std::string range;
    for (auto& s : it.sources[0].streams)
      if (s.type == "Video") {
        w = std::max(w, s.width);
        if (range.empty() && !s.videoRange.empty() && s.videoRange != "SDR") range = s.videoRange;
      }
    if (w >= 3200) out.push_back({K::Badge, "4K"});
    else if (w >= 1200) out.push_back({K::Badge, "HD"});
    if (!range.empty()) out.push_back({K::Badge, range == "HDR" ? "HDR" : range});
  }
  if (withGenres)
    for (size_t i = 0; i < it.genres.size() && i < 3; ++i) out.push_back({K::Text, it.genres[i]});
  return out;
}

}  // namespace mt::browse
