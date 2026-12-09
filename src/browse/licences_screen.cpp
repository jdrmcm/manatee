// Licences: the program's own licence and NOTICE (what it includes and
// where their source is), built into the binary so they are always there,
// with the address of the source code as text and as a QR code. The stick
// moves a paragraph at a time; a drag scrolls.
#include "browse/screens.h"
#include "licences_text.h"

namespace mt::browse {

using namespace ui;

namespace {

// A paragraph the focus can rest on, so the stick scrolls the text. A bar
// on its left shows where the focus is.
class Paragraph : public Label {
 public:
  Paragraph(const std::string& text, float width) : Label(text, look::kSmall) {
    focusable = true;
    color = theme().textDim;
    setWrap(width, 400);
    padding = Insets{20, 0, 0, 0};
  }
  void drawSelf(Painter& p) override {
    if (focusAnim > 0.01f) p.rect({frame.x, frame.y + 4, 4, frame.h - 8}, 2, theme().accent.withAlpha(focusAnim));
    color = mix(theme().textDim, theme().text, focusAnim);
    Label::drawSelf(p);
  }
};

// Splits a text file into paragraphs at blank lines and list items and
// joins the lines of each, so the page can wrap them to its own width.
std::vector<std::string> paragraphs(const std::string& text) {
  std::vector<std::string> out;
  std::string cur;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t nl = text.find('\n', pos);
    std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    size_t a = line.find_first_not_of(" \t");
    if (a == std::string::npos) {
      if (!cur.empty()) out.push_back(cur);
      cur.clear();
    } else {
      size_t b = line.find_last_not_of(" \t\r");
      std::string words = line.substr(a, b - a + 1);
      // A list item starts a paragraph of its own.
      if (words.rfind("- ", 0) == 0 && !cur.empty()) {
        out.push_back(cur);
        cur.clear();
      }
      cur += (cur.empty() ? "" : " ") + words;
    }
    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

class LicencesScreen : public Screen {
 public:
  explicit LicencesScreen(Browser& b) : Screen(b) {}

  void build() override {
    root_->axis = Axis::Row;
    root_->padding = Insets{look::kSide, 52, look::kSide, 0};
    root_->gap = 80;

    Node* left = root_->add<Node>();
    left->axis = Axis::Column;
    left->gap = 26;
    left->width = 1100;
    left->add<Label>("Licences", look::kTitle, FontWeight::SemiBold);
    list_ = left->add<ScrollList>();
    list_->maxHeight = 1080 - 52 - 26 - 70;
    list_->align = Align::Stretch;
    list_->gap = 18;
    list_->anchor = 0;
    auto section = [&](const char* title, const char* text) {
      auto* h = list_->add<Label>(title, look::kBody, FontWeight::SemiBold);
      h->padding = Insets{20, list_->children.size() > 1 ? 20.f : 0.f, 0, 0};
      for (auto& p : paragraphs(text)) {
        auto* n = list_->add<Paragraph>(p, 1100 - 20);
        if (!first_) first_ = n;
      }
    };
    section("Manatee", licences::kLicense);
    section("What the program includes", licences::kNotice);

    Node* right = root_->add<Node>();
    right->axis = Axis::Column;
    right->align = Align::Center;
    right->gap = 22;
    right->padding = Insets{0, 120, 0, 0};
    auto* qr = right->add<QrView>();
    qr->width = qr->height = 340;
    qr->setText(MANATEE_SOURCE_URL);
    auto* l = right->add<Label>("Source code", look::kBody);
    l->color = theme().textDim;
    auto* url = right->add<Label>(MANATEE_SOURCE_URL, look::kBody, FontWeight::Medium);
    url->accentColor = true;
    url->setWrap(480, 2);
    auto* v = right->add<Label>("manatee " MANATEE_VERSION, look::kSmall);
    v->color = theme().textDim;
  }

  Node* initialFocus() override { return first_; }

 private:
  ScrollList* list_ = nullptr;
  Node* first_ = nullptr;
};

}  // namespace

std::unique_ptr<Screen> makeLicencesScreen(Browser& b) { return std::make_unique<LicencesScreen>(b); }

}  // namespace mt::browse
