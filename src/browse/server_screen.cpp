// Server: the addresses of Jellyfin and Seerr after sign-in, without
// signing out. Each has its main address and an optional local one; the
// page shows which is in use. Find looks for the Jellyfin server on this
// network (LAN discovery) and fills the local address when it finds the
// same server. A new main address must answer as the same server before it
// is saved; local addresses are used only once they do.
#include "browse/screens.h"
#include "media/server_address.h"
#include "ui/keyboard.h"

namespace mt::browse {

using namespace ui;

namespace {

class ServerScreen : public Screen {
 public:
  explicit ServerScreen(Browser& b) : Screen(b), pool_(1, "mt-server") {}
  ~ServerScreen() override { pool_.clear(); }

  void build() override {
    root_->axis = Axis::Column;
    root_->align = Align::Center;
    root_->padding = Insets{0, 36, 0, 0};
    root_->gap = 14;
    // Title and buttons share a row, so both sections and the keyboard fit
    // on the page when Seerr is linked.
    Node* header = root_->add<Node>();
    header->axis = Axis::Row;
    header->align = Align::Center;
    header->gap = 28;
    header->add<Label>("Server", look::kTitle, FontWeight::SemiBold);
    save_ = header->add<ActionButton>(Icon::Check, "Save", ActionButton::Kind::Primary);
    save_->onActivate = [this] { save(); };
    find_ = header->add<ActionButton>(Icon::Search, "Find", ActionButton::Kind::Secondary);
    find_->onActivate = [this] { find(); };
    a_ = b_.host().addresses();
    jfState_ = section("Jellyfin", jfMain_, jfLocal_, "jellyfin.example.com", "192.168.1.10:8096");
    seerrRow_ = lastSection_;
    seerrState_ = section("Seerr", seerrMain_, seerrLocal_, "seerr.example.com", "192.168.1.10:5055");
    seerrRow_ = lastSection_;
    seerrRow_->setVisible(a_.seerrLinked);
    status_ = root_->add<Label>("", look::kBody, FontWeight::Medium);
    status_->accentColor = true;
    kb_ = root_->add<Keyboard>(Keyboard::Layout::Url, std::vector<std::string>{"http://", "https://", ":8096", ":5055"},
                               80);
    kb_->onText = [this](const std::string& s) { typing_->insert(s); };
    kb_->onErase = [this] { typing_->erase(); };
    kb_->onClear = [this] { typing_->setText(""); };
    kb_->onDone = [this] { save(); };
    kb_->setUpTarget(a_.seerrLinked ? seerrLocal_ : jfLocal_);
    jfMain_->setText(a_.jellyfin);
    jfLocal_->setText(a_.jellyfinLocal);
    seerrMain_->setText(a_.seerr);
    seerrLocal_->setText(a_.seerrLocal);
    target(jfLocal_);
    shownVersion_ = b_.host().addressesVersion();
    showState();
  }

  Node* initialFocus() override { return jfLocal_; }
  bool wantsText() const override { return true; }
  void text(const std::string& s) override { typing_->insert(s); }
  void erase() override { typing_->erase(); }

  void update(float) override {
    uint64_t v = b_.host().addressesVersion();
    if (v == shownVersion_) return;
    shownVersion_ = v;
    a_ = b_.host().addresses();
    showState();
  }

 private:
  // A heading with the address in use, then the two fields side by side.
  Label* section(const char* name, TextField*& main, TextField*& local, const char* mainHint, const char* localHint) {
    Node* sec = root_->add<Node>();
    sec->axis = Axis::Column;
    sec->align = Align::Center;
    sec->gap = 12;
    sec->padding = Insets{0, 8, 0, 0};
    Node* head = sec->add<Node>();
    head->axis = Axis::Row;
    head->align = Align::Center;
    head->gap = 14;
    head->add<Label>(name, look::kBody, FontWeight::SemiBold);
    auto* state = head->add<StateLabel>();
    Node* fields = sec->add<Node>();
    fields->axis = Axis::Row;
    fields->gap = 28;
    auto column = [&](const char* label, const char* hint, TextField*& f) {
      Node* c = fields->add<Node>();
      c->axis = Axis::Column;
      c->align = Align::Center;
      c->gap = 10;
      auto* l = c->add<Label>(label, look::kSmall, FontWeight::Medium);
      l->color = theme().textDim;
      f = c->add<TextField>(hint);
      f->width = 720;
      f->focusable = true;
      f->active = false;
      TextField* self = f;
      f->onActivate = [this, self] { target(self); };
    };
    column("Address", mainHint, main);
    column("Local address", localHint, local);
    lastSection_ = sec;
    stateLabels_.push_back(state);
    return state;
  }

