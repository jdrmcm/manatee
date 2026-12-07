// A YouTube video's page, laid out like a movie page: the video's picture
// behind, the title, the channel with its picture and subscribers, views,
// date and length, the description, then Play (Resume with progress),
// Start over, Download, Channel and Comments, and a row of related videos.
//
// Download asks yt-dlp for the sizes first and offers them (1080p down to
// 360p); the button then shows the download's state like library pages.
// A failed Play shows why under the buttons, with Update yt-dlp when a
// newer one may help. Offline the page comes from the download, and the
// row holds the channel's other downloads.
#include <cmath>

#include "browse/screens.h"
#include "browse/youtube_look.h"
#include "media/media_url.h"

namespace mt::browse {

using namespace ui;
using media::DownloadState;

namespace {

class Scrim : public Node {
 public:
  void drawSelf(Painter& p) override { p.rect(frame, 0, Color::hex(0x00000099)); }
};

// The channel's picture as a small round image.
class Avatar : public Image {
 public:
  void drawSelf(Painter& p) override {
    radius = frame.w * 0.5f;
    Image::drawSelf(p);
  }
};

std::string percent(float k) { return std::to_string(int(std::floor(clampf(k, 0, 1) * 100))) + "%"; }

class YoutubeVideoScreen : public Screen {
 public:
  YoutubeVideoScreen(Browser& b, media::Item video) : Screen(b), item_(std::move(video)) {}

  void build() override {
    root_->axis = Axis::Stack;
    backdrop_ = root_->add<Backdrop>();
    backdrop_->solidFrom = 820;

    page_ = root_->add<ScrollList>();
    page_->width = 1920;
    page_->maxHeight = 1080;
    page_->align = Align::Stretch;
    page_->scroll.tau = 0.12f;
    page_->margin = 40;

    header_ = page_->add<Node>();
    header_->axis = Axis::Column;
    header_->gap = 18;
    header_->padding = Insets{look::kSide, 120, 0, 20};
    header_->height = 760;
    header_->justify = Align::End;

    title_ = header_->add<Label>("", look::kTitle, FontWeight::SemiBold);
    title_->setWrap(1400, 2);
    title_->lineSpacing = 1.2f;

    Node* channelRow = header_->add<Node>();
    channelRow->axis = Axis::Row;
    channelRow->align = Align::Center;
    channelRow->gap = 16;
    avatar_ = channelRow->add<Avatar>();
    avatar_->width = avatar_->height = 52;
    avatar_->placeholder = Color::hex(0x2A2E35FF);
    channelName_ = channelRow->add<Label>("", look::kBody, FontWeight::SemiBold);
    subscribers_ = channelRow->add<Label>("", look::kMeta);
    subscribers_->color = theme().textDim;

    meta_ = header_->add<MetaRow>();
    overview_ = header_->add<Label>("", look::kBody);
    overview_->setWrap(1100, 4);
    overview_->lineSpacing = 1.42f;
    overview_->color = Color::hex(0xD2D7DEFF);

    Node* actions = header_->add<Node>();
    actions->axis = Axis::Row;
    actions->gap = 18;
    actions->align = Align::Center;
    actions->padding = Insets{0, 14, 0, 0};
    play_ = actions->add<ActionButton>(Icon::Play, "Play", ActionButton::Kind::Primary);
    play_->onActivate = [this] { play(false); };
    restart_ = actions->add<ActionButton>(Icon::Restart, "Start over", ActionButton::Kind::Secondary);
    restart_->onActivate = [this] { play(true); };
    download_ = actions->add<ActionButton>(Icon::Download, "Download", ActionButton::Kind::Secondary);
    download_->onActivate = [this] { downloadPressed(); };
    channel_ = actions->add<ActionButton>(Icon::Grid, "Channel", ActionButton::Kind::Secondary);
    channel_->onActivate = [this] {
      media::Item ch = channelItem_;
      if (ch.id.empty() && !item_.channelId.empty()) {
        ch.kind = media::ItemKind::Channel;
        ch.id = media::youtubeChannelItemId(item_.channelId);
        ch.channelId = item_.channelId;
        ch.name = ch.channel = item_.channel;
        ch.primary = item_.channelThumb;
      }
      if (!ch.id.empty()) b_.openChannel(ch);
    };
    comments_ = actions->add<ActionButton>(Icon::Comment, "Comments", ActionButton::Kind::Secondary);
    comments_->onActivate = [this] { b_.openComments(item_, commentsInfo_); };
    comments_->setVisible(false);
    playInfo_ = actions->add<Label>("", look::kMeta, FontWeight::Medium);
    playInfo_->color = theme().textDim;
    playInfo_->padding = Insets{10, 0, 0, 0};

    // Why Play or a download failed, and what may help.
    problem_ = header_->add<Node>();
    problem_->axis = Axis::Row;
    problem_->align = Align::Center;
    problem_->gap = 18;
    problemText_ = problem_->add<Label>("", look::kBody, FontWeight::Medium);
    problemText_->accentColor = true;
    problemText_->setWrap(1100, 2);
    updateTools_ = problem_->add<ActionButton>(Icon::Download, "Update yt-dlp", ActionButton::Kind::Pill);
    updateTools_->onActivate = [this] {
      if (auto* t = b_.host().mediaTools()) t->update();
    };
    problem_->setVisible(false);

    relatedBox_ = page_->add<Node>();
    relatedBox_->axis = Axis::Column;
    relatedBox_->align = Align::Stretch;
    related_ = yt::makeVideoRow(b_, relatedBox_, "related", "Related", [this] { return &relatedItems_; });
    relatedBox_->setVisible(false);
    page_->add<Node>()->height = 80;

    show(item_);
    load();
  }

