// Sign in to YouTube with a TV code (media/youtube_auth.h): the page shows
// the address, the code and a QR code of the address, and asks YouTube at
// the interval it gave until the code is approved, denied or expires.
// Back cancels. Approved returns to the page below.
#include <cmath>

#include "browse/screens.h"
#include "browse/youtube_look.h"
#include "core/log.h"
#include "core/qr.h"
#include "media/youtube_auth.h"

namespace mt::browse {

using namespace ui;

namespace {

// The QR code on a white square with its quiet zone.
class QrView : public Node {
 public:
  void setText(const std::string& s) {
    if (s == text_) return;
    text_ = s;
    code_ = s.empty() ? qr::Code{} : qr::encode(s);
    invalidate();
  }
  void drawSelf(Painter& p) override {
    if (code_.size == 0) {
      p.rect(frame, 18, Color::hex(0x1A1D22FF));
      return;
    }
    p.rect(frame, 18, Color::hex(0xFFFFFFFF));
    int cells = code_.size + 8;  // four modules of quiet zone each side
    float m = std::floor(std::min(frame.w, frame.h) / cells);
    float x0 = std::round(frame.center().x - m * code_.size * 0.5f);
    float y0 = std::round(frame.center().y - m * code_.size * 0.5f);
    Color dark = Color::hex(0x000000FF);
    for (int y = 0; y < code_.size; ++y)
      for (int x = 0; x < code_.size; ++x)
        if (code_.dark(x, y)) p.rect({x0 + x * m, y0 + y * m, m, m}, 0, dark);
  }

 private:
  std::string text_;
  qr::Code code_;
};

class Spinner : public Node {
 public:
  float phase = 0;
  Vec2 measureContent(FontSystem&) override { return {40, 40}; }
  bool animateSelf(float dt) override {
    phase += dt;
    invalidate();
    return true;
  }
  void drawSelf(Painter& p) override { drawSpinner(p, frame.center(), 14, phase, theme().text); }
};

// Keeps frames coming while on (a timer on a page with nothing moving).
class Ticker : public Node {
 public:
  bool on = false;
  bool animateSelf(float) override { return on; }
};

// "https://yt.be/activate" -> "yt.be/activate"
std::string shortUrl(std::string u) {
  for (const char* s : {"https://", "http://"})
    if (u.rfind(s, 0) == 0) u = u.substr(std::string(s).size());
  if (u.rfind("www.", 0) == 0) u = u.substr(4);
  return u;
}

class YoutubeSignInScreen : public Screen {
 public:
  explicit YoutubeSignInScreen(Browser& b) : Screen(b), pool_(1, "mt-ytsignin") {}
  ~YoutubeSignInScreen() override { pool_.clear(); }

  void build() override {
    root_->axis = Axis::Column;
    root_->align = Align::Center;
    root_->padding = Insets{0, 90, 0, 0};
    root_->gap = 54;
    root_->add<Label>("Sign in to YouTube", look::kTitle, FontWeight::SemiBold);

    Node* row = root_->add<Node>();
    row->axis = Axis::Row;
    row->align = Align::Center;
    row->gap = 80;
    qr_ = row->add<QrView>();
    qr_->width = qr_->height = 360;
    Node* text = row->add<Node>();
    text->axis = Axis::Column;
    text->gap = 18;
    text->width = 900;
    auto* step1 = text->add<Label>("On your phone or computer, go to", look::kBody);
    step1->color = theme().textDim;
    url_ = text->add<Label>("yt.be/activate", 64, FontWeight::SemiBold);
    url_->accentColor = true;
    auto* step2 = text->add<Label>("and enter this code", look::kBody);
    step2->color = theme().textDim;
    step2->padding = Insets{0, 18, 0, 0};
    code_ = text->add<Label>("\xE2\x80\xA6", 104, FontWeight::SemiBold);
    Node* wait = text->add<Node>();
    wait->axis = Axis::Row;
    wait->gap = 14;
    wait->align = Align::Center;
    wait->padding = Insets{0, 18, 0, 0};
    spinner_ = wait->add<Spinner>();
    status_ = wait->add<Label>("Getting a code", look::kBody, FontWeight::Medium);
    status_->setWrap(820, 2);

    auto* note = root_->add<Label>(
        "Signing in brings your home feed, subscriptions, Watch Later, playlists and history. Videos still play "
        "without your account.",
        look::kSmall);
    note->color = theme().textDim;
    note->setWrap(1100, 2);
    note->textAlign = Align::Center;

    Node* buttons = root_->add<Node>();
    buttons->axis = Axis::Row;
    buttons->gap = 18;
    newCode_ = buttons->add<ActionButton>(Icon::Restart, "New code", ActionButton::Kind::Secondary);
    newCode_->onActivate = [this] { start(); };
    cancel_ = buttons->add<ActionButton>(Icon::Back, "Cancel", ActionButton::Kind::Secondary);
    cancel_->onActivate = [this] { b_.back(); };
    ticker_ = root_->add<Ticker>();
    start();
  }

