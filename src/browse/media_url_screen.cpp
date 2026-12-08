// Media URL: play or download a video by its address, from the downloads
// view. The address comes from the clipboard (desktop) or the keyboard
// (XR has no clipboard). A media file plays as it is; a page (YouTube and
// the other sites yt-dlp knows) goes through yt-dlp, which the page also
// keeps up to date. Without MATINEE_YOUTUBE only media files and HLS or
// DASH playlists work, and the page says so.
#include "browse/screens.h"
#include "media/media_url.h"
#include "ui/keyboard.h"

namespace mt::browse {

using namespace ui;

namespace {

class MediaUrlScreen : public Screen {
 public:
  explicit MediaUrlScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Column;
    root_->align = Align::Center;
    root_->padding = Insets{0, 44, 0, 0};
    root_->gap = 18;
    root_->add<Label>("Media URL", look::kTitle, FontWeight::SemiBold);
#if MATINEE_YOUTUBE
    auto* hint = root_->add<Label>("A YouTube or other video page, or a link to a media file.", look::kBody);
#else
    auto* hint = root_->add<Label>("A link to a media file (.mp4, .mkv, ...) or an HLS or DASH playlist (.m3u8, .mpd).",
                                   look::kBody);
#endif
    hint->color = theme().textDim;
    field_ = root_->add<TextField>("https://");
    field_->width = 1400;
    field_->onChange = [this](const std::string&) { edited(); };

    Node* actions = root_->add<Node>();
    actions->axis = Axis::Row;
    actions->gap = 14;
    actions->padding = Insets{0, 6, 0, 0};
    paste_ = actions->add<ActionButton>(Icon::None, "Paste", ActionButton::Kind::Secondary);
    paste_->onActivate = [this] { paste(true); };
    play_ = actions->add<ActionButton>(Icon::Play, "Play", ActionButton::Kind::Primary);
    play_->onActivate = [this] { go(false); };
    download_ = actions->add<ActionButton>(Icon::Download, "Download", ActionButton::Kind::Secondary);
    download_->onActivate = [this] { go(true); };

    status_ = root_->add<Label>("", look::kBody, FontWeight::Medium);

#if MATINEE_YOUTUBE
    std::vector<std::string> shortcuts{"https://", "www.", ".com", "youtu.be/"};
#else
    std::vector<std::string> shortcuts{"https://", "www.", ".com", ".m3u8"};
#endif
    kb_ = root_->add<Keyboard>(Keyboard::Layout::Url, shortcuts, 80);
    kb_->onText = [this](const std::string& s) { field_->insert(s); };
    kb_->onErase = [this] { field_->erase(); };
    kb_->onClear = [this] { field_->setText(""); };
    kb_->onDone = [this] { b_.focus().setFocus(play_); };
    kb_->setUpTarget(play_);

#if MATINEE_YOUTUBE
    Node* tools = root_->add<Node>();
    tools->axis = Axis::Row;
    tools->align = Align::Center;
    tools->gap = 20;
    tools->padding = Insets{0, 10, 0, 0};
    toolsText_ = tools->add<Label>("", look::kMeta);
    toolsText_->color = theme().textDim;
    update_ = tools->add<ActionButton>(Icon::Download, "Update yt-dlp", ActionButton::Kind::Pill);
    update_->onActivate = [this] {
      if (auto* t = b_.host().mediaTools()) t->update();
    };
    showTools();
#endif
    paste(false);
  }

  Node* initialFocus() override { return field_->text().empty() ? kb_->firstKey() : play_; }
  bool wantsText() const override { return true; }
  void text(const std::string& s) override { field_->insert(s); }
  void erase() override { field_->erase(); }

  void update(float) override {
#if MATINEE_YOUTUBE
    media::MediaTools* t = b_.host().mediaTools();
    if (t && t->version() != toolsVersion_) showTools();
#endif
  }

