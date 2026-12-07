// A YouTube video's comments, opened from its page: the video's picture,
// title and comment count on the left with Top and Newest, the comments
// on the right. Each shows its author's picture, name, time, likes and
// text; long text is cut after a few lines and opens in full when the
// comment is picked. "N replies" opens the thread's replies on a page of
// the same kind. More comments load as the list nears its end.
//
// Offline, a downloaded video shows the first page of top comments kept
// with the download, and says so.
#include <algorithm>

#include "browse/screens.h"
#include "browse/youtube_look.h"
#include "media/media_url.h"

namespace mt::browse {

using namespace ui;

namespace {

constexpr float kSideW = 520;  // the left column
constexpr float kAvatar = 64;
constexpr int kClampLines = 4;
constexpr float kLoadAhead = 1400;  // panel pixels below the view that start the next page

class Avatar : public Image {
 public:
  void drawSelf(Painter& p) override {
    radius = frame.w * 0.5f;
    Image::drawSelf(p);
  }
};

// The bundled fonts have no emoji: drop them rather than draw boxes
// (pictographs, dingbats, variation selectors, joiners, skin tones).
std::string withoutEmoji(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    if (i + n > s.size()) n = 1;
    uint32_t cp = n == 1 ? c : c & (0x7F >> n);
    for (size_t k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    bool emoji = (cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x2600 && cp <= 0x27BF) || (cp >= 0x2B00 && cp <= 0x2BFF) ||
                 (cp >= 0xFE00 && cp <= 0xFE0F) || cp == 0x200D || (cp >= 0xE0020 && cp <= 0xE007F);
    if (!emoji) out.append(s, i, n);
    i += n;
  }
  // Spaces left doubled where an emoji stood.
  std::string tidy;
  for (char ch : out)
    if (!(ch == ' ' && !tidy.empty() && tidy.back() == ' ')) tidy += ch;
  while (!tidy.empty() && (tidy.back() == ' ' || tidy.back() == '\n')) tidy.pop_back();
  return tidy;
}

// A small icon followed by its label.
class IconText : public Node {
 public:
  IconText(Icon icon, const std::string& text, int px) : icon_(icon) {
    axis = Axis::Row;
    align = Align::Center;
    padding = Insets{float(px) + 10, 0, 0, 0};
    label = add<Label>(text, px, FontWeight::Medium);
  }
  void drawSelf(Painter& p) override {
    float s = padding.l - 10;
    drawIcon(p, icon_, {frame.x + s * 0.5f, frame.center().y}, s, label->color);
  }
  Label* label;

 private:
  Icon icon_;
};

// One comment. Picking it opens long text in full (and closes it again);
// a short one opens its replies, as on YouTube.
class CommentRow : public Node {
 public:
  CommentRow(const media::YtComment& c, float width, media::Repository* repo) : c_(c) {
    focusable = true;
    axis = Axis::Row;
    align = Align::Start;
    gap = 26;
    padding = Insets{24, 22, 28, 22};
    this->width = width;
    const Theme& th = theme();
    auto* avatar = add<Avatar>();
    avatar->width = avatar->height = kAvatar;
    avatar->placeholder = th.accentSurface;
    if (!c.avatarFile.empty())
      avatar->setRequest({"file/" + c.avatarFile, c.avatarFile, {}});
    else if (repo && c.avatar.valid())
      avatar->setRequest(repo->image(c.avatar, 88));

    float textW = width - padding.l - padding.r - kAvatar - gap;
    Node* col = add<Node>();
    col->axis = Axis::Column;
    col->gap = 8;
    col->width = textW;
    if (!c.pinned.empty()) {
      auto* pinned = col->add<IconText>(Icon::Pin, c.pinned, look::kSmall);
      pinned->label->color = th.textDim;
    }
    Node* head = col->add<Node>();
    head->axis = Axis::Row;
    head->align = Align::Center;
    head->gap = 14;
    std::string author = withoutEmoji(c.author);
    auto* name = head->add<Label>(author.empty() ? std::string("Someone") : author, look::kMeta, FontWeight::SemiBold);
    name->accentColor = c.byCreator;  // the video's own channel
    auto* time = head->add<Label>(c.published, look::kSmall);
    time->color = th.textDim;

    body_ = col->add<Label>(withoutEmoji(c.text), look::kBody);
    body_->setWrap(textW, kClampLines);
    body_->lineSpacing = 1.4f;
    body_->setVisible(!body_->text().empty());
    readMore_ = col->add<Label>("Read more", look::kSmall, FontWeight::SemiBold);
    readMore_->accentColor = true;
    readMore_->setVisible(false);

    foot_ = col->add<Node>();
    foot_->axis = Axis::Row;
    foot_->align = Align::Center;
    foot_->gap = 30;
    foot_->padding = Insets{0, 6, 0, 0};
    if (!c.likes.empty()) {
      auto* likes = foot_->add<IconText>(Icon::Like, c.likes, look::kSmall);
      likes->label->color = th.textDim;
    }
    if (!c.heart.empty()) {
      auto* heart = foot_->add<IconText>(Icon::Heart, "from " + c.heart, look::kSmall);
      heart->label->accentColor = true;
    }
    if (!c.replies.empty()) {
      std::string n = c.replies == "1" ? "1 reply" : c.replies + " replies";
      if (!c.repliesToken.empty()) {
        repliesButton = foot_->add<ActionButton>(Icon::Comment, n, ActionButton::Kind::Pill);
      } else {
        // Kept with a download: the count, without the thread.
        auto* t = foot_->add<IconText>(Icon::Comment, n, look::kSmall);
        t->label->color = th.textDim;
      }
    }
    foot_->setVisible(!foot_->children.empty());
  }