  Node* initialFocus() override {
    if (scrim_) return popup_ ? popup_->selectedNode() : nullptr;
    if (play_->visible && play_->enabled) return play_;
    return download_;
  }

  Node* focusRoot() override { return scrim_ ? scrim_ : root_; }

  bool back() override {
    if (scrim_) {
      closePopup();
      return true;
    }
    return false;
  }

  void refresh() override {
    // Progress changed after playing: the page, the row.
    if (auto* y = yt::youtube(repo())) {
      std::vector<media::Item> one = {item_};
      y->apply(one);
      item_.user = one[0].user;
      y->apply(relatedItems_);
      related_.list->rebindAll();
      show(item_);
    }
  }

  void played(const media::Item&) override { refresh(); }

  void update(float dt) override {
    backdrop_->setDim(clampf(page_->scroll.value / 360.f, 0, 1));
    bd_.step(backdrop_);
    syncDownload(dt);
    // A failed Play, from the app.
    std::string err = b_.host().playError(item_.id);
    if (err != playError_) {
      playError_ = err;
      if (!err.empty()) showProblem(err);
    }
    if (media::MediaTools* t = b_.host().mediaTools(); t && problem_->visible && t->version() != toolsVersion_) {
      toolsVersion_ = t->version();
      media::ToolsStatus st = t->status();
      if (st.updating) {
        updateTools_->setVisible(false);
        problemText_->setText(st.message.empty() ? "Updating yt-dlp\xE2\x80\xA6" : st.message);
      } else if (updatingShown_) {
        updatingShown_ = false;
        problemText_->setText(st.message.empty() ? "yt-dlp " + st.ytdlp.version + ". Try again." : st.message);
      }
      updatingShown_ |= st.updating;
    }
    // Back from the related row to the buttons, and down again.
    Node* first = related_.list->built(std::max(0, related_.list->focusedIndex()));
    for (ActionButton* b : {play_, restart_, download_, channel_, comments_}) b->navNext[int(Dir::Down)] = first;
  }

