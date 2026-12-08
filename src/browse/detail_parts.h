// Pieces the detail and person pages share: rows of cards under a title,
// columns of facts, and links shown as QR codes for a phone to open.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "browse/browser.h"
#include "browse/cards.h"
#include "ui/collections.h"

namespace mt::browse {

// A title over a horizontal row of cards. Hidden while it has no items.
struct CardRow {
  ui::Node* box = nullptr;
  ui::Label* title = nullptr;
  ui::VirtualList* list = nullptr;
  std::vector<media::Item> items;
  // Replaces the items, keeps the scroll place, shows or hides the row.
  void set(std::vector<media::Item> v);
};
// `bind` fills card `i`; the row reveals whole when focus lands in it.
CardRow addCardRow(ui::Node* parent, const std::string& title, Card::Style style, Vec2 image, float gap,
                   std::function<void(Card*, int)> bind);

// Poster cards on detail and person pages.
constexpr Vec2 kRowPoster{220, 330};

// A heading over label and value pairs ("Released", "5 March 2021").
// Hidden until something is added.
class FactColumn : public ui::Node {
 public:
  FactColumn(const std::string& heading, float width);
  void clear();
  // Leaves out an empty value.
  void add(const std::string& label, const std::string& value);
  bool empty() const { return count_ == 0; }

 private:
  float width_;
  int count_ = 0;
};

// A link as a small QR code with its name under it. Focusable; the page
// opens the code large when it is activated (onActivate).
class LinkTile : public ui::Node {
 public:
  LinkTile(std::string name, std::string url);
  const std::string& name() const { return name_; }
  const std::string& url() const { return url_; }
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;

 private:
  std::string name_, url_;
  qr::Code code_;
  ShapedText caption_;
};

// The code large over the page, with the name and the address.
class LinkPopup : public ui::Box {
 public:
  LinkPopup(const std::string& name, const std::string& url);
  ui::Node* closeButton() const { return close_; }
  std::function<void()> onClose;

 private:
  ui::Node* close_ = nullptr;
};

// Dims the page behind a popup.
class PageScrim : public ui::Node {
 public:
  void drawSelf(Painter& p) override;
};

// IMDb and TMDB pages for a title or a person.
std::string imdbUrl(const std::string& imdbId);
std::string tmdbUrl(const media::Item& item);

// What a card opens: the library's own page when the request service says
// the title is in the library.
media::Item openTarget(const media::Item& item);

}  // namespace mt::browse
