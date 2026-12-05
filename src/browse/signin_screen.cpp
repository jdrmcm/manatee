// Sign-in: type the server address on the on-screen keyboard, then approve
// a Quick Connect code from another signed-in device. No password typing.
#include <cmath>

#include "browse/screens.h"
#include "core/log.h"
#include "media/jellyfin_repository.h"
#include "ui/keyboard.h"

namespace mt::browse {

using namespace ui;

namespace {

constexpr double kPollEvery = 3.0;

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

class SignInScreen : public Screen {
 public:
  explicit SignInScreen(Browser& b) : Screen(b), pool_(1, "mt-signin") {}
  ~SignInScreen() override { pool_.clear(); }

  void build() override {
    root_->axis = Axis::Column;
    root_->align = Align::Center;
    root_->padding = Insets{0, 70, 0, 0};
    root_->gap = 26;
    auto* title = root_->add<Label>("Sign in to Jellyfin", look::kTitle, FontWeight::SemiBold);
    (void)title;

    // Step 1: server address.
    urlStep_ = root_->add<Node>();
    urlStep_->axis = Axis::Column;
    urlStep_->align = Align::Center;
    urlStep_->gap = 24;
    auto* hint = urlStep_->add<Label>("Server address", look::kBody, FontWeight::Medium);
    hint->color = theme().textDim;
    field_ = urlStep_->add<TextField>("192.168.1.10:8096");
    field_->width = 900;
    status_ = urlStep_->add<Label>("", look::kBody, FontWeight::Medium);
    status_->color = theme().accent;
    Node* statusRow = status_;
    (void)statusRow;
    kb_ = urlStep_->add<Keyboard>(Keyboard::Layout::Url, std::vector<std::string>{"http://", "https://", ":8096"});
    kb_->onText = [this](const std::string& s) { field_->insert(s); };
    kb_->onErase = [this] { field_->erase(); };
    kb_->onDone = [this] { probe(); };

    // Step 2: Quick Connect code.
    codeStep_ = root_->add<Node>();
    codeStep_->axis = Axis::Column;
    codeStep_->align = Align::Center;
    codeStep_->gap = 30;
    codeStep_->padding = Insets{0, 60, 0, 0};
    server_ = codeStep_->add<Label>("", look::kBody, FontWeight::Medium);
    server_->color = theme().textDim;
    code_ = codeStep_->add<Label>("", 132, FontWeight::SemiBold);
    auto* how = codeStep_->add<Label>(
        // No-break space keeps "Quick Connect" on one line.
        "On a device that is signed in, open Jellyfin, go to Settings, then Quick\xC2\xA0" "Connect, and enter this "
        "code.",
        look::kBody);
    how->setWrap(900, 3);
    how->textAlign = Align::Center;
    how->color = Color::hex(0xD2D7DEFF);
    Node* wait = codeStep_->add<Node>();
    wait->axis = Axis::Row;
    wait->gap = 14;
    wait->align = Align::Center;
    spinner_ = wait->add<Spinner>();
    waitText_ = wait->add<Label>("Waiting for approval", look::kBody, FontWeight::Medium);
    Node* buttons = codeStep_->add<Node>();
    buttons->axis = Axis::Row;
    buttons->gap = 18;
    buttons->padding = Insets{0, 20, 0, 0};
    newCode_ = buttons->add<ActionButton>(Icon::Restart, "New code", ActionButton::Kind::Secondary);
    newCode_->onActivate = [this] { startQuickConnect(); };
    change_ = buttons->add<ActionButton>(Icon::Back, "Change server", ActionButton::Kind::Secondary);
    change_->onActivate = [this] { showUrl(); };
    codeStep_->setVisible(false);
  }

  Node* initialFocus() override { return codeStep_->visible ? static_cast<Node*>(newCode_) : kb_->doneKey(); }
  bool wantsText() const override { return urlStep_->visible; }
  void text(const std::string& s) override {
    if (urlStep_->visible) field_->insert(s);
  }
  void erase() override {
    if (urlStep_->visible) field_->erase();
  }
  bool back() override {
    if (codeStep_->visible) {
      showUrl();
      return true;
    }
    return false;
  }