 private:
  void show(const media::Item& it) {
    media::Repository* r = repo();
    // Again when the answer brings other pictures.
    std::string key = it.id + "|" + it.thumb.tag + "|" + it.backdrop.tag;
    if (key != shownBackdrop_) {
      shownBackdrop_ = key;
      bd_.show(backdrop_, r, it);
    }
    title_->setText(it.name);
    if (!it.channel.empty()) channelName_->setText(it.channel);
    channel_->setVisible(!it.channelId.empty() || !channelItem_.id.empty());
    if (it.channelThumb.valid() && r) avatar_->setRequest(r->image(it.channelThumb, 120));
    avatar_->setVisible(it.channelThumb.valid() || avatar_->request().valid());
    std::vector<MetaRow::Part> parts;
    for (const std::string& s : {it.views, it.published})
      if (!s.empty()) parts.push_back({MetaRow::Kind::Text, s});
    if (it.runtime > 0) parts.push_back({MetaRow::Kind::Text, yt::clockText(it.runtime)});
    meta_->setParts(parts);
    overview_->setText(it.overview);
    overview_->setVisible(!it.overview.empty());
    bool resume = it.user.inProgress() && it.runtime > 0;
    play_->setLabel(resume ? "Resume" : "Play");
    play_->setProgress(resume ? float(it.user.position / it.runtime) : -1.f);
    restart_->setVisible(resume);
    playInfo_->setText(resume ? yt::clockText(it.runtime - it.user.position) + " left" : "");
    dlVersion_ = 0;
  }

  void load() {
    auto* y = yt::youtube(repo());
    std::string id = media::youtubeIdOf(item_.id);
    if (!y || id.empty()) return;
    online_ = y->online();
    std::weak_ptr<bool> alive = alive_;
    y->video(id, [this, alive](const media::Result<media::YtVideoPage>& res) {
      if (alive.expired()) return;
      if (!res.ok) {
        // Opened by id and YouTube has nothing: say so where the title goes.
        if (res.final && !res.cached && item_.name.empty()) title_->setText(res.error);
        return;
      }
      const media::YtVideoPage& p = res.value;
      // Keep what the page came with where the answer has nothing (the
      // length, the card picture).
      media::Item v = p.video;
      if (v.runtime <= 0) v.runtime = item_.runtime;
      if (!v.thumb.valid()) v.thumb = item_.thumb;
      if (!v.backdrop.valid()) v.backdrop = item_.backdrop;
      if (v.views.empty()) v.views = item_.views;
      if (v.published.empty()) v.published = item_.published;
      if (v.name.empty()) v.name = item_.name;
      if (!v.channelThumb.valid()) v.channelThumb = item_.channelThumb;
      v.user = p.video.user;
      item_ = v;
      channelItem_ = p.channel;
      if (!channelItem_.views.empty()) subscribers_->setText(channelItem_.views);
      if (!channelItem_.primary.valid()) channelItem_.primary = item_.channelThumb;
      show(item_);
      relatedItems_ = p.related;
      relatedMore_ = p.more;
      showComments(p.comments);
      bool offline = !online_;
      related_.title->setText(offline ? "More downloads from " + (item_.channel.empty() ? std::string("this channel")
                                                                                         : item_.channel)
                                      : "Related");
      relatedBox_->setVisible(!relatedItems_.empty());
      related_.list->setCount(int(relatedItems_.size()));
      related_.list->rebindAll();
    });
  }

  // Online, or offline with the first page kept with the download.
  void showComments(const media::YtCommentsInfo& info) {
    auto* y = yt::youtube(repo());
    if (!y) return;
    if (online_) commentsInfo_ = info;
    bool show = online_ || y->hasSavedComments(media::youtubeIdOf(item_.id));
    comments_->setLabel(commentsInfo_.count.empty() ? "Comments" : "Comments  \xC2\xB7  " + commentsInfo_.count);
    comments_->setVisible(show);
  }

  void play(bool fromStart) {
    problem_->setVisible(false);
    b_.host().play(item_, fromStart);
  }