  // The address in use: an icon and one word.
  class StateLabel : public Label {
   public:
    StateLabel() : Label("", look::kBody, FontWeight::Medium) {}
    Icon icon = Icon::None;
    Vec2 measureContent(FontSystem& f) override {
      Vec2 s = Label::measureContent(f);
      return {s.x + 40, std::max(s.y, 32.f)};
    }
    void drawSelf(Painter& p) override {
      drawIcon(p, icon, {frame.x + 14, frame.center().y}, 26, accentColor ? theme().accent : color);
      Rect saved = frame;
      frame.x += 40;
      frame.w -= 40;
      Label::drawSelf(p);
      frame = saved;
    }
  };

  void setState(Label* l, bool linked, bool onLocal) {
    auto* s = static_cast<StateLabel*>(l);
    if (!a_.online) {
      s->icon = Icon::Plane;
      s->setText("Offline");
      s->color = theme().textDim;
      s->accentColor = false;
    } else {
      s->icon = onLocal ? Icon::Home : Icon::Globe;
      s->setText(onLocal ? "Local" : "Public");
      s->color = theme().text;
      s->accentColor = onLocal;
    }
    s->setVisible(linked);
    s->invalidate();
  }

  void showState() {
    setState(jfState_, true, a_.jellyfinOnLocal);
    setState(seerrState_, a_.seerrLinked, a_.seerrOnLocal);
    seerrRow_->setVisible(a_.seerrLinked);
  }

  void target(TextField* f) {
    for (TextField* x : {jfMain_, jfLocal_, seerrMain_, seerrLocal_}) {
      x->active = x == f;
      x->invalidate();
    }
    typing_ = f;
  }

  std::function<void(std::function<void(ServerScreen*)>)> postBack() {
    std::weak_ptr<bool> alive = alive_;
    MainQueue* q = &b_.host().mainQueue();
    ServerScreen* self = this;
    return [alive, q, self](std::function<void(ServerScreen*)> fn) {
      q->post([alive, self, fn] {
        if (!alive.expired()) fn(self);
      });
    };
  }

  void save() {
    if (busy_) return;
    busy_ = true;
    status_->setText("Checking\xE2\x80\xA6");
    BrowserHost::Addresses want = a_;
    want.jellyfin = jfMain_->text();
    want.jellyfinLocal = jfLocal_->text();
    want.seerr = seerrMain_->text();
    want.seerrLocal = seerrLocal_->text();
    auto post = postBack();
    b_.host().setAddresses(want, [post](const std::string& error) {
      post([error](ServerScreen* s) {
        s->busy_ = false;
        s->status_->setText(error.empty() ? "Saved" : error);
      });
    });
  }

  // LAN discovery: the local address of the same server, if one answers.
  void find() {
    if (finding_) return;
    finding_ = true;
    status_->setText("Looking on this network\xE2\x80\xA6");
    std::string id = a_.serverId;
    auto post = postBack();
    pool_.post([post, id] {
      auto found = media::discoverJellyfin(1500);
      std::string address;
      for (auto& f : found)
        if (!id.empty() && f.id == id) address = f.address;
      post([address](ServerScreen* s) {
        s->finding_ = false;
        if (address.empty()) {
          s->status_->setText("None found");
          return;
        }
        s->jfLocal_->setText(address);
        s->target(s->jfLocal_);
        s->status_->setText("Found. Save to use it.");
      });
    });
  }

  TaskPool pool_;
  BrowserHost::Addresses a_;
  uint64_t shownVersion_ = 0;
  TextField *jfMain_ = nullptr, *jfLocal_ = nullptr, *seerrMain_ = nullptr, *seerrLocal_ = nullptr;
  TextField* typing_ = nullptr;
  Label *jfState_ = nullptr, *seerrState_ = nullptr, *status_ = nullptr;
  std::vector<Label*> stateLabels_;
  Node *seerrRow_ = nullptr, *lastSection_ = nullptr;
  ActionButton *save_ = nullptr, *find_ = nullptr;
  Keyboard* kb_ = nullptr;
  bool busy_ = false, finding_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeServerScreen(Browser& b) { return std::make_unique<ServerScreen>(b); }

}  // namespace mt::browse