  void update(float dt) override {
    if (!polling_) return;
    pollIn_ -= dt;
    if (pollIn_ > 0 || pollBusy_) return;
    pollBusy_ = true;
    pollIn_ = kPollEvery;
    std::string url = info_.url, dev = b_.host().deviceId(), secret = secret_;
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, url, dev, secret, post] {
      int r = media::quickConnectPoll(*t, url, dev, secret);
      post([r](SignInScreen* s) { s->onPoll(r); });
    });
  }

 private:
  // Runs `fn` on the main thread if this screen still exists.
  std::function<void(std::function<void(SignInScreen*)>)> postBack() {
    std::weak_ptr<bool> alive = alive_;
    MainQueue* q = &b_.host().mainQueue();
    SignInScreen* self = this;
    return [alive, q, self](std::function<void(SignInScreen*)> fn) {
      q->post([alive, self, fn] {
        if (!alive.expired()) fn(self);
      });
    };
  }

  void probe() {
    if (busy_) return;
    busy_ = true;
    status_->setText("Connecting\xE2\x80\xA6");
    std::string typed = field_->text();
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, typed, post] {
      media::ServerInfo info = media::probeServer(*t, typed);
      post([info](SignInScreen* s) { s->onProbe(info); });
    });
  }

  void onProbe(const media::ServerInfo& info) {
    busy_ = false;
    if (!info.ok) {
      status_->setText(info.error.empty() ? "Server not reachable" : info.error);
      return;
    }
    status_->setText("");
    info_ = info;
    startQuickConnect();
  }

  void startQuickConnect() {
    polling_ = false;
    urlStep_->setVisible(false);
    codeStep_->setVisible(true);
    server_->setText(info_.name.empty() ? info_.url : info_.name);
    code_->setText("\xE2\x80\xA6");
    waitText_->setText("Getting a code");
    spinner_->setVisible(true);
    b_.focus().setFocus(newCode_);
    std::string url = info_.url, dev = b_.host().deviceId();
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, url, dev, post] {
      media::QuickConnectStart qc = media::quickConnectInitiate(*t, url, dev);
      post([qc](SignInScreen* s) { s->onCode(qc); });
    });
  }

  void onCode(const media::QuickConnectStart& qc) {
    if (!qc.ok) {
      code_->setText("");
      waitText_->setText(qc.error);
      spinner_->setVisible(false);
      return;
    }
    spinner_->setVisible(true);
    secret_ = qc.secret;
    std::string c = qc.code;
    if (c.size() == 6) c = c.substr(0, 3) + " " + c.substr(3);
    code_->setText(c);
    waitText_->setText("Waiting for approval");
    polling_ = true;
    pollIn_ = kPollEvery;
  }

  void onPoll(int r) {
    pollBusy_ = false;
    if (!polling_) return;
    LOGD("quick connect poll: %d", r);
    if (r < 0) {
      polling_ = false;
      waitText_->setText("Code expired");
      spinner_->setVisible(false);
      return;
    }
    if (r == 0) return;
    polling_ = false;
    waitText_->setText("Signing in");
    media::ServerInfo info = info_;
    std::string dev = b_.host().deviceId(), secret = secret_;
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, info, dev, secret, post] {
      media::Session s;
      std::string err;
      bool ok = media::quickConnectFinish(*t, info, dev, secret, s, err);
      post([ok, s, err](SignInScreen* self) {
        if (ok)
          self->b_.host().signedIn(s);
        else {
          self->waitText_->setText(err);
          self->spinner_->setVisible(false);
        }
      });
    });
  }

  void showUrl() {
    polling_ = false;
    codeStep_->setVisible(false);
    urlStep_->setVisible(true);
    b_.focus().setFocus(kb_->doneKey());
  }

  TaskPool pool_;
  Node *urlStep_ = nullptr, *codeStep_ = nullptr;
  TextField* field_ = nullptr;
  Keyboard* kb_ = nullptr;
  Label *status_ = nullptr, *server_ = nullptr, *code_ = nullptr, *waitText_ = nullptr;
  Spinner* spinner_ = nullptr;
  ActionButton *newCode_ = nullptr, *change_ = nullptr;
  media::ServerInfo info_;
  std::string secret_;
  bool busy_ = false, polling_ = false, pollBusy_ = false;
  float pollIn_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeSignInScreen(Browser& b) { return std::make_unique<SignInScreen>(b); }

}  // namespace mt::browse
