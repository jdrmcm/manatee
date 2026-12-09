// The UI panels the app shows as their own layers (player controls, quick
// bar, track picker, Up Next). Each has a surface, a world placement, an
// optional box outside of which pointer hits pass through, and a focus
// scope. The app places them each frame; the host turns them into layers,
// focus scopes and pointer hits.
#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "core/math.h"
#include "gfx/painter.h"
#include "scene/layers.h"
#include "ui/focus.h"
#include "ui/panel.h"

namespace mt {

struct PanelPlacement {
  Pose pose;  // world, center of the panel quad
  float width = 0, height = 0;  // meters
  float metersPerPx = 0;
  Vec2 sharedOffset;  // nav plane offset (screen-local meters, y down)
};

struct HostedPanel {
  ui::Panel* panel = nullptr;
  std::unique_ptr<Surface> surface;
  PanelPlacement pl;
  // Visible content; pointer hits outside it pass through. Null: whole panel.
  std::function<ui::Node*()> hitBox;
  bool shown = false;        // in the scene this frame (set by the app)
  bool focusable = false;    // a focus scope this frame
  bool interactive = false;  // takes pointer hits this frame
  bool modal = false;        // focus stays inside while shown
};

class PanelHost {
 public:
  HostedPanel* add(ui::Panel* panel, std::unique_ptr<Surface> surface, std::function<ui::Node*()> hitBox,
                   bool modal = false);
  HostedPanel* find(const ui::Panel* panel);
  std::vector<std::unique_ptr<HostedPanel>>& all() { return panels_; }

  void addLayers(std::vector<Layer>& out) const;
  void addScopes(std::vector<ui::FocusScope>& out) const;
  // Nearest interactive panel whose box the ray hits; `px` in its pixels.
  HostedPanel* hit(const Ray& ray, float& t, Vec2& px);
  // Where the ray meets the panel's plane, in its pixels (for drags that
  // leave the box). False if it misses the plane.
  static bool project(const HostedPanel& h, const Ray& ray, float& t, Vec2& px);
  // Draws shown panels that changed, then runs `after` on each one drawn.
  // True if any was.
  // `before` runs before each one is drawn.
  bool render(Painter& painter, const std::function<void(const RenderTarget&)>& after = {},
              const std::function<void(HostedPanel&)>& before = {});
  void clear() { panels_.clear(); }

 private:
  std::vector<std::unique_ptr<HostedPanel>> panels_;
};

}  // namespace mt
