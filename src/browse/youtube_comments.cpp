#include "browse/youtube_comments.h"

#include <algorithm>
#include <cmath>

#include "browse/youtube_look.h"
#include "media/media_url.h"

namespace mt::browse::yt {

using namespace ui;

namespace {

constexpr int kClampLines = 4;
constexpr float kLoadAhead = 1400;  // panel pixels below the view that start the next page

class Avatar : public Image {
 public:
  void drawSelf(Painter& p) override {
    radius = frame.w * 0.5f;
    Image::drawSelf(p);
  }
};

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

// A quiet fill, and a ring for keyboard focus, as on a comment.
void drawRowState(Painter& p, const Node& n, float extra) {
  const Theme& th = theme();
  Look l = lookOf(n);
  float k = std::max(l.lift, extra);
  if (k > 0.001f) p.rect(n.frame, th.radiusItem + 4, th.hover.withAlpha(th.hover.a * k * 1.4f));
  drawFlash(p, n.frame, th.radiusItem + 4, l.press);
  drawFocusRing(p, n.frame.inset(4), th.radiusItem, l.focus);
}

// The row at the top of a thread in the panel: back to the comments.
class BackRow : public Node {
 public:
  explicit BackRow(int px) {
    focusable = true;
    axis = Axis::Row;
    align = Align::Center;
    padding = Insets{18, 14, 18, 14};
    label = add<IconText>(Icon::Back, "Replies", px)->label;
  }
  void drawSelf(Painter& p) override { drawRowState(p, *this, 0); }
  Label* label;
};

std::string repliesText(const std::string& n) {
  return n.empty() ? std::string() : n == "1" ? "1 reply" : n + " replies";
}

}  // namespace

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

// ---------------------------------------------------------------- CommentRow

CommentRow::CommentRow(const media::YtComment& c, float width, const CommentLook& lk, media::Repository* repo)
    : c_(c) {
  focusable = true;
  axis = Axis::Row;
  align = Align::Start;
  gap = lk.gap;
  padding = Insets{lk.padX, 22, lk.padX + 4, 22};
  this->width = width;
  const Theme& th = theme();
  auto* avatar = add<Avatar>();
  avatar->width = avatar->height = lk.avatar;
  avatar->placeholder = th.accentSurface;
  if (!c.avatarFile.empty())
    avatar->setRequest({"file/" + c.avatarFile, c.avatarFile, {}});
  else if (repo && c.avatar.valid())
    avatar->setRequest(repo->image(c.avatar, 88));

  float textW = width - padding.l - padding.r - lk.avatar - gap;
  Node* col = add<Node>();
  col->axis = Axis::Column;
  col->gap = 8;
  col->width = textW;
  if (!c.pinned.empty()) {
    auto* pinned = col->add<IconText>(Icon::Pin, c.pinned, lk.small);
    pinned->label->color = th.textDim;
  }
  Node* head = col->add<Node>();
  head->axis = Axis::Row;
  head->align = Align::Center;
  head->gap = 14;
  std::string author = withoutEmoji(c.author);
  auto* name = head->add<Label>(author.empty() ? std::string("Someone") : author, lk.meta, FontWeight::SemiBold);
  name->accentColor = c.byCreator;  // the video's own channel
  auto* time = head->add<Label>(c.published, lk.small);
  time->color = th.textDim;

  body_ = col->add<Label>(withoutEmoji(c.text), lk.body);
  body_->setWrap(textW, kClampLines);
  body_->lineSpacing = 1.4f;
  body_->setVisible(!body_->text().empty());
  readMore_ = col->add<Label>("Read more", lk.small, FontWeight::SemiBold);
  readMore_->accentColor = true;
  readMore_->setVisible(false);

  if (!c.heart.empty() && lk.compact) {
    auto* heart = col->add<IconText>(Icon::Heart, "from " + c.heart, lk.small);
    heart->label->accentColor = true;
  }
  foot_ = col->add<Node>();
  foot_->axis = Axis::Row;
  foot_->align = Align::Center;
  foot_->gap = lk.compact ? 22 : 30;
  foot_->padding = Insets{0, 6, 0, 0};
  if (!c.likes.empty()) {
    auto* likes = foot_->add<IconText>(Icon::Like, c.likes, lk.small);
    likes->label->color = th.textDim;
  }
  if (!c.heart.empty() && !lk.compact) {
    auto* heart = foot_->add<IconText>(Icon::Heart, "from " + c.heart, lk.small);
    heart->label->accentColor = true;
  }
  if (!c.replies.empty()) {
    std::string n = repliesText(c.replies);
    if (!c.repliesToken.empty()) {
      repliesButton = foot_->add<ActionButton>(Icon::Comment, n, ActionButton::Kind::Pill);
    } else {
      // Kept with a download: the count, without the thread.
      auto* t = foot_->add<IconText>(Icon::Comment, n, lk.small);
      t->label->color = th.textDim;
    }
  }
  foot_->setVisible(!foot_->children.empty());
}

void CommentRow::sync() {
  bool cut = body_->truncated();
  readMore_->setText(expanded_ ? "Show less" : "Read more");
  readMore_->setVisible(cut || expanded_);
}

bool CommentRow::expandable() const { return body_->truncated() || expanded_; }

void CommentRow::toggle() {
  expanded_ = !expanded_;
  body_->setWrap(col()->width, expanded_ ? 0 : kClampLines);
  sync();
}

// A quiet fill and a light ring: the replies button inside stays readable
// while the comment has focus.
void CommentRow::drawSelf(Painter& p) { drawRowState(p, *this, header ? 0.6f : 0.f); }

// ---------------------------------------------------------------- CommentsFeed

CommentsFeed::CommentsFeed(Parts parts, FocusManager& focus, std::function<media::Repository*()> repo)
    : parts_(parts), focus_(focus), repo_(std::move(repo)) {}

CommentsFeed::~CommentsFeed() { *alive_ = false; }

void CommentsFeed::startComments(const std::string& videoId, const media::YtCommentsInfo& info) {
  videoId_ = videoId;
  info_ = info;
  replies_ = false;
  status_ = parts_.list->add<Label>("Loading comments\xE2\x80\xA6", parts_.look.body);
  status_->color = theme().textDim;
  status_->padding = Insets{24, 24, 0, 24};
  if (parts_.sortBar) parts_.sortBar->setVisible(false);
  if (onCount && !info.count.empty()) onCount(info.count);
  setSorts(info.sorts);
  load(firstToken(), true);
}

void CommentsFeed::startReplies(const std::string& videoId, const media::YtComment& parent) {
  videoId_ = videoId;
  replies_ = true;
  parentToken_ = parent.repliesToken;
  // The comment the replies answer, on top, then how many there are.
  media::YtComment top = parent;
  top.repliesToken.clear();
  top.replies.clear();
  addRow(top)->header = true;
  auto* line = parts_.list->add<Label>(repliesText(parent.replies), parts_.look.meta, FontWeight::SemiBold);
  line->color = theme().textDim;
  line->padding = Insets{24, 18, 0, 10};
  line->setVisible(!line->text().empty());
  status_ = parts_.list->add<Label>("Loading replies\xE2\x80\xA6", parts_.look.body);
  status_->color = theme().textDim;
  status_->padding = Insets{24, 24, 0, 24};
  load(parentToken_, false);
}

void CommentsFeed::update() {
  for (auto* row : rows_) row->sync();
  // The next page as the end comes near (by stick or by pointer). Only
  // once the new rows have a place (laid out since they came).
  if (!more_.empty() && !loading_ && !rows_.empty()) {
    Node* last = rows_.back();
    if (last->frame.h > 0 && last->frame.y < parts_.list->frame.bottom() + kLoadAhead) load(more_, false);
  }
}

Node* CommentsFeed::firstRow() const {
  for (auto* row : rows_)
    if (!row->header) return row;
  return rows_.empty() ? nullptr : rows_.front();
}

Node* CommentsFeed::sortNode() const {
  Node* n = nullptr;
  for (size_t i = 0; i < sortButtons_.size() && i < sorts_.size(); ++i)
    if (sortButtons_[i]->visible && (!n || sorts_[i].selected)) n = sortButtons_[i];
  return n;
}

bool CommentsFeed::isSort(const Node* n) const {
  for (auto* b : sortButtons_)
    if (b == n) return true;
  return false;
}

std::string CommentsFeed::firstToken() const {
  if (replies_) return parentToken_;
  for (auto& s : sorts_)
    if (s.selected && !s.token.empty()) return s.token;
  return info_.token;
}

void CommentsFeed::setSorts(const std::vector<media::YtSort>& sorts) {
  Node* bar = parts_.sortBar;
  if (replies_ || !bar || sorts.empty() || (!sortButtons_.empty() && sorts.size() == sorts_.size())) return;
  sorts_ = sorts;
  focus_.forgetWithin(bar);
  for (auto* b : sortButtons_) bar->removeChild(b);
  sortButtons_.clear();
  for (size_t i = 0; i < sorts_.size(); ++i) {
    auto* btn = bar->add<ActionButton>(Icon::None, sorts_[i].label, ActionButton::Kind::Choice);
    btn->setSelected(sorts_[i].selected);
    int idx = int(i);
    btn->onActivate = [this, idx] { pickSort(idx); };
    sortButtons_.push_back(btn);
  }
  bar->setVisible(true);
  bar->invalidateLayout();
}

void CommentsFeed::pickSort(int idx) {
  if (idx < 0 || idx >= int(sorts_.size()) || sorts_[idx].selected || sorts_[idx].token.empty()) return;
  for (size_t i = 0; i < sorts_.size(); ++i) {
    sorts_[i].selected = int(i) == idx;
    sortButtons_[i]->setSelected(sorts_[i].selected);
  }
  clearRows();
  parts_.list->scroll.snap(0);
  load(sorts_[idx].token, false);
}

void CommentsFeed::clearRows() {
  focus_.forgetWithin(parts_.list);
  for (auto* row : rows_) parts_.list->removeChild(row);
  rows_.clear();
  more_.clear();
}

void CommentsFeed::load(const std::string& token, bool firstPage) {
  auto* y = youtube(repo_ ? repo_() : nullptr);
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
  y->comments(videoId_, token, firstPage && !replies_,
              [this, alive, gen, appending](const media::Result<media::YtComments>& res) {
                if (alive.expired() || gen != gen_) return;
                loading_ = false;
                got(res, appending);
              });
}

void CommentsFeed::got(const media::Result<media::YtComments>& res, bool appending) {
  if (!res.ok) {
    more_.clear();
    status_->setText(appending ? "Can't load more: " + res.error
                               : res.error.empty() ? std::string("Can't load comments") : res.error);
    return;
  }
  const media::YtComments& c = res.value;
  if (!c.count.empty() && !replies_ && onCount) onCount(c.count);
  setSorts(c.sorts);
  if (c.saved && parts_.note) {
    parts_.note->setText("Saved with the download: the first page of top comments.");
    parts_.note->setVisible(true);
  }
  if (parts_.sortBar) parts_.sortBar->setVisible(!sortButtons_.empty() && !c.saved);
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
  if (none) status_->setText(!c.message.empty() ? c.message : replies_ ? "No replies" : "No comments yet");
  status_->setVisible(none || !more_.empty());
  if (!none && !more_.empty()) status_->setText("Loading more\xE2\x80\xA6");
  moveStatusLast();
  parts_.list->invalidateLayout();
  // The first comment takes focus when the list opens; after a sort
  // change the sort button keeps it.
  if (focusFirst && first && mayFocus && mayFocus() && (firstLoad_ || !isSort(focus_.focused())))
    focus_.setFocus(first);
  firstLoad_ = false;
}

CommentRow* CommentsFeed::addRow(const media::YtComment& c) {
  auto* row = parts_.list->add<CommentRow>(c, parts_.rowWidth, parts_.look, repo_ ? repo_() : nullptr);
  if (row->repliesButton) {
    media::YtComment copy = c;
    row->repliesButton->onActivate = [this, copy] {
      if (onReplies) onReplies(copy);
    };
  }
  row->onActivate = [this, row] {
    if (row->expandable()) {
      row->toggle();
      parts_.list->invalidateLayout();
    } else if (!row->comment().repliesToken.empty() && onReplies) {
      onReplies(row->comment());
    }
  };
  rows_.push_back(row);
  return row;
}

void CommentsFeed::moveStatusLast() {
  auto& ch = parts_.list->children;
  for (size_t i = 0; i < ch.size(); ++i)
    if (ch[i].get() == status_ && i + 1 != ch.size()) {
      std::unique_ptr<Node> s = std::move(ch[i]);
      ch.erase(ch.begin() + long(i));
      ch.push_back(std::move(s));
      break;
    }
}

// ---------------------------------------------------------------- CommentsPanel

namespace {

constexpr float kMargin = 20;  // transparent texture margin, as on the player's panels
constexpr float kPad = 22;
const CommentLook kPanelLook{48, 23, 21, 19, 18, 18, true};

}  // namespace

CommentsPanel::CommentsPanel(FocusManager& focus, std::function<media::Repository*()> repo)
    : focus_(focus), repo_(std::move(repo)) {
  const Theme& th = theme();
  Node& root = panel.root;
  root.padding = Insets::all(kMargin);
  root.align = Align::Stretch;
  root.axis = Axis::Column;
  box_ = root.add<Box>();
  box_->grow = 1;
  box_->frosted = true;
  box_->radius = th.radiusPanel;
  box_->shadowBlur = 16;
  box_->axis = Axis::Column;
  box_->align = Align::Stretch;
  box_->padding = Insets{kPad, 18, kPad, 18};  // the list stops clear of the round corners
  box_->gap = 10;

  Node* head = box_->add<Node>();
  head->axis = Axis::Row;
  head->align = Align::Center;
  head->gap = 14;
  head->padding = Insets{6, 0, 0, 0};
  head->add<Label>("Comments", look::kRowTitle, FontWeight::SemiBold);
  count_ = head->add<Label>("", kPanelLook.meta, FontWeight::Medium);
  count_->color = th.textDim;
  head->add<Node>()->grow = 1;
  auto* close = head->add<Button>(Icon::Close);
  close->iconSize = 24;
  close->onActivate = [this] {
    if (onClose) onClose();
  };

  rowWidth_ = float(kWidth) - 2 * kMargin - 2 * kPad;
  main_ = box_->add<Node>();
  main_->axis = Axis::Column;
  main_->align = Align::Stretch;
  main_->grow = 1;
  main_->gap = 8;
  sortBar_ = main_->add<Node>();
  sortBar_->axis = Axis::Row;
  sortBar_->gap = 12;
  sortBar_->padding = Insets{4, 2, 0, 6};
  sortBar_->setVisible(false);
  note_ = main_->add<Label>("", kPanelLook.small, FontWeight::Medium);
  note_->setWrap(rowWidth_ - 12, 3);
  note_->lineSpacing = 1.4f;
  note_->color = th.textDim;
  note_->padding = Insets{6, 0, 0, 4};
  note_->setVisible(false);
  list_ = main_->add<ScrollList>();
  list_->align = Align::Stretch;
  list_->gap = 4;
  list_->padding = Insets{0, 4, 0, 40};
  list_->margin = 24;
  panel.root.visible = false;
}

CommentsPanel::~CommentsPanel() {
  focus_.forgetWithin(&panel.root);
  thread_.reset();
  feed_.reset();
}

bool CommentsPanel::contains(const Node* n) const {
  for (; n; n = n->parent)
    if (n == &panel.root) return true;
  return false;
}

void CommentsPanel::open(const media::Item& video, bool takeFocus) {
  std::string id = media::youtubeIdOf(video.id);
  open_ = true;
  takeFocus_ = takeFocus;
  panel.root.setVisible(true);
  if (id == videoId_ && feed_) {
    // The same video: as it was. Focus goes to where the reader left off.
    if (Node* n = takeFocus ? entry() : nullptr) focus_.setFocus(n);
    return;
  }
  closeReplies();
  focus_.forgetWithin(&panel.root);
  feed_.reset();
  list_->clearChildren();
  list_->scroll.snap(0);
  sortBar_->clearChildren();
  sortBar_->setVisible(false);
  note_->setVisible(false);
  count_->setText("");
  videoId_ = id;
  CommentsFeed::Parts parts;
  parts.list = list_;
  parts.rowWidth = rowWidth_;
  parts.look = kPanelLook;
  parts.sortBar = sortBar_;
  parts.note = note_;
  feed_ = std::make_unique<CommentsFeed>(parts, focus_, repo_);
  feed_->onCount = [this](const std::string& n) { count_->setText(n == "1" ? "1 comment" : n + " comments"); };
  feed_->onReplies = [this](const media::YtComment& c) { openReplies(c); };
  feed_->mayFocus = [this] { return open_ && takeFocus_ && (!mayTakeFocus || mayTakeFocus()); };
  feed_->startComments(id, {});
}

void CommentsPanel::close() {
  if (!open_) return;
  open_ = false;
  takeFocus_ = false;
  focus_.forgetWithin(&panel.root);
  panel.root.setVisible(false);
}

void CommentsPanel::openReplies(const media::YtComment& c) {
  if (thread_ || !feed_) return;
  // Remember the comment the replies came from, for the way back.
  repliesFrom_ = nullptr;
  for (auto* row : feed_->rows())
    if (row->comment().id == c.id) repliesFrom_ = row;
  threadBox_ = box_->add<Node>();
  threadBox_->axis = Axis::Column;
  threadBox_->align = Align::Stretch;
  threadBox_->grow = 1;
  threadBox_->gap = 6;
  auto* back = threadBox_->add<BackRow>(kPanelLook.meta);
  std::string author = withoutEmoji(c.author);
  back->label->setText(author.empty() ? std::string("Replies") : "Replies to " + author);
  back->onActivate = [this] { closeReplies(); };
  back_ = back;
  threadList_ = threadBox_->add<ScrollList>();
  threadList_->align = Align::Stretch;
  threadList_->gap = 4;
  threadList_->padding = Insets{0, 4, 0, 40};
  threadList_->margin = 24;
  CommentsFeed::Parts parts;
  parts.list = threadList_;
  parts.rowWidth = rowWidth_;
  parts.look = kPanelLook;
  thread_ = std::make_unique<CommentsFeed>(parts, focus_, repo_);
  thread_->mayFocus = [this] { return open_ && contains(focus_.focused()); };
  thread_->startReplies(videoId_, c);
  // The comment answered holds focus until the replies come.
  focus_.setFocus(thread_->firstRow() ? thread_->firstRow() : back_);
  main_->setVisible(false);
  box_->invalidateLayout();
}

Node* CommentsPanel::entry() const {
  const CommentsFeed* feed = thread_ ? thread_.get() : feed_.get();
  const ScrollList* list = thread_ ? threadList_ : list_;
  if (!feed) return nullptr;
  for (auto* row : feed->rows())
    if (!row->header && row->frame.y >= list->frame.y - 1 && row->frame.y < list->frame.bottom()) return row;
  if (thread_) return back_;
  return feed->sortNode();
}

bool CommentsPanel::closeReplies() {
  if (!thread_) return false;
  bool hadFocus = contains(focus_.focused());
  focus_.forgetWithin(threadBox_);
  thread_.reset();
  box_->removeChild(threadBox_);
  threadBox_ = nullptr;
  threadList_ = nullptr;
  back_ = nullptr;
  main_->setVisible(true);
  box_->invalidateLayout();
  if (hadFocus && repliesFrom_) focus_.setFocus(repliesFrom_);
  repliesFrom_ = nullptr;
  return true;
}

void CommentsPanel::setSeeThrough(bool on) {
  if (on == seeThrough_) return;
  seeThrough_ = on;
  // Blending is in linear light: a little transparency shows a lot.
  box_->fill = theme().panel.withAlpha(on ? 0.86f : 1.f);
  box_->invalidate();
}

void CommentsPanel::fitList(ScrollList* list) {
  // The list takes what the box has left below the rows above it. The
  // box's bottom comes from the panel, not from its frame: a list taller
  // than the room pushes the box past the panel's edge, and measuring from
  // there would keep it there, cut off square at the bottom.
  if (!list || box_->frame.h <= 0) return;
  float bottom = float(panel.height) - kMargin - box_->padding.b;
  float h = std::max(80.f, bottom - list->frame.y);
  if (std::fabs(h - list->maxHeight) > 0.5f) {
    list->maxHeight = h;
    list->invalidateLayout();
  }
}

void CommentsPanel::update() {
  if (!open_) return;
  if (feed_) {
    // Up from the first comment goes to the sort in use.
    if (Node* first = feed_->firstRow()) first->navNext[int(Dir::Up)] = feed_->sortNode();
    feed_->update();
  }
  if (thread_) thread_->update();
  fitList(thread_ ? threadList_ : list_);
}

}  // namespace mt::browse::yt
