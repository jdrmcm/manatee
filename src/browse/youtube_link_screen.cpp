// Link with TV code (media/lounge.h): the page shows the pairing code the
// phone's YouTube app asks for (Settings, Watch on TV, Enter TV code) and
// holds the session with YouTube while it is open, so the phone can join.
// A new code comes every five minutes, as on the YouTube TV app. When a
// phone joins, the page says so and goes back.
#include "browse/screens.h"
#include "browse/youtube_look.h"
#include "core/log.h"

namespace mt::browse {

using namespace ui;

namespace {

constexpr float kCodeEvery = 300;  // seconds a code is shown before the next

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

class Ticker : public Node {
 public:
  bool on = false;
  bool animateSelf(float) override { return on; }
};

class YoutubeLinkScreen : public Screen {
 public:
  explicit YoutubeLinkScreen(Browser& b) : Screen(b), pool_(1, "mt-ytlink") {}
  ~YoutubeLinkScreen() override {
    pool_.clear();
    b_.host().castLinkOpen(false);
  }

  void build() override {
    root_->axis = Axis::Column;
    root_->align = Align::Center;
    root_->padding = Insets{0, 110, 0, 0};
    root_->gap = 50;
    root_->add<Label>("Link with TV code", look::kTitle, FontWeight::SemiBold);

    Node* text = root_->add<Node>();
    text->axis = Axis::Column;
    text->align = Align::Center;
    text->gap = 18;
    auto* step1 = text->add<Label>("In the YouTube app on your phone, tap your picture, then", look::kBody);
    step1->color = theme().textDim;
    auto* path = text->add<Label>("Settings  \xE2\x80\xBA  Watch on TV  \xE2\x80\xBA  Enter TV code", 52,
                                  FontWeight::SemiBold);
    path->accentColor = true;
    auto* step2 = text->add<Label>("and enter this code", look::kBody);
    step2->color = theme().textDim;
    step2->padding = Insets{0, 18, 0, 0};
    code_ = text->add<Label>("\xE2\x80\xA6", 112, FontWeight::SemiBold);
    Node* wait = text->add<Node>();
    wait->axis = Axis::Row;
    wait->gap = 14;
    wait->align = Align::Center;
    wait->padding = Insets{0, 18, 0, 0};
    spinner_ = wait->add<Spinner>();
    status_ = wait->add<Label>("Getting a code", look::kBody, FontWeight::Medium);
    status_->setWrap(1100, 2);

    auto* note = root_->add<Label>(
        "The phone can then send videos here and control them while matinee runs. The phone and the headset "
        "do not need to be on the same network.",
        look::kSmall);
    note->color = theme().textDim;
    note->setWrap(1100, 2);
    note->textAlign = Align::Center;

    Node* buttons = root_->add<Node>();
    buttons->axis = Axis::Row;
    buttons->gap = 18;
    newCode_ = buttons->add<ActionButton>(Icon::Restart, "New code", ActionButton::Kind::Secondary);
    newCode_->onActivate = [this] { start(); };
    done_ = buttons->add<ActionButton>(Icon::Back, "Done", ActionButton::Kind::Secondary);
    done_->onActivate = [this] { b_.back(); };
    ticker_ = root_->add<Ticker>();

    BrowserHost::CastStatus st = b_.host().castStatus();
    phonesAtOpen_ = st.phones;
    linkedAtOpen_ = st.linked;
    b_.host().castLinkOpen(true);
    start();
  }

  Node* initialFocus() override { return done_; }

  void update(float dt) override {
    if (leaving_ > 0) {
      leaving_ -= dt;
      if (leaving_ <= 0) b_.back();
      return;
    }
    if (!busy_ && haveCode_) {
      left_ -= dt;
      if (left_ <= 0) start();
    }
    if (uint64_t v = b_.host().castVersion(); v != shown_) {
      shown_ = v;
      sync();
    }
  }

 private:
  std::function<void(std::function<void(YoutubeLinkScreen*)>)> postBack() {
    std::weak_ptr<bool> alive = alive_;
    MainQueue* q = &b_.host().mainQueue();
    YoutubeLinkScreen* self = this;
    return [alive, q, self](std::function<void(YoutubeLinkScreen*)> fn) {
      q->post([alive, self, fn] {
        if (!alive.expired()) fn(self);
      });
    };
  }

  void start() {
    media::Lounge* lounge = b_.host().lounge();
    if (!lounge || !b_.host().castStatus().available) {
      failed("Linking a phone needs the network.");
      return;
    }
    busy_ = true;
    haveCode_ = false;
    error_.clear();
    ++generation_;
    int gen = generation_;
    code_->setText("\xE2\x80\xA6");
    spinner_->setVisible(true);
    status_->setText("Getting a code");
    auto post = postBack();
    pool_.post([lounge, gen, post] {
      std::string code, error;
      bool ok = lounge->pairingCode(code, error);
      post([ok, code, error, gen](YoutubeLinkScreen* s) { s->onCode(gen, ok, code, error); });
    });
  }

  void failed(const std::string& why) {
    busy_ = false;
    haveCode_ = false;
    error_ = why;
    spinner_->setVisible(false);
    status_->setText(why);
  }

  void onCode(int gen, bool ok, const std::string& code, const std::string& error) {
    if (gen != generation_) return;
    if (!ok) {
      failed((error.empty() ? std::string("Can't reach YouTube") : error) + ". Try New code.");
      return;
    }
    busy_ = false;
    haveCode_ = true;
    left_ = kCodeEvery;
    code_->setText(media::lounge::formatPairingCode(code));
    sync();
  }

  void sync() {
    if (leaving_ > 0) return;
    BrowserHost::CastStatus st = b_.host().castStatus();
    // A phone that was not there when the page opened.
    std::string joined;
    for (auto& p : st.phones)
      if (std::find(phonesAtOpen_.begin(), phonesAtOpen_.end(), p) == phonesAtOpen_.end()) joined = p;
    if (joined.empty() && st.linked && !linkedAtOpen_) joined = "your phone";
    if (!joined.empty()) {
      spinner_->setVisible(false);
      status_->setText("Linked with " + joined + ". Send a video from the YouTube app.");
      leaving_ = 2.5f;
      ticker_->on = true;
      return;
    }
    if (busy_ || !error_.empty() || !haveCode_) return;
    spinner_->setVisible(true);
    if (!st.bound)
      status_->setText(st.error.empty() ? "Connecting to YouTube" : st.error + ". Trying again");
    else
      status_->setText("Waiting for your phone");
  }

  TaskPool pool_;
  Label *code_ = nullptr, *status_ = nullptr;
  Spinner* spinner_ = nullptr;
  Ticker* ticker_ = nullptr;
  ActionButton *newCode_ = nullptr, *done_ = nullptr;
  std::vector<std::string> phonesAtOpen_;
  bool linkedAtOpen_ = false;
  bool busy_ = false, haveCode_ = false;
  std::string error_;
  float left_ = 0, leaving_ = 0;
  int generation_ = 0;
  uint64_t shown_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeYoutubeLinkScreen(Browser& b) { return std::make_unique<YoutubeLinkScreen>(b); }

}  // namespace mt::browse
