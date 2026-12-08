// Sign-in: type the server address on the on-screen keyboard, then approve
// a Quick Connect code from another signed-in device. No password typing.
// Advanced adds an optional local address (see media/server_address.h).
// YouTube opens the YouTube tab, which needs no server.
#include <cmath>

#include "browse/screens.h"
#include "core/log.h"
#include "media/jellyfin_repository.h"
#include "media/server_address.h"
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
    Node* fields = urlStep_->add<Node>();
    fields->axis = Axis::Row;
    fields->gap = 28;
    auto column = [&](const char* label, const char* placeholder, TextField*& f) {
      Node* c = fields->add<Node>();
      c->axis = Axis::Column;
      c->align = Align::Center;
      c->gap = 14;
      auto* hint = c->add<Label>(label, look::kBody, FontWeight::Medium);
      hint->color = theme().textDim;
      f = c->add<TextField>(placeholder);
      f->width = 900;
      f->focusable = true;
      TextField* self = f;
      f->onActivate = [this, self] { target(self); };
      return c;
    };
    column("Server address", "jellyfin.example.com", field_);
    localCol_ = column("Local address", "192.168.1.10:8096", local_);
    localCol_->setVisible(false);
    local_->active = false;
    status_ = urlStep_->add<Label>("", look::kBody, FontWeight::Medium);
    status_->accentColor = true;
    Node* more = urlStep_->add<Node>();
    more->axis = Axis::Row;
    more->gap = 18;
    advanced_ = more->add<ActionButton>(Icon::Down, "Advanced", ActionButton::Kind::Secondary);
    advanced_->onActivate = [this] { showAdvanced(!localCol_->visible); };
    find_ = more->add<ActionButton>(Icon::Search, "Find", ActionButton::Kind::Secondary);
    find_->onActivate = [this] { findLocal(); };
    find_->setVisible(false);
#if MATINEE_YOUTUBE
    // YouTube works without a server.
    youtube_ = more->add<ActionButton>(Icon::Play, "YouTube", ActionButton::Kind::Secondary);
    youtube_->onActivate = [this] { b_.openYoutube(); };
    youtube_->setVisible(repo() && repo()->youtube());
#endif
    kb_ = urlStep_->add<Keyboard>(Keyboard::Layout::Url, std::vector<std::string>{"http://", "https://", ":8096"});
    kb_->onText = [this](const std::string& s) { typing_->insert(s); };
    kb_->onErase = [this] { typing_->erase(); };
    kb_->onClear = [this] { typing_->setText(""); };
    kb_->onDone = [this] { probe(); };
    kb_->setUpTarget(advanced_);
    typing_ = field_;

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
    if (urlStep_->visible) typing_->insert(s);
  }
  void erase() override {
    if (urlStep_->visible) typing_->erase();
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

  // The keyboard types into `f`.
  void target(TextField* f) {
    for (TextField* x : {field_, local_}) {
      x->active = x == f;
      x->invalidate();
    }
    typing_ = f;
  }

  void showAdvanced(bool on) {
    localCol_->setVisible(on);
    find_->setVisible(on);
    advanced_->setIcon(on ? Icon::Up : Icon::Down);
    field_->width = local_->width = on ? 720 : 900;
    field_->invalidateLayout();
    if (!on) target(field_);
  }

  // Jellyfin's LAN discovery fills the local address with the first server
  // that answers; it is used only once it proves to be the same server.
  void findLocal() {
    if (finding_) return;
    finding_ = true;
    status_->setText("Looking on this network\xE2\x80\xA6");
    auto post = postBack();
    pool_.post([post] {
      auto found = media::discoverJellyfin(1500);
      post([found](SignInScreen* s) {
        s->finding_ = false;
        if (found.empty()) {
          s->status_->setText("None found");
          return;
        }
        s->status_->setText("Found " + (found[0].name.empty() ? std::string("a server") : found[0].name));
        s->local_->setText(found[0].address);
      });
    });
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
    std::string local = localCol_->visible ? media::normalizeServerUrl(local_->text()) : std::string();
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, info, dev, secret, local, post] {
      media::Session s;
      std::string err;
      bool ok = media::quickConnectFinish(*t, info, dev, secret, s, err);
      s.localUrl = local;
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
  TextField *field_ = nullptr, *local_ = nullptr, *typing_ = nullptr;
  Node* localCol_ = nullptr;
  ActionButton *advanced_ = nullptr, *find_ = nullptr, *youtube_ = nullptr;
  bool finding_ = false;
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