 private:
  // Fills the field from the clipboard. `asked`: the Paste button, so say
  // when there is nothing to paste.
  void paste(bool asked) {
    std::string clip = b_.host().clipboardText();
    media::MediaUrl u = media::classifyUrl(clip);
    if (u.valid()) {
      field_->setText(u.url);
      setStatus("", false);
    } else if (asked) {
      setStatus(clip.empty() ? "Nothing to paste. Type the address instead." : "The clipboard holds no web address.",
                true);
    }
  }

  void edited() {
    item_ = {};
    looked_.clear();
    if (!busy_) setStatus("", false);
  }

  void setStatus(const std::string& s, bool problem) {
    status_->setText(s);
    status_->color = problem ? theme().textDim : theme().accent;
  }

#if MATINEE_YOUTUBE
  void showTools() {
    media::MediaTools* t = b_.host().mediaTools();
    if (!t) {
      toolsText_->setText("yt-dlp is not available");
      update_->setVisible(false);
      return;
    }
    toolsVersion_ = t->version();
    media::ToolsStatus st = t->status();
    std::string s;
    if (st.updating || st.checking) {
      s = st.message.empty() ? "Checking\xE2\x80\xA6" : st.message;
    } else {
      s = st.ytdlp.found() ? "yt-dlp " + st.ytdlp.version : "yt-dlp is not installed";
      s += st.denoUsable ? "  \xC2\xB7  Deno " + st.deno.version : "  \xC2\xB7  no Deno (YouTube needs it)";
      if (!st.message.empty()) s += "  \xC2\xB7  " + st.message;
    }
    toolsText_->setText(s);
    update_->setLabel(st.ytdlp.found() ? "Update yt-dlp" : "Get yt-dlp");
    update_->setVisible(t->networkAllowed() && !st.updating);
  }
#endif

  // Looks the address up once, then plays or downloads it.
  void go(bool download) {
    media::Repository* r = repo();
    if (!r || busy_) return;
    std::string text = field_->text();
    media::MediaUrl u = media::classifyUrl(text);
    if (!u.valid()) {
      setStatus(text.empty() ? "Type or paste an address first." : "That is not a web address.", true);
      return;
    }
#if !MATINEE_YOUTUBE
    if (u.kind == media::UrlKind::Page) {
      setStatus("That looks like a web page. Only links to a media file or an HLS or DASH playlist work here.", true);
      return;
    }
#endif
    if (looked_ == u.url && !item_.id.empty()) return act(item_, download);
    busy_ = true;
    setStatus("Looking it up\xE2\x80\xA6", false);
    std::weak_ptr<bool> alive = alive_;
    std::string url = u.url;
    r->lookupUrl(url, [this, alive, url, download](const media::Result<media::Item>& res) {
      if (alive.expired()) return;
      busy_ = false;
      if (!res.ok) {
        setStatus(res.error.empty() ? "Could not read that address." : res.error, true);
        return;
      }
      item_ = res.value;
      looked_ = url;
      act(item_, download);
    });
  }

  void act(const media::Item& item, bool download) {
    std::string what = item.channel.empty() ? item.name : item.name + "  \xC2\xB7  " + item.channel;
    if (download) {
      if (auto* r = repo()) r->download(item);
      setStatus("Downloading: " + what, false);
      return;
    }
    setStatus(what, false);
    b_.host().play(item, false);
  }

  TextField* field_ = nullptr;
  Keyboard* kb_ = nullptr;
  ActionButton *paste_ = nullptr, *play_ = nullptr, *download_ = nullptr, *update_ = nullptr;
  Label *status_ = nullptr, *toolsText_ = nullptr;
  media::Item item_;
  std::string looked_;
  uint64_t toolsVersion_ = 0;
  bool busy_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeMediaUrlScreen(Browser& b) { return std::make_unique<MediaUrlScreen>(b); }

}  // namespace mt::browse
