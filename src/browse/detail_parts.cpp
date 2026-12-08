#include "browse/detail_parts.h"

#include <cmath>

namespace mt::browse {

using namespace ui;

void CardRow::set(std::vector<media::Item> v) {
  items = std::move(v);
  box->setVisible(!items.empty());
  list->setCount(int(items.size()));
  list->rebindAll();
}

CardRow addCardRow(Node* parent, const std::string& title, Card::Style style, Vec2 image, float gap,
                   std::function<void(Card*, int)> bind) {
  CardRow row;
  row.box = parent->add<Node>();
  row.box->axis = Axis::Column;
  row.box->align = Align::Stretch;
  row.box->revealTarget = true;
  row.title = row.box->add<Label>(title, look::kRowTitle, FontWeight::SemiBold);
  row.title->padding = Insets{look::kSide, 10, 0, 0};
  Vec2 cell = Card::sizeFor(style, image);
  row.list = row.box->add<VirtualList>(cell, gap);
  row.list->width = 1920;
  row.list->height = cell.y + 60;
  row.list->padding = Insets{look::kSide, 24, look::kSide, 36};
  row.list->revealMargin = look::kSide;
  row.list->create = [style, image] { return std::make_unique<Card>(style, image); };
  row.list->bind = [bind](Node* n, int i) { bind(static_cast<Card*>(n), i); };
  row.box->setVisible(false);
  return row;
}

// ---------------------------------------------------------------- FactColumn

FactColumn::FactColumn(const std::string& heading, float width) : width_(width) {
  axis = Axis::Column;
  gap = 6;
  this->width = width;
  auto* h = Node::add<Label>(heading, look::kMeta, FontWeight::SemiBold);
  h->padding = Insets{0, 0, 0, 8};
  setVisible(false);
}

void FactColumn::clear() {
  while (children.size() > 1) children.pop_back();
  count_ = 0;
  setVisible(false);
  invalidateLayout();
}

void FactColumn::add(const std::string& label, const std::string& value) {
  if (value.empty()) return;
  auto* l = Node::add<Label>(label, look::kSmall, FontWeight::Medium);
  l->color = theme().textFaint;
  if (count_ > 0) l->padding = Insets{0, 10, 0, 0};
  auto* v = Node::add<Label>(value, look::kMeta);
  v->setWrap(width_, 3);
  v->color = Color::hex(0xD3D8DFFF);
  ++count_;
  setVisible(true);
  invalidateLayout();
}

// ---------------------------------------------------------------- links

namespace {
constexpr float kCode = 132, kCaptionGap = 12;
}

LinkTile::LinkTile(std::string name, std::string url) : name_(std::move(name)), url_(std::move(url)) {
  focusable = true;
  code_ = qr::encode(url_);
}

Vec2 LinkTile::measureContent(FontSystem& fonts) {
  if (caption_.glyphs.empty()) caption_ = fonts.shape(name_, look::kSmall, FontWeight::Medium);
  return {std::max(kCode, std::ceil(caption_.width)), kCode + kCaptionGap + 26};
}

void LinkTile::drawSelf(Painter& p) {
  const Theme& th = theme();
  Look k = lookOf(*this);
  Rect base{frame.center().x - kCode * 0.5f, frame.y, kCode, kCode};
  Rect r = liftedRect(base, k, th.liftCard);
  float radius = 14;
  drawElevation(p, r, radius, k.lift);
  p.rect(r, radius, Color::hex(0xFFFFFFFF));
  if (code_.size > 0) {
    int cells = code_.size + 4;  // a two module quiet zone fits the rounded tile
    float m = r.w / float(cells);
    float x0 = r.center().x - m * code_.size * 0.5f, y0 = r.center().y - m * code_.size * 0.5f;
    for (int y = 0; y < code_.size; ++y)
      for (int x = 0; x < code_.size; ++x)
        if (code_.dark(x, y)) p.rect({x0 + x * m, y0 + y * m, m + 0.3f, m + 0.3f}, 0, Color::hex(0x000000FF));
  }
  drawFlash(p, r, radius, k.press);
  drawFocusRing(p, r, radius, k.focus);
  if (caption_.glyphs.empty()) caption_ = p.fonts().shape(name_, look::kSmall, FontWeight::Medium);
  p.text(caption_, {std::round(frame.center().x - caption_.width * 0.5f), std::round(base.bottom() + kCaptionGap + 20)},
         mix(th.textDim, th.text, k.lift));
}

LinkPopup::LinkPopup(const std::string& name, const std::string& url) {
  const Theme& th = theme();
  popup = true;
  radius = th.radiusPanel;
  shadowBlur = 40;
  axis = Axis::Column;
  align = Align::Center;
  padding = Insets{48, 36, 48, 32};
  gap = 18;
  add<Label>(name, look::kRowTitle, FontWeight::SemiBold);
  auto* hint = add<Label>("Point a phone's camera at the code to open it there.", look::kMeta);
  hint->color = th.textDim;
  auto* code = add<QrView>();
  code->width = 420;
  code->height = 420;
  code->setText(url);
  auto* addr = add<Label>(url, look::kSmall);
  addr->color = th.textFaint;
  addr->setWrap(560, 2);
  auto* close = add<ActionButton>(Icon::None, "Done", ActionButton::Kind::Primary);
  close->onActivate = [this] {
    if (onClose) onClose();
  };
  close_ = close;
}

void PageScrim::drawSelf(Painter& p) { p.rect(frame, 0, Color::hex(0x000000AA)); }

std::string imdbUrl(const std::string& id) {
  if (id.empty()) return {};
  return std::string("https://www.imdb.com/") + (id.rfind("nm", 0) == 0 ? "name/" : "title/") + id + "/";
}

std::string tmdbUrl(const media::Item& it) {
  if (it.tmdbId.empty()) return {};
  const char* kind = it.kind == media::ItemKind::Series   ? "tv/"
                     : it.kind == media::ItemKind::Person ? "person/"
                     : it.kind == media::ItemKind::Movie  ? "movie/"
                                                           : nullptr;
  return kind ? std::string("https://www.themoviedb.org/") + kind + it.tmdbId : std::string();
}

media::Item openTarget(const media::Item& it) {
  using media::RequestStatus;
  media::Item item = it;
  if (!item.request.libraryId.empty() &&
      (item.request.status == RequestStatus::Available || item.request.status == RequestStatus::Partial)) {
    item.id = item.request.libraryId;
    item.request = {};
  }
  return item;
}

}  // namespace mt::browse
