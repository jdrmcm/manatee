// Pieces the YouTube pages share: card sizes, the video backdrop, a row of
// video cards and the words for problems.
#pragma once

#include <string>
#include <vector>

#include "browse/browser.h"
#include "browse/cards.h"
#include "media/youtube_repository.h"
#include "ui/collections.h"

namespace mt::browse::yt {

// The video picture in rows (16:9).
const Vec2 kRowImage{400, 225};

// The sharpest picture a video has behind its page: the large one stored
// with a download or given by YouTube, else maxresdefault, and the card
// picture when that one does not exist.
class VideoBackdrop {
 public:
  void show(Backdrop* b, const media::Repository* repo, const media::Item& item);
  // Call every frame: falls back once the large picture failed to load.
  void step(Backdrop* b);

 private:
  media::ImageRequest main_, fallback_;
  bool fellBack_ = false;
};

// A titled row of video (or channel) cards that opens what is picked.
struct VideoRow {
  std::string id;
  ui::Node* box = nullptr;
  ui::Label* title = nullptr;
  ui::VirtualList* list = nullptr;
  std::vector<media::Item> items;
};
// Adds a row to `parent`. `items` is read again on each bind. With
// `seeAll`, a card after the last item opens the whole list (the row's
// count is then one more than its items).
VideoRow makeVideoRow(Browser& b, ui::Node* parent, const std::string& id, const std::string& title,
                      std::function<const std::vector<media::Item>*()> items, bool showChannel = true,
                      std::function<void()> seeAll = nullptr);

// "12:34" or "1:02:03".
std::string clockText(double seconds);
// "85 MB", "1.2 GB".
std::string sizeText(int64_t bytes);
// A newer yt-dlp may fix this (it failed, or YouTube wants a check).
bool toolsMayHelp(const std::string& error);
// The YouTube part of the repository, or null.
media::YoutubeRepository* youtube(media::Repository* r);

}  // namespace mt::browse::yt
