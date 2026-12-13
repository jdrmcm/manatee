#include "app/panel_host.h"

namespace mt {

HostedPanel* PanelHost::add(ui::Panel* panel, std::unique_ptr<Surface> surface, std::function<ui::Node*()> hitBox,
                            bool modal) {
  auto h = std::make_unique<HostedPanel>();
  h->panel = panel;
  h->surface = std::move(surface);
  h->hitBox = std::move(hitBox);
  h->modal = modal;
  panels_.push_back(std::move(h));
  return panels_.back().get();
}

HostedPanel* PanelHost::find(const ui::Panel* panel) {
  for (auto& h : panels_)
    if (h->panel == panel) return h.get();
  return nullptr;
}

void PanelHost::addLayers(std::vector<Layer>& out) const {
  for (auto& h : panels_) {
    if (!h->shown || !h->surface) continue;
    Layer l;
    l.surface = h->surface.get();
    l.pose = h->pl.pose;
    l.width = h->pl.width;
    l.height = h->pl.height;
    l.interactive = h->interactive && h->panel->root.visible;
    if (ui::Node* box = h->hitBox ? h->hitBox() : nullptr; box && h->panel->width > 0 && h->panel->height > 0) {
      l.hitX = box->frame.x / float(h->panel->width);
      l.hitY = box->frame.y / float(h->panel->height);
      l.hitW = box->frame.w / float(h->panel->width);
      l.hitH = box->frame.h / float(h->panel->height);
    } else if (h->hitBox) {
      l.interactive = false;
    }
    out.push_back(l);
  }
}

void PanelHost::addScopes(std::vector<ui::FocusScope>& out) const {
  for (auto& h : panels_)
    if (h->focusable && h->panel->root.visible)
      out.push_back({&h->panel->root, h->pl.sharedOffset, h->pl.metersPerPx, h->modal});
}

bool PanelHost::project(const HostedPanel& h, const Ray& ray, float& t, Vec2& px) {
  Vec3 n = h.pl.pose.orientation.rotate({0, 0, 1});
  float d = intersectPlane(ray, h.pl.pose.position, n);
  if (d < 0) return false;
  Vec3 local = h.pl.pose.inverseTransform(ray.at(d));
  px = {(local.x / h.pl.width + 0.5f) * h.panel->width, (0.5f - local.y / h.pl.height) * h.panel->height};
  t = d;
  return true;
}

HostedPanel* PanelHost::hit(const Ray& ray, float& bestT, Vec2& bestPx) {
  HostedPanel* best = nullptr;
  bestT = 1e9f;
  for (auto& h : panels_) {
    if (!h->interactive || !h->panel->root.visible) continue;
    ui::Node* box = h->hitBox ? h->hitBox() : &h->panel->root;
    if (!box) continue;
    Vec3 n = h->pl.pose.orientation.rotate({0, 0, 1});
    if (dot(ray.dir, n) >= 0) continue;
    float t;
    Vec2 px;
    if (!project(*h, ray, t, px) || !box->frame.contains(px) || t >= bestT) continue;
    bestT = t;
    bestPx = px;
    best = h.get();
  }
  return best;
}

bool PanelHost::render(Painter& painter, const std::function<void(const RenderTarget&)>& after,
                       const std::function<void(HostedPanel&)>& before) {
  bool drawn = false;
  for (auto& h : panels_) {
    if (!h->surface || !h->shown || !h->panel->root.dirty) continue;
    if (before) before(*h);
    const RenderTarget& t = h->surface->begin();
    t.bind();
    gl::enableSrgbWrite(true);
    h->panel->render(painter);
    gl::enableSrgbWrite(false);
    if (after) after(t);
    h->surface->end();
    drawn = true;
  }
  return drawn;
}

}  // namespace mt