  const media::YtComment& comment() const { return c_; }
  ActionButton* repliesButton = nullptr;
  bool header = false;  // the comment a page of replies answers

  // After layout: offer the rest of a cut text.
  void sync() {
    bool cut = body_->truncated();
    readMore_->setText(expanded_ ? "Show less" : "Read more");
    readMore_->setVisible(cut || expanded_);
  }
  bool expandable() const { return body_->truncated() || expanded_; }
  void toggle() {
    expanded_ = !expanded_;
    body_->setWrap(col()->width, expanded_ ? 0 : kClampLines);
    sync();
  }

  // A quiet fill and a light ring: the replies button inside stays
  // readable while the comment has focus.
  void drawSelf(Painter& p) override {
    const Theme& th = theme();
    float f = focusAnim, h = hoverAnim;
    float k = std::max(f, h);
    if (header) k = std::max(k, 0.6f);
    if (k > 0.001f) p.rect(frame, th.radiusItem + 4, th.hover.withAlpha(th.hover.a * k * 1.4f));
    if (f > 0.001f) p.stroke(frame.inset(1.5f), th.radiusItem + 3, 3, th.focus.withAlpha(f * f));
  }

 private:
  Node* col() const { return children[1].get(); }
  media::YtComment c_;
  Label *body_ = nullptr, *readMore_ = nullptr;
  Node* foot_ = nullptr;
  bool expanded_ = false;
};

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
    title_ = side->add<Label>(replies_ ? "Replies" : "Comments", look::kTitle, FontWeight::SemiBold);
    count_ = side->add<Label>("", look::kMeta, FontWeight::Medium);
    count_->color = th.textDim;
    videoTitle_ = side->add<Label>(video_.name, look::kBody);
    videoTitle_->setWrap(kSideW, 3);
    videoTitle_->lineSpacing = 1.35f;
    videoTitle_->color = th.textDim;
    videoTitle_->setVisible(!video_.name.empty());
    sortBar_ = side->add<Node>();
    sortBar_->axis = Axis::Row;
    sortBar_->gap = 14;
    sortBar_->padding = Insets{0, 18, 0, 0};
    sortBar_->setVisible(false);
    note_ = side->add<Label>("", look::kSmall, FontWeight::Medium);
    note_->setWrap(kSideW, 4);
    note_->lineSpacing = 1.4f;
    note_->color = th.textDim;
    note_->padding = Insets{0, 12, 0, 0};
    note_->setVisible(false);