  Node* initialFocus() override { return cancel_; }

  void update(float dt) override {
    if (done_ > 0) {
      done_ -= dt;
      if (done_ <= 0) b_.back();
      return;
    }
    if (!polling_) return;
    left_ -= dt;
    if (left_ <= 0) {
      stop("The code expired. Get a new one to try again.");
      return;
    }
    pollIn_ -= dt;
    if (pollIn_ > 0 || pollBusy_) return;
    pollBusy_ = true;
    pollIn_ = float(device_.interval);
    media::YoutubeAuth* auth = authOf();
    if (!auth) return;
    media::DeviceCode c = device_;
    auto post = postBack();
    pool_.post([auth, c, post] {
      std::string error;
      media::oauth::State st = auth->poll(c, error);
      post([st, error](YoutubeSignInScreen* s) { s->onPoll(st, error); });
    });
  }

 private:
  media::YoutubeAuth* authOf() {
    auto* y = yt::youtube(repo());
    return y ? y->auth() : nullptr;
  }

  std::function<void(std::function<void(YoutubeSignInScreen*)>)> postBack() {
    std::weak_ptr<bool> alive = alive_;
    MainQueue* q = &b_.host().mainQueue();
    YoutubeSignInScreen* self = this;
    return [alive, q, self](std::function<void(YoutubeSignInScreen*)> fn) {
      q->post([alive, self, fn] {
        if (!alive.expired()) fn(self);
      });
    };
  }

  void stop(const std::string& why) {
    polling_ = false;
    spinner_->setVisible(false);
    status_->setText(why);
  }

  void start() {
    media::YoutubeAuth* auth = authOf();
    if (!auth) {
      stop("YouTube sign-in is not available here.");
      return;
    }
    polling_ = false;
    ++generation_;
    int gen = generation_;
    code_->setText("\xE2\x80\xA6");
    qr_->setText("");
    spinner_->setVisible(true);
    status_->setText("Getting a code");
    auto post = postBack();
    pool_.post([auth, gen, post] {
      media::DeviceCode c;
      std::string error;
      bool ok = auth->requestCode(c, error);
      post([ok, c, error, gen](YoutubeSignInScreen* s) { s->onCode(gen, ok, c, error); });
    });
  }

  void onCode(int gen, bool ok, const media::DeviceCode& c, const std::string& error) {
    if (gen != generation_) return;
    if (!ok) {
      stop(error.empty() ? "Can't reach YouTube" : error);
      return;
    }
    device_ = c;
    code_->setText(c.userCode);
    url_->setText(shortUrl(c.verificationUrl));
    qr_->setText(c.verificationUrl);
    status_->setText("Waiting for you to approve");
    spinner_->setVisible(true);
    polling_ = true;
    pollBusy_ = false;
    pollIn_ = float(c.interval);
    left_ = float(c.expiresIn);
  }

  void onPoll(media::oauth::State st, const std::string& error) {
    pollBusy_ = false;
    if (!polling_) return;
    using media::oauth::State;
    switch (st) {
      case State::Pending:
        status_->setText(error.empty() ? "Waiting for you to approve" : error + ". Still waiting");
        return;
      case State::SlowDown:
        device_.interval += 5;
        return;
      case State::Approved: {
        polling_ = false;
        spinner_->setVisible(false);
        media::YoutubeAuth* auth = authOf();
        std::string name = auth ? auth->account().name : std::string();
        status_->setText(name.empty() ? "Signed in" : "Signed in as " + name);
        done_ = 1.2f;
        ticker_->on = true;
        return;
      }
      case State::Denied: stop("Sign-in was denied. Get a new code to try again."); return;
      case State::Expired: stop("The code expired. Get a new one to try again."); return;
      default: stop(error.empty() ? "Sign-in failed" : error); return;
    }
  }

  TaskPool pool_;
  QrView* qr_ = nullptr;
  Label *url_ = nullptr, *code_ = nullptr, *status_ = nullptr;
  Spinner* spinner_ = nullptr;
  Ticker* ticker_ = nullptr;
  ActionButton *newCode_ = nullptr, *cancel_ = nullptr;
  bool polling_ = false, pollBusy_ = false;
  float pollIn_ = 0, left_ = 0, done_ = 0;
  int generation_ = 0;
  media::DeviceCode device_;  // the code on show
};

}  // namespace

std::unique_ptr<Screen> makeYoutubeSignInScreen(Browser& b) { return std::make_unique<YoutubeSignInScreen>(b); }

}  // namespace mt::browse
