// Link Seerr: one step after the Jellyfin sign-in, shown once, skippable.
// The address is filled in when it can be guessed. Linking asks Seerr for a
// Jellyfin Quick Connect code and approves it with this app's own Jellyfin
// session, so nobody types a password or approves anything twice. If
// Jellyfin will not take the approval from here, the code shows for
// approving by hand; an API key is the last way in. Advanced adds an
// optional local address (see media/server_address.h).
#include <cmath>

#include "browse/screens.h"
#include "core/log.h"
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

class LinkSeerrScreen : public Screen {
 public:
  explicit LinkSeerrScreen(Browser& b) : Screen(b), pool_(1, "mt-seerr-link") {}
  ~LinkSeerrScreen() override { pool_.clear(); }

  void build() override {
    root_->axis = Axis::Column;
    root_->align = Align::Center;
    root_->padding = Insets{0, 64, 0, 0};
    root_->gap = 20;
    root_->add<Label>("Link Seerr", look::kTitle, FontWeight::SemiBold);
    auto* why = root_->add<Label>(
        "Requests and discovery come from Seerr. Link it once with your Jellyfin account, no password needed.",
        look::kBody);
    why->setWrap(1000, 2);
    why->textAlign = Align::Center;
    why->color = Color::hex(0xD2D7DEFF);

    // Address (also the API key step: same field, other keyboard).
    formStep_ = root_->add<Node>();
    formStep_->axis = Axis::Column;
    formStep_->align = Align::Center;
    formStep_->gap = 20;
    formStep_->padding = Insets{0, 10, 0, 0};
    Node* fields = formStep_->add<Node>();
    fields->axis = Axis::Row;
    fields->gap = 28;
    Node* mainCol = fields->add<Node>();
    mainCol->axis = Axis::Column;
    mainCol->align = Align::Center;
    mainCol->gap = 14;
    hint_ = mainCol->add<Label>("Seerr address", look::kBody, FontWeight::Medium);
    hint_->color = theme().textDim;
    field_ = mainCol->add<TextField>("seerr.example.com");
    field_->width = 900;
    field_->onChange = [this](const std::string&) { edited_ = true; };
    field_->focusable = true;
    field_->onActivate = [this] { target(field_); };
    localCol_ = fields->add<Node>();
    localCol_->axis = Axis::Column;
    localCol_->align = Align::Center;
    localCol_->gap = 14;
    auto* lh = localCol_->add<Label>("Local address", look::kBody, FontWeight::Medium);
    lh->color = theme().textDim;
    local_ = localCol_->add<TextField>("192.168.1.10:5055");
    local_->width = 720;
    local_->active = false;
    local_->focusable = true;
    local_->onActivate = [this] { target(local_); };
    localCol_->setVisible(false);
    typing_ = field_;
    status_ = formStep_->add<Label>("", look::kBody, FontWeight::Medium);
    status_->color = theme().accent;
    Node* buttons = formStep_->add<Node>();
    buttons->axis = Axis::Row;
    buttons->gap = 18;
    link_ = buttons->add<ActionButton>(Icon::None, "Link", ActionButton::Kind::Primary);
    link_->onActivate = [this] { submit(); };
    skip_ = buttons->add<ActionButton>(Icon::None, "Skip", ActionButton::Kind::Secondary);
    skip_->onActivate = [this] { b_.back(); };
    advanced_ = buttons->add<ActionButton>(Icon::Down, "Advanced", ActionButton::Kind::Secondary);
    advanced_->onActivate = [this] { showAdvanced(!localCol_->visible); };
    urlKb_ = formStep_->add<Keyboard>(Keyboard::Layout::Url, std::vector<std::string>{"http://", "https://", ":5055"});
    keyKb_ = formStep_->add<Keyboard>(Keyboard::Layout::Key);
    for (Keyboard* kb : {urlKb_, keyKb_}) {
      kb->onText = [this](const std::string& s) { typing_->insert(s); };
      kb->onErase = [this] { typing_->erase(); };
      kb->onClear = [this] { typing_->setText(""); };
      kb->onDone = [this] { submit(); };
    }
    keyKb_->setVisible(false);
    urlKb_->setUpTarget(link_);
    keyKb_->setUpTarget(link_);

    // Linking.
    workStep_ = root_->add<Node>();
    workStep_->axis = Axis::Row;
    workStep_->gap = 14;
    workStep_->align = Align::Center;
    workStep_->padding = Insets{0, 120, 0, 0};
    workStep_->add<Spinner>();
    workText_ = workStep_->add<Label>("Linking", look::kBody, FontWeight::Medium);
    workStep_->setVisible(false);

    // Approving by hand.
    codeStep_ = root_->add<Node>();
    codeStep_->axis = Axis::Column;
    codeStep_->align = Align::Center;
    codeStep_->gap = 26;
    codeStep_->padding = Insets{0, 40, 0, 0};
    codeNote_ = codeStep_->add<Label>("", look::kBody, FontWeight::Medium);
    codeNote_->color = theme().accent;
    code_ = codeStep_->add<Label>("", 132, FontWeight::SemiBold);
    auto* how = codeStep_->add<Label>(
        "On a device that is signed in, open Jellyfin, go to Settings, then Quick\xC2\xA0"
        "Connect, and enter this code.",
        look::kBody);
    how->setWrap(900, 3);
    how->textAlign = Align::Center;
    how->color = Color::hex(0xD2D7DEFF);
    Node* wait = codeStep_->add<Node>();
    wait->axis = Axis::Row;
    wait->gap = 14;
    wait->align = Align::Center;
    codeSpinner_ = wait->add<Spinner>();
    waitText_ = wait->add<Label>("Waiting for approval", look::kBody, FontWeight::Medium);
    Node* cb = codeStep_->add<Node>();
    cb->axis = Axis::Row;
    cb->gap = 18;
    cb->padding = Insets{0, 20, 0, 0};
    newCode_ = cb->add<ActionButton>(Icon::Restart, "New code", ActionButton::Kind::Secondary);
    newCode_->onActivate = [this] { manualCode(); };
    useKey_ = cb->add<ActionButton>(Icon::None, "Use API key", ActionButton::Kind::Secondary);
    useKey_->onActivate = [this] { showKey(""); };
    auto* skip2 = cb->add<ActionButton>(Icon::None, "Skip", ActionButton::Kind::Secondary);
    skip2->onActivate = [this] { b_.back(); };
    codeStep_->setVisible(false);

    // Address: the best guess now, then the first one that answers.
    addresses_ = b_.host().seerrAddresses();
    if (!addresses_.empty()) setField(addresses_[0]);
    if (addresses_.size() > 1) findAddress();
  }