    list_ = root_->add<ScrollList>();
    list_->grow = 1;
    list_->maxHeight = 1080;
    list_->align = Align::Stretch;
    list_->gap = 6;
    list_->padding = Insets{0, 80, 0, 80};
    list_->margin = 40;
    listW_ = 1920 - 2 * look::kSide - kSideW - root_->gap;
    if (replies_) {
      // The comment the replies answer, on top.
      parent_.repliesToken.clear();
      parent_.replies.clear();
      addRow(parent_)->header = true;
      auto* line = list_->add<Label>("", look::kMeta, FontWeight::SemiBold);
      line->setText(parentReplies());
      line->color = th.textDim;
      line->padding = Insets{24, 18, 0, 10};
    }
    status_ = list_->add<Label>("Loading comments\xE2\x80\xA6", look::kBody);
    status_->color = th.textDim;
    status_->padding = Insets{24, 24, 0, 24};

    showCount(info_.count);
    if (!replies_) setSorts(info_.sorts);
    load(firstToken(), true);
  }

  Node* initialFocus() override {
    for (auto* row : rows_)
      if (!replies_ || row != rows_.front()) return row;
    if (!rows_.empty()) return rows_.front();
    for (auto* s : sortButtons_)
      if (s->visible) return s;
    return nullptr;
  }

  void update(float) override {
    // Left from any comment goes to the sorts, not to a button inside it.
    Node* sortNode = nullptr;
    for (size_t i = 0; i < sortButtons_.size() && i < sorts_.size(); ++i)
      if (sortButtons_[i]->visible && (!sortNode || sorts_[i].selected)) sortNode = sortButtons_[i];
    for (auto* row : rows_) {
      row->sync();
      row->navNext[int(Dir::Left)] = sortNode;
    }
    // The next page as the end comes near (by stick or by pointer).
    if (!more_.empty() && !loading_ && !rows_.empty()) {
      // Only once the new rows have a place (laid out since they came).
      Node* last = rows_.back();
      if (last->frame.h > 0 && last->frame.y < list_->frame.bottom() + kLoadAhead) load(more_, false);
    }
  }

 private:
  std::string firstToken() const {
    if (replies_) return parentToken_;
    for (auto& s : sorts_)
      if (s.selected && !s.token.empty()) return s.token;
    return info_.token;
  }

  std::string parentReplies() const {
    return repliesCount_.empty() ? std::string() : repliesCount_ == "1" ? "1 reply" : repliesCount_ + " replies";
  }

  void showCount(const std::string& count) {
    if (replies_) {
      count_->setText("To " + (parent_.author.empty() ? std::string("a comment") : parent_.author));
      return;
    }
    if (!count.empty()) count_->setText(count == "1" ? "1 comment" : count + " comments");
    count_->setVisible(!count_->text().empty());
  }

  void setSorts(const std::vector<media::YtSort>& sorts) {
    if (replies_ || sorts.empty() || (!sortButtons_.empty() && sorts.size() == sorts_.size())) return;
    sorts_ = sorts;
    for (auto* b : sortButtons_) sortBar_->removeChild(b);
    sortButtons_.clear();
    for (size_t i = 0; i < sorts_.size(); ++i) {
      auto* btn = sortBar_->add<ActionButton>(Icon::None, sorts_[i].label, ActionButton::Kind::Choice);
      btn->setSelected(sorts_[i].selected);
      int idx = int(i);
      btn->onActivate = [this, idx] { pickSort(idx); };
      sortButtons_.push_back(btn);
    }
    sortBar_->setVisible(true);
    sortBar_->invalidateLayout();
  }

  void pickSort(int idx) {
    if (idx < 0 || idx >= int(sorts_.size()) || sorts_[idx].selected || sorts_[idx].token.empty()) return;
    for (size_t i = 0; i < sorts_.size(); ++i) {
      sorts_[i].selected = int(i) == idx;
      sortButtons_[i]->setSelected(sorts_[i].selected);
    }
    clearRows();
    list_->scroll.snap(0);
    load(sorts_[idx].token, false);
  }

  void clearRows() {
    b_.focus().forgetWithin(list_);
    for (auto* row : rows_) list_->removeChild(row);
    rows_.clear();
    more_.clear();
  }