  void showProblem(const std::string& err) {
    problemText_->setText(err);
    media::MediaTools* t = b_.host().mediaTools();
    bool offer = t && t->networkAllowed() && yt::toolsMayHelp(err) && !t->status().updating;
    media::ToolsStatus st = t ? t->status() : media::ToolsStatus{};
    updateTools_->setLabel(st.ytdlp.found() ? "Update yt-dlp" : "Get yt-dlp");
    updateTools_->setVisible(offer);
    problem_->setVisible(true);
    toolsVersion_ = t ? t->version() : 0;
  }

  // ---- downloads

  void syncDownload(float dt) {
    media::Repository* r = repo();
    if (!r) return;
    if (confirm_ > 0) {
      confirm_ -= dt;
      if (confirm_ <= 0 || !download_->focused) {
        confirm_ = 0;
        dlVersion_ = 0;
      }
    }
    auto* y = yt::youtube(r);
    bool can = y && y->networkAllowed() && y->online();
    uint64_t v = r->downloadsVersion() * 4 + (can ? 1 : 0) + (checking_ ? 2 : 0);
    if (v == dlVersion_) return;
    dlVersion_ = v;
    media::DownloadInfo d = r->downloadInfo(item_);
    // Just finished: the download knows the length and keeps the pictures.
    if (d.state == DownloadState::Done && dl_.state != DownloadState::Done && dl_.state != DownloadState::None) load();
    dl_ = d;
    download_->setVisible(d.state != DownloadState::None || can);
    download_->setSelected(d.state == DownloadState::Done);
    download_->setRing(-1);
    Icon icon = Icon::Download;
    std::string label;
    switch (d.state) {
      case DownloadState::None: label = checking_ ? "Checking sizes\xE2\x80\xA6" : "Download"; break;
      case DownloadState::Queued:
        label = "Queued";
        download_->setRing(d.progress);
        break;
      case DownloadState::Downloading:
        label = percent(d.progress);
        download_->setRing(d.progress);
        break;
      case DownloadState::Paused:
        icon = Icon::Pause;
        label = "Paused";
        download_->setRing(d.progress);
        break;
      case DownloadState::Done: label = "Downloaded"; break;
      case DownloadState::Failed:
        icon = Icon::Warning;
        label = d.error.empty() ? "Retry" : d.error;
        break;
      case DownloadState::Unavailable:
        icon = Icon::Card;
        label = "Card not found";
        break;
    }
    if (confirm_ > 0) {
      icon = Icon::Trash;
      label = "Remove?";
    }
    download_->setIcon(icon);
    download_->setLabel(label);
    // A failed download that a newer yt-dlp may fix.
    if (d.state == DownloadState::Failed && yt::toolsMayHelp(d.error) && !problem_->visible) showProblem(d.error);
  }

  void downloadPressed() {
    media::Repository* r = repo();
    if (!r || checking_) return;
    switch (dl_.state) {
      case DownloadState::None: askQuality(); break;
      case DownloadState::Failed: r->pauseDownload(item_, false); r->downloadVideo(item_, 0); break;
      case DownloadState::Queued:
      case DownloadState::Downloading: r->pauseDownload(item_, true); break;
      case DownloadState::Paused: r->pauseDownload(item_, false); break;
      case DownloadState::Done:
      case DownloadState::Unavailable:
        if (confirm_ > 0) {
          confirm_ = 0;
          r->removeDownload(item_);
        } else {
          confirm_ = 4;
        }
        break;
    }
    dlVersion_ = 0;
  }

  // Sizes from yt-dlp, then a list to pick from.
  void askQuality() {
    media::Repository* r = repo();
    checking_ = true;
    dlVersion_ = 0;
    std::weak_ptr<bool> alive = alive_;
    r->videoQualities(item_, [this, alive](const media::Result<std::vector<media::VideoQuality>>& res) {
      if (alive.expired()) return;
      checking_ = false;
      dlVersion_ = 0;
      std::vector<media::VideoQuality> q = res.value;
      if (!res.ok) {
        // Unavailable videos and missing tools say so; otherwise offer the
        // usual sizes without numbers.
        if (res.error.find("unavailable") != std::string::npos || res.error.find("not installed") != std::string::npos ||
            res.error.find("Members") != std::string::npos || res.error.find("age") != std::string::npos) {
          showProblem(res.error);
          return;
        }
      }
      if (q.empty()) q = {{1080, 0}, {720, 0}, {480, 0}, {360, 0}};
      openQualities(q);
    });
  }