  Node* initialFocus() override {
    if (codeStep_->visible) return newCode_;
    if (formStep_->visible) return link_;
    return nullptr;
  }
  bool wantsText() const override { return formStep_->visible; }
  void text(const std::string& s) override {
    if (formStep_->visible) typing_->insert(s);
  }
  void erase() override {
    if (formStep_->visible) typing_->erase();
  }
  bool back() override {
    // From the key or code step, back to the address; from there, leave.
    if (codeStep_->visible || keyMode_) {
      showAddress("");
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
    std::string url = server_.url, secret = secret_;
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, url, secret, post] {
      int r = media::seerrQuickConnectCheck(*t, url, secret);
      post([r](LinkSeerrScreen* s) { s->onPoll(r); });
    });
  }

 private:
  std::function<void(std::function<void(LinkSeerrScreen*)>)> postBack() {
    std::weak_ptr<bool> alive = alive_;
    MainQueue* q = &b_.host().mainQueue();
    LinkSeerrScreen* self = this;
    return [alive, q, self](std::function<void(LinkSeerrScreen*)> fn) {
      q->post([alive, self, fn] {
        if (!alive.expired()) fn(self);
      });
    };
  }

  void setField(const std::string& url) {
    std::string shown = url;
    if (shown.rfind("https://", 0) == 0) shown = shown.substr(8);
    field_->setText(shown);
    edited_ = false;
  }

  // Tries the guesses in order (status only, no session) and fills in the
  // first that answers, unless the user has typed something.
  void findAddress() {
    std::vector<std::string> list = addresses_;
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, list, post] {
      for (auto& url : list) {
        media::SeerrServer s = media::probeSeerr(*t, url);
        if (s.ok) {
          post([url](LinkSeerrScreen* self) {
            if (!self->edited_ && !self->busy_) self->setField(url);
          });
          return;
        }
      }
    });
  }

  void submit() {
    if (busy_) return;
    if (keyMode_) return submitKey();
    busy_ = true;
    status_->setText("");
    showWorking("Linking");
    std::string typed = field_->text();
    const media::Session* jf = b_.host().jellyfinSession();
    media::Session session = jf ? *jf : media::Session{};
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, typed, session, post] {
      media::SeerrServer server = media::probeSeerr(*t, typed);
      if (!server.ok) {
        post([server](LinkSeerrScreen* s) { s->failed(server.error); });
        return;
      }
      if (!server.quickConnect || !session.valid()) {
        post([server](LinkSeerrScreen* s) {
          s->server_ = server;
          s->busy_ = false;
          s->showKey("This Seerr has no Quick Connect. Use an API key.");
        });
        return;
      }
      media::SeerrSession out;
      media::SeerrCode code;
      std::string error;
      bool ok = media::linkSeerr(*t, server, session, out, error, &code);
      post([ok, out, code, error, server](LinkSeerrScreen* s) {
        s->server_ = server;
        s->busy_ = false;
        if (ok) return s->linked(out);
        LOGW("seerr: link failed (%s)", error.c_str());
        // Jellyfin would not take the approval from here: approve by hand.
        if (code.ok) return s->showCode(code, "Approve this code to link Seerr");
        s->failed(error);
      });
    });
  }

  void manualCode() {
    if (busy_) return;
    busy_ = true;
    polling_ = false;
    code_->setText("\xE2\x80\xA6");
    waitText_->setText("Getting a code");
    std::string url = server_.url;
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, url, post] {
      media::SeerrCode code = media::seerrQuickConnectInitiate(*t, url);
      post([code](LinkSeerrScreen* s) {
        s->busy_ = false;
        if (!code.ok) {
          s->waitText_->setText(code.error);
          s->codeSpinner_->setVisible(false);
          return;
        }
        s->showCode(code, "");
      });
    });
  }

  void showCode(const media::SeerrCode& code, const std::string& note) {
    formStep_->setVisible(false);
    workStep_->setVisible(false);
    codeStep_->setVisible(true);
    codeNote_->setText(note);
    codeNote_->setVisible(!note.empty());
    std::string c = code.code;
    if (c.size() == 6) c = c.substr(0, 3) + " " + c.substr(3);
    code_->setText(c);
    secret_ = code.secret;
    waitText_->setText("Waiting for approval");
    codeSpinner_->setVisible(true);
    polling_ = true;
    pollIn_ = kPollEvery;
    b_.focus().setFocus(newCode_);
  }

  void onPoll(int r) {
    pollBusy_ = false;
    if (!polling_) return;
    if (r < 0) {
      polling_ = false;
      waitText_->setText("Code expired");
      codeSpinner_->setVisible(false);
      return;
    }
    if (r == 0) return;
    polling_ = false;
    waitText_->setText("Linking");
    media::SeerrServer server = server_;
    std::string secret = secret_;
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, server, secret, post] {
      media::SeerrSession out;
      std::string error;
      bool ok = media::seerrQuickConnectFinish(*t, server, secret, out, error);
      post([ok, out, error](LinkSeerrScreen* s) {
        if (ok) return s->linked(out);
        s->waitText_->setText(error);
        s->codeSpinner_->setVisible(false);
      });
    });
  }

  void submitKey() {
    busy_ = true;
    status_->setText("");
    showWorking("Checking the key");
    std::string key = field_->text();
    media::SeerrServer server = server_;
    const media::Session* jf = b_.host().jellyfinSession();
    std::string jfUser = jf ? jf->userId : "";
    net::Transport* t = &b_.host().transport();
    auto post = postBack();
    pool_.post([t, key, server, jfUser, post] {
      media::SeerrSession out;
      std::string error;
      bool ok = media::seerrApiKeyLink(*t, server, key, jfUser, out, error);
      post([ok, out, error](LinkSeerrScreen* s) {
        s->busy_ = false;
        if (ok) return s->linked(out);
        s->showKey(error);
      });
    });
  }

  void linked(const media::SeerrSession& linkedSession) {
    polling_ = false;
    showWorking("Linked");
    media::SeerrSession s = linkedSession;
    s.localUrl = media::normalizeServerUrl(local_->text());
    b_.host().seerrLinked(s);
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
    advanced_->setIcon(on ? Icon::Up : Icon::Down);
    field_->width = on ? 720 : 900;
    field_->invalidateLayout();
    if (!on) target(field_);
  }

  void failed(const std::string& error) {
    busy_ = false;
    showAddress(error.empty() ? "Could not link Seerr" : error);
  }

  void showWorking(const std::string& text) {
    workText_->setText(text);
    formStep_->setVisible(false);
    codeStep_->setVisible(false);
    workStep_->setVisible(true);
    b_.focus().setFocus(nullptr);
  }

  void showAddress(const std::string& error) {
    polling_ = false;
    if (keyMode_) {
      keyMode_ = false;
      setField(server_.url.empty() ? address_ : server_.url);
    }
    hint_->setText("Seerr address");
    advanced_->setVisible(true);
    urlKb_->setVisible(true);
    keyKb_->setVisible(false);
    urlKb_->setUpTarget(link_);
    keyKb_->setUpTarget(link_);
    status_->setText(error);
    workStep_->setVisible(false);
    codeStep_->setVisible(false);
    formStep_->setVisible(true);
    b_.focus().setFocus(link_);
  }

  void showKey(const std::string& note) {
    polling_ = false;
    if (!keyMode_) {
      address_ = field_->text();
      keyMode_ = true;
      field_->setText("");
    }
    hint_->setText("Seerr API key (Seerr settings, General)");
    showAdvanced(false);
    advanced_->setVisible(false);
    status_->setText(note);
    urlKb_->setVisible(false);
    keyKb_->setVisible(true);
    workStep_->setVisible(false);
    codeStep_->setVisible(false);
    formStep_->setVisible(true);
    b_.focus().setFocus(keyKb_->firstKey());
  }

  TaskPool pool_;
  Node *formStep_ = nullptr, *workStep_ = nullptr, *codeStep_ = nullptr;
  Label *hint_ = nullptr, *status_ = nullptr, *workText_ = nullptr, *codeNote_ = nullptr, *code_ = nullptr,
        *waitText_ = nullptr;
  TextField *field_ = nullptr, *local_ = nullptr, *typing_ = nullptr;
  Node* localCol_ = nullptr;
  ActionButton* advanced_ = nullptr;
  Keyboard *urlKb_ = nullptr, *keyKb_ = nullptr;
  ActionButton *link_ = nullptr, *skip_ = nullptr, *newCode_ = nullptr, *useKey_ = nullptr;
  Spinner* codeSpinner_ = nullptr;
  std::vector<std::string> addresses_;
  media::SeerrServer server_;
  std::string secret_, address_;
  bool busy_ = false, edited_ = false, keyMode_ = false, polling_ = false, pollBusy_ = false;
  float pollIn_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeLinkSeerrScreen(Browser& b) { return std::make_unique<LinkSeerrScreen>(b); }

}  // namespace mt::browse
