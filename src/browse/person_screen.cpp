// A person's page: photo, name, what they are known for, birth and death
// with their age, biography and links; then their films and shows in the
// library (newest first, with their part in each) and, with Seerr linked,
// the rest of their work, where titles not in the library can be asked
// for. Back returns to the title they were opened from.
#include "browse/detail_parts.h"
#include "browse/screens.h"
#include "media/item_facts.h"

namespace mt::browse {

using namespace ui;

namespace {

constexpr float kPhotoW = 300, kPhotoH = 450, kTextW = 1180;

class PersonScreen : public Screen {
 public:
  PersonScreen(Browser& b, media::Person person, media::ImageRef backdrop)
      : Screen(b), person_(std::move(person)), backdropRef_(std::move(backdrop)) {
    item_.id = person_.id;
    item_.kind = media::ItemKind::Person;
    item_.name = person_.name;
    item_.primary = person_.image;
  }

  void build() override {
    root_->axis = Axis::Stack;
    backdrop_ = root_->add<Backdrop>();
    backdrop_->solidFrom = 700;
    backdrop_->setDim(1);
    if (repo() && backdropRef_.valid()) backdrop_->show(repo()->image(backdropRef_, 1920));

    page_ = root_->add<ScrollList>();
    page_->width = 1920;
    page_->maxHeight = 1080;
    page_->align = Align::Stretch;
    page_->scroll.tau = 0.12f;
    page_->margin = 40;

    Node* head = page_->add<Node>();
    head->axis = Axis::Row;
    head->gap = 64;
    head->padding = Insets{look::kSide, 120, look::kSide, 36};
    head->revealTarget = true;
    photo_ = head->add<Image>();
    photo_->width = kPhotoW;
    photo_->height = kPhotoH;
    photo_->radius = theme().radiusCard;
    photo_->focus = {0.5f, 0.2f};
    Node* text = head->add<Node>();
    text->axis = Axis::Column;
    text->gap = 14;
    text->width = kTextW;
    text->padding = Insets{0, 18, 0, 0};
    name_ = text->add<Label>(person_.name, look::kTitle, FontWeight::SemiBold);
    name_->setWrap(kTextW, 2);
    facts_ = text->add<MetaRow>();
    facts_->dots = true;
    born_ = text->add<Label>("", look::kMeta);
    born_->color = Color::hex(0xD3D8DFFF);
    born_->setWrap(kTextW, 2);
    bio_ = text->add<Label>("", look::kBody);
    bio_->setWrap(kTextW, 7);
    bio_->lineSpacing = 1.42f;
    bio_->color = Color::hex(0xD2D7DEFF);
    bio_->padding = Insets{0, 8, 0, 0};
    links_ = text->add<Node>();
    links_->axis = Axis::Row;
    links_->gap = 28;
    links_->padding = Insets{0, 18, 0, 0};

    auto row = [this](CardRow* r, const std::string& title, bool requestable) {
      *r = addCardRow(page_, title, Card::Style::Poster, kRowPoster, 28.f, [this, r, requestable](Card* c, int i) {
        if (i >= int(r->items.size())) return c->bindPlaceholder();
        c->markRequestable = requestable;
        c->bindItem(r->items[i], repo());
        media::Item target = openTarget(r->items[i]);
        c->onActivate = [this, target] { b_.openItem(target); };
      });
    };
    row(&library_, "In Your Library", false);
    row(&more_, "More from " + person_.name, true);
    page_->add<Node>()->height = 80;

    showPerson();
    load();
  }

  Node* initialFocus() override {
    if (scrim_) return popup_ ? popup_->closeButton() : nullptr;
    if (library_.box->visible)
      if (Node* n = library_.list->built(std::max(0, library_.list->focusedIndex()))) return n;
    if (more_.box->visible)
      if (Node* n = more_.list->built(std::max(0, more_.list->focusedIndex()))) return n;
    return links_->children.empty() ? nullptr : links_->children[0].get();
  }

  Node* focusRoot() override { return scrim_ ? scrim_ : root_; }

  bool back() override {
    if (!scrim_) return false;
    closePopup();
    return true;
  }

  void update(float) override {
    // Focus lands on the first card once one is built.
    if (!focused_ && !scrim_)
      if (Node* n = initialFocus(); n && n->shown()) {
        b_.focus().setFocus(n);
        focused_ = true;
      }
  }

 private:
  void load() {
    media::Repository* r = repo();
    if (!r) return;
    std::weak_ptr<bool> alive = alive_;
    r->person(person_, [this, alive](const media::Result<media::Item>& res) {
      if (alive.expired() || !res.ok) return;
      media::Item it = res.value;
      if (!it.primary.valid()) it.primary = person_.image;
      if (it.name.empty()) it.name = person_.name;
      item_ = it;
      showPerson();
      loadCredits();
    });
    r->personItems(item_, [this, alive](const media::Result<std::vector<media::Item>>& res) {
      if (alive.expired() || !res.ok) return;
      mine_ = res.value;
      library_.set(mine_);
      filterMore();
    });
  }

