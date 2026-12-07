// YouTube comments as pieces: a comment row, a feed that loads a video's
// comments (or a thread's replies) page by page into a list, and the
// panel the player shows beside the screen. The comments page
// (youtube_comments_screen.cpp) and the panel share the row and the feed.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "browse/browser.h"
#include "core/tasks.h"
#include "media/innertube.h"
#include "media/repository.h"
#include "ui/focus.h"
#include "ui/panel.h"
#include "ui/widgets.h"

namespace mt::browse::yt {

// The bundled fonts have no emoji: drop them rather than draw boxes
// (pictographs, dingbats, variation selectors, joiners, skin tones).
std::string withoutEmoji(const std::string& s);

// Sizes of a comment row: the page's, or the panel's (smaller text, for
// the panel's higher pixel density).
struct CommentLook {
  float avatar = 64;
  int body = look::kBody, meta = look::kMeta, small = look::kSmall;
  float gap = 26;
  float padX = 24;
  // Narrow rows: the creator's heart takes a line of its own, so the
  // replies button fits beside the likes.
  bool compact = false;
};

// One comment: picture, name, time, pinned, text cut after a few lines,
// likes, the creator's heart and "N replies". Picking it opens long text
// in full (and closes it again); a short one opens its replies.
class CommentRow : public ui::Node {
 public:
  CommentRow(const media::YtComment& c, float width, const CommentLook& lk, media::Repository* repo);
  const media::YtComment& comment() const { return c_; }
  ActionButton* repliesButton = nullptr;
  bool header = false;  // the comment a list of replies answers

  // After layout: offer the rest of a cut text.
  void sync();
  bool expandable() const;
  void toggle();
  void drawSelf(Painter& p) override;

 private:
  Node* col() const { return children[1].get(); }
  media::YtComment c_;
  ui::Label *body_ = nullptr, *readMore_ = nullptr;
  Node* foot_ = nullptr;
  bool expanded_ = false;
};

// Loads comments into a ScrollList: the rows, then a status line kept last
// ("Loading more...", an error, "No comments yet"). More load as the list
// nears its end, one request at a time. With a sort bar it shows Top and
// Newest; with a note it says when the comments are the page kept with a
// download.
class CommentsFeed {
 public:
  struct Parts {
    ui::ScrollList* list = nullptr;
    float rowWidth = 0;
    CommentLook look;
    ui::Node* sortBar = nullptr;  // comments only
    ui::Label* note = nullptr;
  };
  CommentsFeed(Parts parts, ui::FocusManager& focus, std::function<media::Repository*()> repo);
  ~CommentsFeed();
  CommentsFeed(const CommentsFeed&) = delete;
  CommentsFeed& operator=(const CommentsFeed&) = delete;

  // A video's comments; `info` from its page (may be empty).
  void startComments(const std::string& videoId, const media::YtCommentsInfo& info);
  // The replies of `parent`, which shows on top.
  void startReplies(const std::string& videoId, const media::YtComment& parent);
  // Each frame: cut texts, and the next page as the end comes near.
  void update();

  // The count from an answer ("10M"), comments only.
  std::function<void(const std::string&)> onCount;
  // "N replies" or a short comment was picked.
  std::function<void(const media::YtComment&)> onReplies;
  // May the first comment take focus when the first page comes?
  std::function<bool()> mayFocus;

  const std::vector<CommentRow*>& rows() const { return rows_; }
  bool replies() const { return replies_; }
  // The first comment (not the one replies answer), else that one.
  ui::Node* firstRow() const;
  // The selected sort's button, else any shown one, else null.
  ui::Node* sortNode() const;
  bool isSort(const ui::Node* n) const;

 private:
  std::string firstToken() const;
  void setSorts(const std::vector<media::YtSort>& sorts);
  void pickSort(int idx);
  void clearRows();
  void load(const std::string& token, bool firstPage);
  void got(const media::Result<media::YtComments>& res, bool appending);
  CommentRow* addRow(const media::YtComment& c);
  void moveStatusLast();

  Parts parts_;
  ui::FocusManager& focus_;
  std::function<media::Repository*()> repo_;
  std::string videoId_;
  media::YtCommentsInfo info_;
  bool replies_ = false;
  std::string parentToken_;
  ui::Label* status_ = nullptr;
  std::vector<media::YtSort> sorts_;
  std::vector<ActionButton*> sortButtons_;
  std::vector<CommentRow*> rows_;
  std::string more_;
  int gen_ = 0;
  bool loading_ = false, firstLoad_ = true;
  AliveToken alive_ = makeAlive();
};

// The comments of the video playing, in a panel of their own beside the
// screen. Replies open in place, under a row that leads back.
class CommentsPanel {
 public:
  static constexpr int kWidth = 640, kHeight = 1040;

  CommentsPanel(ui::FocusManager& focus, std::function<media::Repository*()> repo);
  ~CommentsPanel();

  ui::Panel panel{kWidth, kHeight};
  // The visible box; pointer hits outside it pass through.
  ui::Box* box() const { return box_; }

  // Shows the comments of `video` (from the top for another video).
  // `takeFocus`: the first comment takes focus when it comes.
  void open(const media::Item& video, bool takeFocus);
  void close();
  bool isOpen() const { return open_; }
  const std::string& videoId() const { return videoId_; }
  // True if `n` lies in the panel.
  bool contains(const ui::Node* n) const;
  // Where the stick enters the panel: the first comment in view, else
  // the sort in use (in replies: the first reply in view, else the row
  // back). Null while there is nothing to focus.
  ui::Node* entry() const;
  // Leaves the replies for the comments; false if none were open.
  bool closeReplies();
  bool inReplies() const { return thread_ != nullptr; }
  // Over the screen the box lets some of the picture through.
  void setSeeThrough(bool on);
  // Each frame while open.
  void update();
  // The close button.
  std::function<void()> onClose;
  // Whether focus may move into the panel when the first page comes
  // (asked while `takeFocus` from open() holds).
  std::function<bool()> mayTakeFocus;

 private:
  void openReplies(const media::YtComment& c);
  void fitList(ui::ScrollList* list);

  ui::FocusManager& focus_;
  std::function<media::Repository*()> repo_;
  ui::Box* box_ = nullptr;
  ui::Label* count_ = nullptr;
  ui::Node* main_ = nullptr;      // sorts, note and the comments
  ui::Node* threadBox_ = nullptr; // a back row and the replies
  ui::ScrollList* list_ = nullptr;
  ui::ScrollList* threadList_ = nullptr;
  ui::Node* sortBar_ = nullptr;
  ui::Label* note_ = nullptr;
  ui::Label* backText_ = nullptr;
  ui::Node* back_ = nullptr;
  std::unique_ptr<CommentsFeed> feed_, thread_;
  ui::Node* repliesFrom_ = nullptr;
  std::string videoId_;
  bool open_ = false, takeFocus_ = false, seeThrough_ = false;
  float rowWidth_ = 0;
};

}  // namespace mt::browse::yt
