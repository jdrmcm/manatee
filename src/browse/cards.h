// Artwork cards for rows and grids: poster, landscape (episodes, continue
// watching), person, and web video (a 16:9 picture with its length, two
// lines of title, then the channel, views and age; a YouTube channel shows
// as a round picture in the same cell). Each shows watched state: a check
// when played, a count of unplayed episodes for shows, a progress bar when
// started.
#pragma once

#include <string>

#include "core/tasks.h"
#include "media/repository.h"
#include "ui/widgets.h"

namespace mt::browse {

class Card : public ui::Node {
 public:
  enum class Style { Poster, Landscape, Person, More, Video };
  // `cellWidth` > image width centers the image and gives text more room.
  Card(Style style, Vec2 imageSize, float cellWidth = 0);
  // Node size for a card with this image size.
  static Vec2 sizeFor(Style style, Vec2 imageSize);

  void bindItem(const media::Item& item, const media::Repository* repo);
  void bindPerson(const media::Person& person, const media::Repository* repo);
  void bindPlaceholder();  // grid page not loaded yet
  void bindMore(const std::string& label);

  const media::Item& item() const { return item_; }
  bool hasItem() const { return hasItem_; }
  Style style() const { return style_; }
  // Episodes inside a show page: "3. Name" over the running time.
  void bindEpisode(const media::Item& item, const media::Repository* repo);
  // A chapter of `item`: its picture, name and start time.
  void bindChapter(const media::Item& item, int chapter, const media::Repository* repo);
  // A trailer or special feature: its picture, name, kind and length.
  void bindExtra(const media::Item& extra, const media::Repository* repo);
  // Titles from the request service that can be asked for show a plus in
  // the corner (rows on detail and person pages).
  bool markRequestable = false;
  // An accent ring: the episode whose page holds the row.
  void setMarked(bool m) {
    if (m != marked_) {
      marked_ = m;
      invalidate();
    }
  }
  // Replaces the line under the title (the requests view shows the state).
  void setSubtitle(const std::string& s) { setTexts(title_, s); }
  // Video cards: leave the channel out of the line under the title (on the
  // channel's own page).
  bool showChannel = true;

  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;
  bool animateSelf(float dt) override;

 private:
  void setTexts(std::string title, std::string subtitle);
  Style style_;
  Vec2 imageSize_;
  float cellWidth_ = 0;
  ui::ImageSlot image_;
  media::Item item_;
  bool hasItem_ = false;
  bool placeholder_ = false;
  bool more_ = false;  // "see all" card
  bool marked_ = false;
  std::string title_, subtitle_;
  ShapedText titleShaped_, subtitleShaped_;
  std::vector<ShapedText> titleLines_;  // Video: up to two lines
  std::string extra_;                   // Video: views and age, under the channel
  ShapedText extraShaped_;
  ShapedText lengthShaped_;             // Video: "12:34" on the picture
  std::string length_;
  bool shaped_ = false;
  std::string fallbackText_;  // shown on the placeholder when there is no artwork
  ShapedText fallbackShaped_;
  // Download state, read again when the repository's downloads change.
  const media::Repository* repo_ = nullptr;
  uint64_t dlVersion_ = 0;
  // Lists from the request service say Approved for a failed request; a
  // card showing Approved asks for the title once to learn the real state.
  bool requestChecked_ = false;
  AliveToken alive_ = makeAlive();
  media::DownloadInfo dl_;
};

// Download state as a small disc: an arrow over a tray when downloaded, a
// ring filling while it downloads, a pause mark, a warning, or a card when
// the card holding it is out. Nothing for items not downloaded.
void drawDownloadBadge(Painter& p, Vec2 center, float radius, const media::DownloadInfo& d);

// Request state as a small disc: a clock while it waits (accent once
// approved), a ring filling while the server downloads, a play mark when it
// is in the library (with a half ring when only some seasons are), a cross
// when declined, a warning when it failed. Faded when the state is stale.
void drawRequestBadge(Painter& p, Vec2 center, float radius, const media::RequestInfo& r);

// Full-bleed backdrop behind a page: cross-fades when the image changes,
// shades toward the page color on the left and bottom, dims with `dim`.
class Backdrop : public ui::Node {
 public:
  Backdrop();
  void show(const media::ImageRequest& r);
  void setDim(float d);
  // How far down the solid page color starts (0..1080).
  float solidFrom = 800;
  bool animateSelf(float dt) override;
  void drawSelf(Painter& p) override;

 private:
  ui::ImageSlot cur_, prev_;
  ui::Tween fade_;
  float dim_ = 0;
};

// Year, rating box, star score, runtime, quality badges and genres in one
// line of small chips. Dim is quieter text ("Ends at 9:41 PM"); Tomato,
// Popcorn and Imdb are Rotten Tomatoes critics and audience and an IMDb
// score, each after its mark (`good`: fresh or upright).
class MetaRow : public ui::Node {
 public:
  enum class Kind { Text, Box, Star, Badge, Dim, Tomato, Popcorn, Imdb };
  struct Part {
    Kind kind;
    std::string text;
    bool good = true;
  };
  void setParts(std::vector<Part> parts);
  bool empty() const { return parts_.empty(); }
  // A faint dot between parts instead of a plain gap.
  bool dots = false;
  Vec2 measureContent(FontSystem& fonts) override;
  void drawSelf(Painter& p) override;

 private:
  float gapWidth() const { return dots ? dot_.width + 26 : 22; }
  std::vector<Part> parts_;
  ShapedText dot_;
  std::vector<ShapedText> shaped_;
  ShapedText imdb_;
  bool shapedValid_ = false;
  float width_ = 0;
};

// The marks MetaRow draws before ratings, centred on `c`, about `size` high.
void drawTomato(Painter& p, Vec2 c, float size, bool fresh);
void drawPopcorn(Painter& p, Vec2 c, float size, bool upright);

// Chips for an item: year, rating, score, runtime, 4K/HDR, genres.
std::vector<MetaRow::Part> metaParts(const media::Item& item, bool withGenres);

}  // namespace mt::browse