  void load(const std::string& token, bool firstPage) {
    auto* y = yt::youtube(repo());
    if (!y) return;
    if (replies_ && token.empty()) {
      status_->setText("No replies");
      return;
    }
    loading_ = true;
    int gen = ++gen_;
    bool appending = !rows_.empty() && (!replies_ || rows_.size() > 1);
    status_->setText(appending ? "Loading more\xE2\x80\xA6" : (replies_ ? "Loading replies\xE2\x80\xA6" : "Loading comments\xE2\x80\xA6"));
    status_->setVisible(true);
    std::weak_ptr<bool> alive = alive_;
    std::string id = media::youtubeIdOf(video_.id);
    y->comments(id, token, firstPage && !replies_,
                [this, alive, gen, appending](const media::Result<media::YtComments>& res) {
                  if (alive.expired() || gen != gen_) return;
                  loading_ = false;
                  got(res, appending);
                });
  }

  void got(const media::Result<media::YtComments>& res, bool appending) {
    if (!res.ok) {
      more_.clear();
      status_->setText(appending ? "Can't load more: " + res.error
                                 : res.error.empty() ? std::string("Can't load comments") : res.error);
      return;
    }
    const media::YtComments& c = res.value;
    if (!c.count.empty() && !replies_) showCount(c.count);
    setSorts(c.sorts);
    if (c.saved) {
      note_->setText("Saved with the download: the first page of top comments.");
      note_->setVisible(true);
    }
    sortBar_->setVisible(!sortButtons_.empty() && !c.saved);
    bool focusFirst = rows_.empty() || (replies_ && rows_.size() == 1);
    Node* first = nullptr;
    for (auto& item : c.items) {
      bool dup = false;
      for (auto* row : rows_) dup |= !item.id.empty() && row->comment().id == item.id;
      if (dup) continue;
      CommentRow* row = addRow(item);
      if (!first) first = row;
    }
    more_ = c.more;
    if (rows_.size() >= 1000) more_.clear();
    bool none = rows_.empty() || (replies_ && rows_.size() == 1);
    if (none)
      status_->setText(!c.message.empty() ? c.message : replies_ ? "No replies" : "No comments yet");
    status_->setVisible(none || !more_.empty());
    if (!none && !more_.empty()) status_->setText("Loading more\xE2\x80\xA6");
    // Keep the status line last.
    moveStatusLast();
    list_->invalidateLayout();
    // The first comment takes focus when the page opens; after a sort
    // change the sort button keeps it.
    if (focusFirst && first && b_.top() == this && (firstLoad_ || !isSort(b_.focus().focused())))
      b_.focus().setFocus(first);
    firstLoad_ = false;
  }

  bool isSort(const Node* n) const {
    for (auto* b : sortButtons_)
      if (b == n) return true;
    return false;
  }

  CommentRow* addRow(const media::YtComment& c) {
    auto* row = list_->add<CommentRow>(c, listW_, repo());
    if (row->repliesButton) {
      media::YtComment copy = c;
      row->repliesButton->onActivate = [this, copy] { openReplies(copy); };
    }
    row->onActivate = [this, row] {
      if (row->expandable()) {
        row->toggle();
        list_->invalidateLayout();
      } else if (!row->comment().repliesToken.empty()) {
        openReplies(row->comment());
      }
    };
    rows_.push_back(row);
    return row;
  }

  void moveStatusLast() {
    auto& ch = list_->children;
    for (size_t i = 0; i < ch.size(); ++i)
      if (ch[i].get() == status_ && i + 1 != ch.size()) {
        std::unique_ptr<Node> s = std::move(ch[i]);
        ch.erase(ch.begin() + long(i));
        ch.push_back(std::move(s));
        break;
      }
  }

  void openReplies(const media::YtComment& c) {
    auto s = std::make_unique<YoutubeCommentsScreen>(b_, video_, media::YtCommentsInfo{}, &c);
    s->parentToken_ = c.repliesToken;
    s->repliesCount_ = c.replies;
    b_.push(std::move(s));
  }

  media::Item video_;
  media::YtCommentsInfo info_;
  media::YtComment parent_;
  bool replies_ = false;
  std::string parentToken_, repliesCount_;
  Image* picture_ = nullptr;
  Label *title_ = nullptr, *count_ = nullptr, *videoTitle_ = nullptr, *note_ = nullptr, *status_ = nullptr;
  Node* sortBar_ = nullptr;
  ScrollList* list_ = nullptr;
  float listW_ = 0;
  std::vector<media::YtSort> sorts_;
  std::vector<ActionButton*> sortButtons_;
  std::vector<CommentRow*> rows_;
  std::string more_;
  int gen_ = 0;
  bool loading_ = false, firstLoad_ = true;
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