  // Seerr's filmography, once the person's TMDB id is known.
  void loadCredits() {
    media::Repository* r = repo();
    if (!r || askedCredits_ || item_.tmdbId.empty() || !r->canRequest()) return;
    askedCredits_ = true;
    std::weak_ptr<bool> alive = alive_;
    r->personCredits(item_, [this, alive](const media::Result<std::vector<media::Item>>& res) {
      if (alive.expired() || !res.ok) return;
      credits_ = res.value;
      filterMore();
    });
  }

  // What is not already in the library row.
  void filterMore() {
    using media::RequestStatus;
    std::vector<media::Item> out;
    for (auto& c : credits_) {
      bool have = !c.request.libraryId.empty() &&
                  (c.request.status == RequestStatus::Available || c.request.status == RequestStatus::Partial);
      for (auto& m : mine_) have |= !m.tmdbId.empty() && m.tmdbId == c.tmdbId && m.kind == c.kind;
      if (!have) out.push_back(c);
    }
    more_.set(std::move(out));
  }

  void showPerson() {
    media::Repository* r = repo();
    const media::Item& it = item_;
    if (r && it.primary.valid()) photo_->setRequest(r->image(it.primary, look::bucketWidth(kPhotoW * 1.2f)));
    name_->setText(it.name);
    more_.title->setText("More from " + it.name);

    using K = MetaRow::Kind;
    std::vector<MetaRow::Part> parts;
    std::string known = it.details.department;
    if (known.empty()) known = person_.type == "GuestStar" ? "Acting" : person_.type == "Actor" ? "Acting" : person_.type;
    if (!known.empty()) parts.push_back({K::Text, known});
    std::string born = it.premiereDate.substr(0, 10), died = it.endDate.substr(0, 10);
    int age = media::yearsBetween(born, died.empty() ? media::todayIso() : died);
    if (age >= 0 && died.empty()) parts.push_back({K::Text, "Age " + std::to_string(age)});
    facts_->setParts(std::move(parts));
    facts_->setVisible(!facts_->empty());

    std::string line;
    if (std::string b = media::dateText(born, true); !b.empty()) {
      line = "Born " + b;
      if (!it.details.birthPlace.empty()) line += " in " + it.details.birthPlace;
    } else if (!it.details.birthPlace.empty()) {
      line = "Born in " + it.details.birthPlace;
    }
    if (std::string d = media::dateText(died, true); !d.empty()) {
      line += (line.empty() ? "Died " : ". Died ") + d;
      if (age >= 0) line += ", aged " + std::to_string(age);
    }
    born_->setText(line);
    born_->setVisible(!line.empty());
    bio_->setText(it.overview);
    bio_->setVisible(!it.overview.empty());

    std::vector<std::pair<std::string, std::string>> links;
    if (!it.details.imdbId.empty()) links.push_back({"IMDb", imdbUrl(it.details.imdbId)});
    if (std::string t = tmdbUrl(it); !t.empty()) links.push_back({"TMDB", t});
    if (links != shownLinks_) {
      shownLinks_ = links;
      b_.focus().forgetWithin(links_);
      links_->clearChildren();
      for (auto& [n, u] : links) {
        auto* tile = links_->add<LinkTile>(n, u);
        tile->onActivate = [this, tile] { openLink(tile); };
      }
    }
  }

  void openLink(LinkTile* tile) {
    closePopup();
    auto* scrim = root_->add<PageScrim>();
    scrim->width = 1920;
    scrim->height = 1080;
    scrim->axis = Axis::Stack;
    scrim->align = Align::Center;
    scrim->justify = Align::Center;
    popup_ = scrim->add<LinkPopup>(tile->name(), tile->url());
    returnTo_ = tile;
    popup_->onClose = [this] {
      std::weak_ptr<bool> alive = alive_;
      b_.host().mainQueue().post([this, alive] {
        if (!alive.expired()) closePopup();
      });
    };
    scrim_ = scrim;
    root_->invalidateLayout();
    b_.focus().setFocus(popup_->closeButton());
  }

  void closePopup() {
    if (!scrim_) return;
    Node* back = returnTo_;
    b_.focus().forgetWithin(scrim_);
    root_->removeChild(scrim_);
    scrim_ = nullptr;
    popup_ = nullptr;
    returnTo_ = nullptr;
    if (back) b_.focus().setFocus(back);
  }

  media::Person person_;
  media::ImageRef backdropRef_;
  media::Item item_;
  Backdrop* backdrop_ = nullptr;
  ScrollList* page_ = nullptr;
  Image* photo_ = nullptr;
  Label *name_ = nullptr, *born_ = nullptr, *bio_ = nullptr;
  MetaRow* facts_ = nullptr;
  Node* links_ = nullptr;
  std::vector<std::pair<std::string, std::string>> shownLinks_;
  CardRow library_, more_;
  std::vector<media::Item> mine_, credits_;
  bool askedCredits_ = false, focused_ = false;
  Node* scrim_ = nullptr;
  LinkPopup* popup_ = nullptr;
  Node* returnTo_ = nullptr;
};

}  // namespace

std::unique_ptr<Screen> makePersonScreen(Browser& b, const media::Person& person, const media::ImageRef& backdrop) {
  return std::make_unique<PersonScreen>(b, person, backdrop);
}

}  // namespace mt::browse
