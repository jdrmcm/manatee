// A YouTube video's comments, opened from its page: the video's picture,
// title and comment count on the left with Top and Newest, the comments
// on the right. Each shows its author's picture, name, time, likes and
// text; long text is cut after a few lines and opens in full when the
// comment is picked. "N replies" opens the thread's replies on a page of
// the same kind. More comments load as the list nears its end.
//
// Offline, a downloaded video shows the first page of top comments kept
// with the download, and says so.
//
// The rows and the loading live in youtube_comments.h, shared with the
// player's comments panel.
#include "browse/screens.h"
#include "browse/youtube_comments.h"
#include "browse/youtube_look.h"
#include "media/media_url.h"

namespace mt::browse {

using namespace ui;

namespace {

constexpr float kSideW = 520;  // the left column

class YoutubeCommentsScreen : public Screen {
 public:
  // `parent` set: the replies of that comment.
  YoutubeCommentsScreen(Browser& b, media::Item video, media::YtCommentsInfo info, const media::YtComment* parent)
      : Screen(b), video_(std::move(video)), info_(std::move(info)) {
    if (parent) {
      parent_ = *parent;
      replies_ = true;
    }
  }

  void build() override {
    const Theme& th = theme();
    root_->axis = Axis::Row;
    root_->gap = 72;
    root_->padding = Insets{look::kSide, 0, look::kSide, 0};

    Node* side = root_->add<Node>();
    side->axis = Axis::Column;
    side->width = kSideW;
    side->gap = 16;
    side->padding = Insets{0, 96, 0, 0};
    picture_ = side->add<Image>();
    picture_->width = kSideW;
    picture_->height = kSideW * 9 / 16;
    picture_->radius = th.radiusItem;
    picture_->placeholder = th.accentSurface;
    if (media::Repository* r = repo()) {
      media::ImageRef ref = video_.thumb.valid() ? video_.thumb : video_.backdrop;
      if (ref.valid()) picture_->setRequest(r->image(ref, look::bucketWidth(kSideW)));
    }
    picture_->setVisible(video_.thumb.valid() || video_.backdrop.valid());
    Node* gapNode = side->add<Node>();
    gapNode->height = 8;
    side->add<Label>(replies_ ? "Replies" : "Comments", look::kTitle, FontWeight::SemiBold);
    count_ = side->add<Label>("", look::kMeta, FontWeight::Medium);
    count_->color = th.textDim;
    count_->setVisible(false);
    auto* videoTitle = side->add<Label>(video_.name, look::kBody);
    videoTitle->setWrap(kSideW, 3);
    videoTitle->lineSpacing = 1.35f;
    videoTitle->color = th.textDim;
    videoTitle->setVisible(!video_.name.empty());
    Node* sortBar = side->add<Node>();
    sortBar->axis = Axis::Row;
    sortBar->gap = 14;
    sortBar->padding = Insets{0, 18, 0, 0};
    sortBar->setVisible(false);
    auto* note = side->add<Label>("", look::kSmall, FontWeight::Medium);
    note->setWrap(kSideW, 4);
    note->lineSpacing = 1.4f;
    note->color = th.textDim;
    note->padding = Insets{0, 12, 0, 0};
    note->setVisible(false);

    auto* list = root_->add<ScrollList>();
    list->grow = 1;
    list->maxHeight = 1080;
    list->align = Align::Stretch;
    list->gap = 6;
    list->padding = Insets{0, 80, 0, 80};
    list->margin = 40;

    yt::CommentsFeed::Parts parts;
    parts.list = list;
    parts.rowWidth = 1920 - 2 * look::kSide - kSideW - root_->gap;
    if (!replies_) {
      parts.sortBar = sortBar;
      parts.note = note;
    }
    feed_ = std::make_unique<yt::CommentsFeed>(parts, b_.focus(), [this] { return repo(); });
    feed_->mayFocus = [this] { return b_.top() == this; };
    feed_->onCount = [this](const std::string& n) {
      count_->setText(n == "1" ? "1 comment" : n + " comments");
      count_->setVisible(true);
    };
    feed_->onReplies = [this](const media::YtComment& c) { openReplies(c); };
    std::string id = media::youtubeIdOf(video_.id);
    if (replies_) {
      count_->setText("To " + (parent_.author.empty() ? std::string("a comment") : parent_.author));
      count_->setVisible(true);
      feed_->startReplies(id, parent_);
    } else {
      feed_->startComments(id, info_);
    }
  }

  Node* initialFocus() override {
    if (Node* n = feed_->firstRow()) return n;
    return feed_->sortNode();
  }

  void update(float) override {
    // Left from any comment goes to the sorts, not to a button inside it.
    Node* sortNode = feed_->sortNode();
    for (auto* row : feed_->rows()) row->navNext[int(Dir::Left)] = sortNode;
    feed_->update();
  }

 private:
  void openReplies(const media::YtComment& c) {
    b_.push(std::make_unique<YoutubeCommentsScreen>(b_, video_, media::YtCommentsInfo{}, &c));
  }

  media::Item video_;
  media::YtCommentsInfo info_;
  media::YtComment parent_;
  bool replies_ = false;
  Image* picture_ = nullptr;
  Label* count_ = nullptr;
  std::unique_ptr<yt::CommentsFeed> feed_;
};

}  // namespace

std::unique_ptr<Screen> makeYoutubeCommentsScreen(Browser& b, const media::Item& video,
                                                  const media::YtCommentsInfo& info) {
  media::Item v = video;
  // Opened by id: YouTube's plain picture for it.
  if (std::string id = media::youtubeIdOf(v.id); !v.thumb.valid() && !id.empty())
    v.thumb = {"web", media::ImageKind::Thumb, "https://i.ytimg.com/vi/" + id + "/hqdefault.jpg", 0};
  return std::make_unique<YoutubeCommentsScreen>(b, v, info, nullptr);
}

}  // namespace mt::browse