  void openQualities(const std::vector<media::VideoQuality>& q) {
    closePopup();
    std::vector<std::string> opts, details;
    for (auto& x : q) {
      opts.push_back(std::to_string(x.height) + "p");
      std::string d = x.bytes > 0 ? "About " + yt::sizeText(x.bytes) : "";
      if (x.height <= 480) d += d.empty() ? "Smallest files" : ", smaller files";
      details.push_back(d);
    }
    auto* scrim = root_->add<Scrim>();
    scrim->width = 1920;
    scrim->height = 1080;
    scrim->axis = Axis::Stack;
    float x = download_->frame.x, y = download_->frame.bottom() + 14;
    float h = 120 + 92 * float(q.size());
    if (y > 1080 - h) y = std::max(60.f, download_->frame.y - h - 14);
    scrim->padding = Insets{std::min(x, 1920.f - 580), y, 0, 0};
    // Picking destroys the popup that runs the callback: finish next frame.
    popup_ = scrim->add<Popup>("Download", opts, -1, [this, q](int i) {
      std::weak_ptr<bool> alive = alive_;
      b_.host().mainQueue().post([this, alive, q, i] {
        if (alive.expired()) return;
        closePopup();
        if (i >= 0 && i < int(q.size()))
          if (media::Repository* r = repo()) {
            // The large picture too, for the page offline (when YouTube
            // has one).
            media::Item dl = item_;
            if (std::string id = media::youtubeIdOf(dl.id); !dl.backdrop.valid() && !id.empty())
              dl.backdrop = {"web", media::ImageKind::Backdrop, "https://i.ytimg.com/vi/" + id + "/maxresdefault.jpg", 0};
            // The size offered, so the queued row shows it before yt-dlp runs.
            if (q[i].bytes > 0) {
              media::MediaSource src;
              src.size = q[i].bytes;
              dl.sources = {src};
            }
            r->downloadVideo(dl, q[i].height);
          }
        dlVersion_ = 0;
      });
    }, details);
    scrim_ = scrim;
    root_->invalidateLayout();
    b_.focus().setFocus(popup_->selectedNode());
  }

  void closePopup() {
    if (!scrim_) return;
    b_.focus().forgetWithin(scrim_);
    root_->removeChild(scrim_);
    scrim_ = nullptr;
    popup_ = nullptr;
    b_.focus().setFocus(download_);
  }

  media::Item item_, channelItem_;
  Backdrop* backdrop_ = nullptr;
  yt::VideoBackdrop bd_;
  std::string shownBackdrop_;
  ScrollList* page_ = nullptr;
  Node *header_ = nullptr, *problem_ = nullptr, *relatedBox_ = nullptr;
  Label *title_ = nullptr, *channelName_ = nullptr, *subscribers_ = nullptr, *overview_ = nullptr,
        *playInfo_ = nullptr, *problemText_ = nullptr;
  Avatar* avatar_ = nullptr;
  MetaRow* meta_ = nullptr;
  ActionButton *play_ = nullptr, *restart_ = nullptr, *download_ = nullptr, *channel_ = nullptr,
               *comments_ = nullptr, *updateTools_ = nullptr;
  media::YtCommentsInfo commentsInfo_;
  yt::VideoRow related_;
  std::vector<media::Item> relatedItems_;
  std::string relatedMore_, playError_;
  Node* scrim_ = nullptr;
  Popup* popup_ = nullptr;
  media::DownloadInfo dl_;
  uint64_t dlVersion_ = 0, toolsVersion_ = 0;
  float confirm_ = 0;
  bool checking_ = false, online_ = false, updatingShown_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeYoutubeVideoScreen(Browser& b, const media::Item& video) {
  return std::make_unique<YoutubeVideoScreen>(b, video);
}

}  // namespace mt::browse
