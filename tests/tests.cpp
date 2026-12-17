// A few fast checks: screen math, config round trip, focus navigation,
// Jellyfin JSON mapping, the repository's cache-then-refresh answers,
// audio and subtitle choice, the browser's page stack,
// virtual list scrolling, the store migration, volume listing, the download
// queue (range resume, pause, restart, no space), the sync rule, Seerr
// JSON mapping, request states and the merged search, the head stabiliser
// and plane mode follow, the pinned placement and mode switches, the comments
// panel's place beside or over the screen, the accent
// options, small input and playback rules, and videos by address (URLs,
// yt-dlp and Deno handling, subprocesses), background downloads (the
// queue lock and hand over, charger detection, settings), casting from
// the Jellyfin apps (messages, queue, track numbers, the session), and
// AirPlay (UxPlay's lines, the session, the relay and the receiver on
// local sockets and a stand-in program), and media buttons (on private
// D-Bus daemons with a stand-in for BlueZ). No network, no GPU.
#include <dbus/dbus.h>
#include <sqlite3.h>
#include <turbojpeg.h>
#include <zlib.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <signal.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <sys/un.h>

#include <condition_variable>
#include <deque>
#include <fstream>
#include <sstream>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/config.h"
#include "core/paths.h"
#include "core/tasks.h"
#include "core/process.h"
#include "media/jellyfin_api.h"
#include "media/item_facts.h"
#include "media/media_url.h"
#if MANATEE_YOUTUBE
#include "media/media_tools.h"
#include "media/ytdlp.h"
#include "media/innertube.h"
#include "media/youtube_repository.h"
#include "media/youtube_auth.h"
#include "media/lounge.h"
#endif
#include "media/jellyfin_remote.h"
#include "media/airplay.h"
#include "media/dnssd_shim.h"
#include "media/mdns.h"
#include "media/mpris.h"
#include "core/qr.h"
#include "media/background.h"
#include "media/downloads.h"
#include "media/jellyfin_repository.h"
#include "media/library_repository.h"
#include "media/offline_repository.h"
#include "media/offline_store.h"
#include "media/playback_session.h"
#include "media/seerr_api.h"
#include "media/server_address.h"
#include "media/session.h"
#include "media/sync.h"
#include "media/tracks.h"
#include "browse/browser.h"
#if MANATEE_YOUTUBE
#include "browse/youtube_comments.h"
#endif
#include "net/http.h"
#include "media/volumes.h"
#include "media/local_files.h"
#include "scene/screen.h"
#include "scene/side_panel.h"
#include "scene/overlay_cards.h"
#include "scene/anchor.h"
#include "scene/focus_fade.h"
#include "scene/environments.h"
#include "scene/sphere_view.h"
#include "gfx/panorama.h"
#include "scene/tracking.h"
#include "input/gestures.h"
#include "video/decode_policy.h"
#include "video/display_rate.h"
#include "video/still_cache.h"
#include "video/still_maker.h"
#include "video/video_layout.h"
#include "app/player_ui.h"
#include "ui/collections.h"
#include "ui/focus.h"
#include "ui/widgets.h"
#include "ui/style.h"
#include "ui/theme.h"

using namespace mt;

static int g_failed = 0, g_checks = 0;

#define CHECK(cond)                                                    \
  do {                                                                 \
    ++g_checks;                                                        \
    if (!(cond)) {                                                     \
      ++g_failed;                                                      \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
    }                                                                  \
  } while (0)

static bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }
static bool near(Vec3 a, Vec3 b, float eps = 1e-3f) { return length(a - b) <= eps; }

static Ray rayAt(float yawDeg, float pitchDeg) {
  return {{0, 0, 0}, Quat::yawPitch(radians(yawDeg), radians(pitchDeg)).rotate({0, 0, -1})};
}

static void testFocusFade() {
  const float dt = 1.f / 72;
  auto run = [&](FocusFade& f, bool focused, float seconds) {
    for (float t = 0; t < seconds - 1e-4f; t += dt) f.step(focused, dt);
  };
  // XR starts with nothing shown and fades in on the first focus.
  FocusFade f(false);
  CHECK(f.gone() && f.value() == 0);
  run(f, false, 3);  // VISIBLE for a while at start: still nothing
  CHECK(f.gone());
  run(f, true, 0.125f);
  CHECK(f.value() > 0.3f && f.value() < 0.7f);
  run(f, true, 0.15f);
  CHECK(f.full() && f.value() == 1);
  // A loss shorter than the hold does nothing.
  run(f, false, 0.08f);
  CHECK(f.full());
  run(f, true, 0.1f);
  run(f, false, 0.09f);
  CHECK(f.full());  // the hold starts again after focus came back
  // A longer one fades out over a quarter second after the hold.
  run(f, false, 0.02f);
  CHECK(f.value() > 0.95f);
  run(f, false, 0.13f);
  CHECK(f.value() > 0.2f && f.value() < 0.8f);
  run(f, false, 0.15f);
  CHECK(f.gone());
  CHECK(!f.step(false, dt));  // nothing changes while out
  // Eased: slow at both ends, never outside 0..1.
  FocusFade g(false);
  float prev = 0, firstStep = 0, midStep = 0;
  for (int i = 0; i < 18; ++i) {
    g.step(true, dt);
    float d = g.value() - prev;
    if (i == 0) firstStep = d;
    if (i == 9) midStep = d;
    CHECK(d >= 0 && g.value() <= 1);
    prev = g.value();
  }
  CHECK(firstStep < midStep * 0.5f);
  // Focus back in the middle of a fade out turns it round from there.
  FocusFade h;
  run(h, false, 0.1f + 0.125f);
  float mid = h.value();
  CHECK(mid > 0.2f && mid < 0.8f);
  CHECK(h.step(true, dt) && h.value() > mid);
  // Desktop never loses focus: always fully shown.
  FocusFade d;
  run(d, true, 1);
  CHECK(d.full() && d.value() == 1);
}

static void testFacing() {
  // A screen placed by faceViewer shows its front (+Z) to the origin and
  // stays level: its sideways axis is horizontal.
  for (Vec3 c : {Vec3{0, 0, -2}, Vec3{1.5f, 0.3f, -2}, Vec3{-3, -1, 0.5f}, Vec3{0, 2, -0.1f}, Vec3{2, 1.8f, 0.4f}}) {
    Quat q = faceViewer(c);
    CHECK(near(q.rotate({0, 0, 1}), normalize(-c)));
    CHECK(near(q.rotate({1, 0, 0}).y, 0, 1e-5f));
    CHECK(q.rotate({0, 1, 0}).y >= -1e-5f);  // never upside down
  }
  // Roll turns it in its own plane, counter-clockwise as seen, and only
  // there: it still faces the viewer.
  Vec3 c{0.8f, 0.4f, -2.2f};
  Quat level = faceViewer(c), turned = faceViewer(c, radians(30));
  CHECK(near(turned.rotate({0, 0, 1}), level.rotate({0, 0, 1}), 1e-5f));
  Vec3 x0 = level.rotate({1, 0, 0}), x1 = turned.rotate({1, 0, 0}), n = level.rotate({0, 0, 1});
  CHECK(near(std::atan2(dot(cross(x0, x1), n), dot(x0, x1)), radians(30), 1e-4f));
  // Overhead (lying back): top of the picture toward the crown (+Z), the
  // same way every time.
  ScreenPlacement over;
  over.center = {0, 2.0f, 0};
  over.face();
  CHECK(near(over.orientation.rotate({0, 1, 0}), {0, 0, 1}) && near(over.orientation.rotate({0, 0, 1}), {0, -1, 0}));
  // Rolls snap to 15 degree steps, and near level to level.
  CHECK(snapRoll(radians(8)) == 0 && snapRoll(radians(-9.5f)) == 0);
  CHECK(near(snapRoll(radians(11)), radians(15)) && near(snapRoll(radians(37)), radians(30)));
  CHECK(near(snapRoll(radians(-53)), radians(-60)) && near(std::fabs(snapRoll(radians(179))), radians(180)));
}

static void testMove() {
  ScreenPlacement p;  // default: 2.4 m ahead
  Pose anchor;
  ScreenGeometry g = ScreenGeometry::make(p, anchor, 16.f / 9.f, 0);
  Ray r = rayAt(5, 3);
  auto h = g.hit(r);
  CHECK(h.has_value());
  ScreenManipulator m;
  m.beginMove(p, anchor, r, h->t);
  ScreenPlacement before = p;
  m.updateMove(p, anchor, r, anchor.position, 0, 0.016f);
  CHECK(near(p.center, before.center));  // no motion, no change

  // Turning the ray by 20 degrees swings the screen around the viewer,
  // keeping its distance and keeping the grabbed point under the ray.
  Ray r2 = rayAt(25, 3);
  m.updateMove(p, anchor, r2, anchor.position, 0, 0.016f);
  CHECK(near(length(p.center), length(before.center), 0.02f));
  CHECK(near(p.orientation.rotate({0, 0, 1}), normalize(-p.center), 1e-3f));
  ScreenGeometry g2 = ScreenGeometry::make(p, anchor, 16.f / 9.f, 0);
  auto h2 = g2.hit(r2);
  CHECK(h2.has_value() && near(h2->local.x, h->local.x, 0.01f) && near(h2->local.y, h->local.y, 0.01f));

  // Moving the hand toward the screen does not push or pull it: the
  // grabbed point stays the grabbed distance along the ray. The same with
  // the hand moved back and turned.
  Ray r3{r2.dir * 0.3f, r2.dir};
  m.updateMove(p, anchor, r3, anchor.position, 0, 0.016f);
  ScreenGeometry g3 = ScreenGeometry::make(p, anchor, 16.f / 9.f, 0);
  auto h3 = g3.hit(r3);
  CHECK(h3.has_value() && near(h3->t, h->t, 0.01f));
  Ray r4 = rayAt(10, -5);
  r4.origin = {0.1f, -0.2f, 0.25f};
  m.updateMove(p, anchor, r4, anchor.position, 0, 0.016f);
  ScreenGeometry g4 = ScreenGeometry::make(p, anchor, 16.f / 9.f, 0);
  auto h4 = g4.hit(r4);
  CHECK(h4.has_value() && near(h4->t, h->t, 0.01f));
  CHECK(near(h4->local.x, h->local.x, 0.01f) && near(h4->local.y, h->local.y, 0.01f));
  m.updateMove(p, anchor, r2, anchor.position, 0, 0.016f);

  // Thumbstick forward for a second pushes it away.
  float d0 = length(p.center);
  for (int i = 0; i < 60; ++i) m.updateMove(p, anchor, r2, anchor.position, 1.0f, 1.0f / 60);
  CHECK(length(p.center) > d0 * 1.5f);
  m.end();

  // A long wobbly drag, up high and back, with the screen turned 30
  // degrees: it ends facing the viewer exactly, with the same roll and no
  // tilt, whatever path it took.
  ScreenPlacement t;
  t.roll = radians(30);
  t.face();
  ScreenGeometry tg = ScreenGeometry::make(t, anchor, 16.f / 9.f, 0);
  Ray tr = rayAt(2, 1);
  m.beginMove(t, anchor, tr, tg.hit(tr)->t);
  bool facing = true;
  for (int i = 0; i < 600; ++i) {
    float a = i * 0.05f;
    m.updateMove(t, anchor, rayAt(2 + 40 * std::sin(a * 0.7f) + std::sin(a * 9) * 0.6f,
                                  1 + 50 * std::sin(a * 0.3f) + std::cos(a * 11) * 0.6f),
                 anchor.position, 0, 1.0f / 90);
    Quat want = faceViewer(t.center, radians(30));
    facing &= near(t.orientation.rotate({0, 0, 1}), want.rotate({0, 0, 1}), 1e-4f) &&
              near(t.orientation.rotate({1, 0, 0}), want.rotate({1, 0, 0}), 1e-4f);
  }
  CHECK(facing && t.roll == radians(30));
  m.end();
}

static void testMoveFacesHead() {
  // Swinging the screen round the head through a wide arc, with the head
  // well away from the anchor's origin (a lean, a pinned home off to one
  // side): the screen shown faces the head at every step, as it eases
  // after the target, and after the release while it settles.
  Pose anchor{{0.3f, 0.1f, 0.2f}, Quat::axisAngle({0, 1, 0}, radians(20))};
  Vec3 head{-0.25f, 0.2f, -0.15f};  // world
  const float dt = 1.f / 90, k = 1 - std::exp(-dt / 0.025f);
  auto ray = [&](float yawDeg, float pitchDeg) {
    // From the hand, low and right of the head.
    Vec3 hand = head + Vec3{0.2f, -0.3f, -0.25f};
    return Ray{hand, Quat::yawPitch(radians(yawDeg), radians(pitchDeg)).rotate({0, 0, -1})};
  };
  auto offDeg = [&](const ScreenPlacement& s, float curve) {
    ScreenGeometry g = ScreenGeometry::make(s, anchor, 16.f / 9.f, curve);
    return degrees(std::acos(clampf(dot(g.normal(0), normalize(head - g.pose.position)), -1, 1)));
  };
  for (float curve : {0.f, 1.f}) {
    ScreenPlacement p;
    p.curved = curve > 0;
    p.face();
    ScreenPlacement shown = p;
    ScreenGeometry g = ScreenGeometry::make(p, anchor, 16.f / 9.f, curve);
    Ray r0 = ray(20, 0);
    auto h = g.hit(r0);
    CHECK(h.has_value());
    if (!h) continue;
    ScreenManipulator m;
    m.beginMove(p, anchor, r0, h->t);
    float worst = 0;
    for (int i = 0; i <= 270; ++i) {
      // Out to 70 degrees left, then round to 80 right, a little up and down.
      float a = i < 90 ? 20 + 50 * (i / 90.f) : 70 - 150 * ((i - 90) / 180.f);
      head = head + Vec3{0.0004f, 0, -0.0002f};  // the head drifts a little
      m.updateMove(p, anchor, ray(a, 8 * std::sin(i * 0.05f)), head, 0, dt);
      easeShown(shown, p, k, true);
      worst = std::max(worst, offDeg(shown, curve));
    }
    m.end();
    CHECK(worst < 0.05f);
    // The release: the quick ease for 0.3 s, then the slow one.
    float after = 0;
    for (int i = 0; i < 90; ++i) {
      bool settling = i < 27;
      if (settling) {
        p.viewer = anchor.inverse().transform(head);
        p.face();
      }
      easeShown(shown, p, settling ? k : 1 - std::exp(-dt / 0.13f), settling);
      after = std::max(after, offDeg(shown, curve));
    }
    CHECK(after < 0.05f);
    CHECK(near(shown.center, p.center, 1e-3f));
  }
}

static void testEyeCenter() {
  // A head device origin behind and below the eyes, turned 90 degrees
  // left: the app's head moves to the point between the eyes, turned with
  // the head, and keeps the head's orientation.
  Pose device{{1, 1.6f, 0}, Quat::axisAngle({0, 1, 0}, radians(90))};
  Pose h = eyeCenter(device, {-0.032f, 0.02f, -0.06f}, {0.032f, 0.02f, -0.06f});
  CHECK(near(h.position, {0.94f, 1.62f, 0}, 1e-4f));
  CHECK(near(h.forward(), device.forward(), 1e-5f) && near(h.up(), device.up(), 1e-5f));
  // Eyes off to one side (an origin under the left eye): the midpoint,
  // not either eye.
  h = eyeCenter(Pose{}, {0, 0, 0}, {0.064f, 0, 0});
  CHECK(near(h.position, {0.032f, 0, 0}, 1e-5f));
}

static void testHoldButton() {
  // Overlay mode's Quit: a press held 0.5 s acts, once; a click, a press
  // let go early or one that moves off does not, and the fill drains.
  ui::Button b(ui::Icon::Power, "Quit", ui::Button::Style::Pill);
  b.holdSeconds = 0.5f;
  int held = 0;
  b.onHold = [&] { ++held; };
  const float dt = 1.f / 90;
  auto run = [&](float s) {
    for (float t = 0; t < s; t += dt) b.animate(dt);
  };
  b.setPressed(true);
  run(0.3f);
  CHECK(held == 0 && b.holdAmount() > 0.5f && b.holdAmount() < 0.7f);
  b.setPressed(false);  // let go early (or moved off: the router clears pressed)
  run(0.1f);
  CHECK(held == 0 && b.holdAmount() < 0.2f);
  run(0.2f);
  CHECK(b.holdAmount() == 0);
  b.trigger();  // a click
  CHECK(held == 0);
  b.setPressed(true);
  run(0.55f);
  CHECK(held == 1 && b.holdAmount() == 1);
  run(1.f);  // still held: once only
  CHECK(held == 1);
  b.setPressed(false);
  run(0.3f);
  CHECK(b.holdAmount() == 0);
}

static void testResize() {
  ScreenPlacement p;
  Pose anchor;
  float aspect = 16.f / 9.f;
  ScreenGeometry g = ScreenGeometry::make(p, anchor, aspect, 0);
  // Aim just outside the top-right corner: its resize handle.
  Vec3 corner = g.point(g.width * 0.5f + 0.01f, g.height * 0.5f + 0.01f);
  Ray r{{0, 0, 0}, normalize(corner)};
  auto h = g.hit(r, g.handleReach());
  CHECK(h && g.handleAt(h->local).corner == 1 && !g.handleAt(h->local).rotate);
  ScreenManipulator m;
  m.beginResize(p, g, 1, h->local);
  // Drag outward to where the corner would be at 1.5x size (the press was
  // 1 cm past the corner, and stays 1 cm past it).
  Vec3 target = g.point(g.width * 0.75f + 0.01f, g.height * 0.75f + 0.01f);
  m.updateResize(p, g, {{0, 0, 0}, normalize(target)});
  CHECK(near(p.width, 2.8f * 1.5f, 0.02f));
  CHECK(near(p.center, {0, 0, -2.4f}));  // center stays
  m.end();
  // A portrait picture keeps the height of a 16:9 screen of that width and
  // narrows; resizing it scales the placement the same way.
  ScreenPlacement q;
  ScreenGeometry pg = ScreenGeometry::make(q, anchor, 888.f / 1920.f, 0);
  CHECK(near(pg.height, 2.8f * 9 / 16) && near(pg.width, pg.height * 888.f / 1920.f));
  ScreenGeometry wide = ScreenGeometry::make(q, anchor, 2.39f, 0);
  CHECK(near(wide.width, 2.8f) && near(wide.height, 2.8f / 2.39f));
  Vec3 pc = pg.point(pg.width * 0.5f + 0.01f, pg.height * 0.5f + 0.01f);
  auto ph = pg.hit({{0, 0, 0}, normalize(pc)}, pg.handleReach());
  CHECK(ph && pg.handleAt(ph->local).corner == 1);
  m.beginResize(q, pg, 1, ph->local);
  m.updateResize(q, pg, {{0, 0, 0}, normalize(pg.point(pg.width * 0.75f + 0.01f, pg.height * 0.75f + 0.01f))});
  CHECK(near(q.width, 2.8f * 1.5f, 0.03f));
  m.end();
}

// The screen's width in view stays between 30 and 100 degrees: corners,
// the stick, a far push, a near pull, a script and loading all stop there.
static void testScreenSizeLimits() {
  using M = ScreenManipulator;
  auto angleDeg = [](float w, float d) { return degrees(2 * std::atan(w * 0.5f / d)); };
  CHECK(near(angleDeg(M::minWidthAt(2.4f), 2.4f), 30, 0.01f));
  CHECK(near(angleDeg(M::maxWidthAt(2.4f), 2.4f), 100, 0.01f));
  CHECK(near(M::clampWidth(0.1f, 2.4f), M::minWidthAt(2.4f)));
  CHECK(near(M::clampWidth(50, 2.4f), M::maxWidthAt(2.4f)));
  CHECK(near(M::clampWidth(2.8f, 2.4f), 2.8f));  // the default is inside
  CHECK(M::maxWidthAt(30) <= M::kMaxWidth && M::minWidthAt(30) < M::maxWidthAt(30));

  Pose anchor;
  // A corner dragged far inward stops at the smallest size, far outward
  // at the largest.
  ScreenPlacement p;
  ScreenGeometry g = ScreenGeometry::make(p, anchor, 16.f / 9.f, 0);
  Vec3 corner = g.point(g.width * 0.5f + 0.01f, g.height * 0.5f + 0.01f);
  auto h = g.hit({{0, 0, 0}, normalize(corner)}, g.handleReach());
  CHECK(h.has_value());
  if (!h) return;
  ScreenManipulator m;
  m.beginResize(p, g, 1, h->local);
  m.updateResize(p, g, {{0, 0, 0}, normalize(g.point(0.05f, 0.03f))});
  CHECK(near(p.width, M::minWidthAt(2.4f)));
  m.updateResize(p, g, {{0, 0, 0}, normalize(g.point(g.width * 3, g.height * 3))});
  CHECK(near(p.width, M::maxWidthAt(2.4f)));
  m.end();

  // Pushed far away, a small screen grows to keep 30 degrees; pulled in, a
  // big one shrinks to keep 100.
  ScreenPlacement s;
  s.width = M::minWidthAt(2.4f);
  ScreenGeometry sg = ScreenGeometry::make(s, anchor, 16.f / 9.f, 0);
  Ray r = rayAt(0, 0);
  m.beginMove(s, anchor, r, sg.hit(r)->t);
  for (int i = 0; i < 90; ++i) m.updateMove(s, anchor, r, anchor.position, 1.0f, 1.0f / 60);
  float d = length(s.center);
  CHECK(d > 6);
  CHECK(near(angleDeg(s.width, d), 30, 0.05f));
  m.end();
  ScreenPlacement b;
  b.width = M::maxWidthAt(2.4f);
  ScreenGeometry bg = ScreenGeometry::make(b, anchor, 16.f / 9.f, 0);
  m.beginMove(b, anchor, r, bg.hit(r)->t);
  for (int i = 0; i < 60; ++i) m.updateMove(b, anchor, r, anchor.position, -1.0f, 1.0f / 60);
  d = length(b.center);
  CHECK(d < 1.2f);
  CHECK(near(angleDeg(b.width, d), 100, 0.05f));
  m.end();

  // Anything else that sets the size or the distance: clampSize holds it.
  ScreenPlacement q;
  q.center = {0, 0, -9};
  q.width = 1;
  q.clampSize();
  CHECK(near(angleDeg(q.width, 9), 30, 0.01f));
  // A saved placement too small for its distance loads at the limit.
  Config c;
  q.width = 0.3f;
  q.save(c);
  ScreenPlacement l;
  l.load(c);
  CHECK(near(l.center, {0, 0, -9}) && near(angleDeg(l.width, 9), 30, 0.01f));
}

// The dock under the lower left corner and Quit under the lower right
// mirror each other: flush with the screen's edges, or both pushed out by
// the same amount to clear the quick bar.
static void testUnderCornerMirror() {
  float w = 2.8f, box = 0.2f;
  // Nothing in the middle: flush with both edges.
  float dockLeft = -underCornerEdge(w, box, 0), quitRight = underCornerEdge(w, box, 0);
  CHECK(near(dockLeft, -w * 0.5f) && near(quitRight, w * 0.5f));
  // A narrow screen with the quick bar: both pushed out past it, the same.
  float clear = 0.9f;
  dockLeft = -underCornerEdge(1.2f, box, clear);
  quitRight = underCornerEdge(1.2f, box, clear);
  CHECK(near(dockLeft, -quitRight) && near(quitRight, clear + box));
  // A wide box still keeps its outer edge where the dock's is.
  CHECK(near(underCornerEdge(w, 0.5f, 0.6f), w * 0.5f));
  CHECK(near(underCornerEdge(1.2f, 0.5f, clear), clear + 0.5f));
}

// The handles lie outside the picture: its corners stay clickable, a
// resize zone starts at the corner and goes out, and the turn ring lies
// beyond it.
static void testHandles() {
  ScreenPlacement p;
  Pose anchor;
  ScreenGeometry g = ScreenGeometry::make(p, anchor, 16.f / 9.f, 0);
  float z = g.cornerZone(), hw = g.width * 0.5f, hh = g.height * 0.5f;
  // Inside the picture, however near the corner: no handle.
  for (Vec2 l : {Vec2{hw - 0.001f, hh - 0.001f}, Vec2{-hw + 0.01f, -hh + 0.02f}, Vec2{hw - z * 0.5f, hh - z * 0.5f}})
    CHECK(g.handleAt(l).corner < 0);
  // Just outside each corner: resize.
  int want[4] = {0, 1, 2, 3};
  Vec2 out[4] = {{-hw - 0.01f, hh + 0.01f}, {hw + 0.01f, hh + 0.01f}, {hw + 0.01f, -hh - 0.01f}, {-hw - 0.01f, -hh - 0.01f}};
  for (int c = 0; c < 4; ++c) {
    ScreenGeometry::Handle h = g.handleAt(out[c]);
    CHECK(h.corner == want[c] && !h.rotate);
  }
  // Outside an edge close to the corner: resize; far along the edge: none.
  CHECK(g.handleAt({hw - z * 0.5f, hh + 0.01f}).corner == 1);
  CHECK(g.handleAt({0, hh + 0.01f}).corner < 0);
  // Beyond the resize zone: the ring; beyond the ring: nothing.
  float d = z * 1.5f / std::sqrt(2.f);
  ScreenGeometry::Handle ring = g.handleAt({hw + d, hh + d});
  CHECK(ring.corner == 1 && ring.rotate);
  CHECK(g.handleAt({hw + z * 2.3f, hh}).corner < 0);
  // A larger zone for a handle already under the ray.
  CHECK(g.handleAt({hw + z * 2.3f, hh}, 1.25f).corner == 1);
  CHECK(g.handleReach() >= z * ScreenGeometry::kRotateOut);
}

// Turning by the ring: the screen follows the ray round its center in
// 15 degree steps, comes back to level easily, and keeps facing the viewer.
static void testRotate() {
  ScreenPlacement p;
  Pose anchor;
  ScreenGeometry g = ScreenGeometry::make(p, anchor, 16.f / 9.f, 0);
  float z = g.cornerZone(), hw = g.width * 0.5f, hh = g.height * 0.5f;
  float d = z * 1.5f / std::sqrt(2.f);
  Vec2 start{hw + d, hh + d};  // top right ring
  float r0 = std::hypot(start.x, start.y), a0 = std::atan2(start.y, start.x);
  auto rayTo = [&](float deg) {
    float a = a0 + radians(deg);
    return Ray{{0, 0, 0}, normalize(g.point(r0 * std::cos(a), r0 * std::sin(a)))};
  };
  ScreenManipulator m;
  m.beginRotate(p, g, start);
  CHECK(!m.updateRotate(p, rayTo(4)) && p.roll == 0);  // a small turn stays level
  CHECK(m.updateRotate(p, rayTo(13)) && near(p.roll, radians(15)));
  CHECK(!m.updateRotate(p, rayTo(20)) && near(p.roll, radians(15)));
  CHECK(m.updateRotate(p, rayTo(38)) && near(p.roll, radians(45)));
  CHECK(near(p.orientation.rotate({0, 0, 1}), normalize(-p.center)));
  // Back past the start the other way, then home to level.
  CHECK(m.updateRotate(p, rayTo(-31)) && near(p.roll, radians(-30)));
  CHECK(m.updateRotate(p, rayTo(-6)) && p.roll == 0);
  // All the way round counts as a whole turn, not a jump.
  for (int deg = 0; deg <= 360; deg += 10) m.updateRotate(p, rayTo(float(deg)));
  CHECK(p.roll == 0);
  m.end();
  // A curved screen turns the same way.
  ScreenPlacement c;
  c.curved = true;
  ScreenGeometry cg = ScreenGeometry::make(c, anchor, 16.f / 9.f, 1);
  ScreenManipulator mc;
  mc.beginRotate(c, cg, start);
  float a = a0 + radians(-47);
  mc.updateRotate(c, {{0, 0, 0}, normalize(cg.point(r0 * std::cos(a), r0 * std::sin(a)))});
  CHECK(near(c.roll, radians(-45)));
}

static void testCurvedHit() {
  ScreenPlacement p;
  Pose anchor;
  ScreenGeometry g = ScreenGeometry::make(p, anchor, 16.f / 9.f, 1);
  for (float x : {-1.2f, -0.4f, 0.f, 0.9f}) {
    Vec3 pt = g.point(x, 0.3f);
    auto h = g.hit({{0, 0, 0}, normalize(pt)});
    CHECK(h && near(h->local.x, x) && near(h->local.y, 0.3f));
  }
}

static void testRecenter() {
  Pose head{{0.1f, 0.2f, 0.3f}, Quat::yawPitch(radians(40), radians(20))};
  Pose a = anchorFromHead(head);
  CHECK(near(a.position, head.position));
  Vec3 f = a.forward();
  CHECK(near(f.y, 0) && near(std::atan2(-f.x, -f.z), radians(40)));
  // Lying back, looking up: forward follows away from the crown.
  Pose lying{{0, 0, 0}, Quat::yawPitch(0, radians(89))};
  Vec3 lf = anchorFromHead(lying).forward();
  CHECK(near(lf, {0, 0, -1}, 0.05f));
}

static void testConfig() {
  std::string dir = (std::filesystem::temp_directory_path() / "manatee-test").string();
  std::filesystem::create_directories(dir);
  std::string path = dir + "/settings.conf";
  ScreenPlacement p;
  p.center = {0.6f, 0.7f, -9.0f};
  p.curved = true;
  p.roll = radians(-15);
  p.face();
  p.width = 11.25f;
  Config c;
  p.save(c);
  c.setFloat("subs.scale", 1.3f);
  CHECK(c.save(path));
  Config d;
  CHECK(d.load(path));
  ScreenPlacement q;
  q.load(d);
  CHECK(near(q.center, p.center) && near(q.width, p.width) && q.curved);
  CHECK(near(q.orientation.rotate({0, 0, 1}), p.orientation.rotate({0, 0, 1})) && near(q.roll, p.roll));
  CHECK(near(q.orientation.rotate({1, 0, 0}), p.orientation.rotate({1, 0, 0})));
  CHECK(near(d.getFloat("subs.scale"), 1.3f));
  // Settings from before: a saved orientation with a slight tilt gives way
  // to one worked out from the center, level, and its keys go.
  Config old;
  old.setFloat("screen.x", 0.5f);
  old.setFloat("screen.y", 0.2f);
  old.setFloat("screen.z", -2.2f);
  old.setFloat("screen.width", 2.5f);
  Quat tilted = faceViewer({0.5f, 0.2f, -2.2f}) * Quat::axisAngle({0, 0, 1}, radians(3));
  old.setFloat("screen.qx", tilted.x);
  old.setFloat("screen.qy", tilted.y);
  old.setFloat("screen.qz", tilted.z);
  old.setFloat("screen.qw", tilted.w);
  ScreenPlacement migrated;
  migrated.load(old);
  CHECK(migrated.roll == 0 && near(migrated.orientation.rotate({1, 0, 0}).y, 0, 1e-5f) && near(migrated.width, 2.5f));
  CHECK(!old.has("screen.qx") && !old.has("screen.qw"));
  // Garbage falls back to defaults instead of putting the screen nowhere.
  Config bad;
  bad.set("screen.width", "2");
  bad.set("screen.z", "nan");
  ScreenPlacement r;
  r.load(bad);
  CHECK(near(r.center, ScreenPlacement{}.center));
  std::filesystem::remove_all(dir);
}

static void testFocus() {
  using ui::Dir;
  // Transport row, scrub bar above, quick bar below.
  std::vector<Rect> r = {
      {100, 100, 800, 20},   // 0 scrub
      {420, 150, 60, 60},    // 1 back
      {500, 150, 60, 60},    // 2 play
      {580, 150, 60, 60},    // 3 forward
      {820, 150, 60, 60},    // 4 audio
      {350, 260, 90, 90},    // 5 seat
      {450, 260, 90, 90},    // 6 cinema
      {550, 260, 90, 90},    // 7 bed
  };
  CHECK(ui::findNeighbor(r, 2, Dir::Right) == 3);
  CHECK(ui::findNeighbor(r, 3, Dir::Right) == 4);
  CHECK(ui::findNeighbor(r, 2, Dir::Up) == 0);
  CHECK(ui::findNeighbor(r, 2, Dir::Down) == 7 || ui::findNeighbor(r, 2, Dir::Down) == 6);
  CHECK(ui::findNeighbor(r, 6, Dir::Up) == 2 || ui::findNeighbor(r, 6, Dir::Up) == 1);
  CHECK(ui::findNeighbor(r, 4, Dir::Right) == -1);
  CHECK(ui::findNeighbor(r, 7, Dir::Right) == -1);  // no diagonal jump to audio
  CHECK(ui::findNeighbor(r, 5, Dir::Left) == -1);
  // Staggered keyboard rows: down from z lands on the wide space bar right
  // under it, not on the narrower key whose center is nearer.
  std::vector<Rect> k = {
      {513, 700, 76, 68},   // 0 z
      {320, 778, 183, 68},  // 1 &123
      {513, 778, 893, 68},  // 2 space
  };
  CHECK(ui::findNeighbor(k, 0, Dir::Down) == 2);
  CHECK(ui::findNeighbor(k, 2, Dir::Up) == 0);
}

// Finger scrolling: give past an end while dragging, coasting after, and
// always settling inside.
static void testDragScroll() {
  ui::Smoothed s{0, 0.1f};
  ui::DragScroll d;
  d.begin(s);
  d.drag(s, -500, 1000);
  CHECK(s.value < 0 && s.value > -ui::DragScroll::kGive);  // soft limit
  d.release(s, 0, 1000);
  for (int i = 0; i < 120; ++i) d.step(s, 1 / 60.f, 1000), s.step(1 / 60.f);
  CHECK(near(s.value, 0, 1));
  d.begin(s);
  d.drag(s, 300, 1000);
  d.release(s, 2000, 1000);  // fling forward
  for (int i = 0; i < 240; ++i) d.step(s, 1 / 60.f, 1000), s.step(1 / 60.f);
  CHECK(s.value > 900 && s.value <= 1000.5f);
}

static void testJellyfinMapping() {
  using namespace media;
  auto j = nlohmann::json::parse(R"({
    "Id": "m1", "Type": "Movie", "Name": "A Film", "ProductionYear": 2019, "RunTimeTicks": 72000000000,
    "ProviderIds": {"Tmdb": "603", "Imdb": "tt1"},
    "OfficialRating": "PG-13", "CommunityRating": 7.25, "Genres": ["Drama", "War"],
    "ImageTags": {"Primary": "p1", "Logo": "l1"}, "BackdropImageTags": ["b1"],
    "UserData": {"Played": false, "PlaybackPositionTicks": 18000000000, "PlayedPercentage": 25.0},
    "People": [{"Id": "x1", "Name": "Lead", "Role": "Hero", "Type": "Actor", "PrimaryImageTag": "t1"}],
    "MediaSources": [{"Id": "ms1", "Container": "mkv", "Path": "D:\\films\\A Film_180_LR.mkv", "SupportsDirectPlay": true, "MediaStreams": [
      {"Index": 0, "Type": "Video", "Codec": "hevc", "Width": 3840, "Height": 1600, "VideoRange": "HDR"},
      {"Index": 3, "Type": "Subtitle", "Codec": "subrip", "Language": "eng", "IsExternal": true}]}],
    "Trickplay": {"ms1": {"320": {"Width": 320, "Height": 133, "TileWidth": 10, "TileHeight": 10,
                                   "ThumbnailCount": 450, "Interval": 10000}}}
  })");
  Item m = jf::parseItem(j);
  CHECK(m.kind == ItemKind::Movie && m.name == "A Film" && m.year == 2019 && m.tmdbId == "603");
  CHECK(near(float(m.runtime), 7200.f) && near(float(m.user.position), 1800.f) && m.user.inProgress());
  CHECK(m.primary.valid() && m.backdrop.tag == "b1" && m.logo.kind == ImageKind::Logo);
  CHECK(m.people.size() == 1 && m.people[0].image.itemId == "x1");
  CHECK(m.sources.size() == 1 && m.sources[0].streams[1].external && m.sources[0].directPlay);
  CHECK(m.sources.size() == 1 && m.sources[0].fileName == "A Film_180_LR.mkv");
  CHECK(m.trickplay.valid() && m.trickplay.tileColumns == 10 && near(float(m.trickplay.interval), 10.f));

  // Episodes borrow the show's backdrop and logo, and keep its poster.
  auto e = nlohmann::json::parse(R"({
    "Id": "e1", "Type": "Episode", "Name": "Pilot", "IndexNumber": 1, "ParentIndexNumber": 2,
    "SeriesId": "s1", "SeriesName": "Show", "SeriesPrimaryImageTag": "sp",
    "ParentBackdropItemId": "s1", "ParentBackdropImageTags": ["sb"], "ParentLogoItemId": "s1",
    "ParentLogoImageTag": "slogo", "ImageTags": {"Primary": "ep"}, "UserData": {"Played": true}
  })");
  Item ep = jf::parseItem(e);
  CHECK(ep.kind == ItemKind::Episode && episodeCode(ep) == "S2 E1");
  CHECK(ep.backdrop.itemId == "s1" && ep.logo.tag == "slogo" && ep.seriesPrimary.tag == "sp" && ep.user.played);

  // The model round-trips through the local store format.
  Item back;
  CHECK(deserialize(serialize(m), back) && back.name == m.name && back.sources.size() == 1 &&
        back.trickplay.count == 450);

  LibraryQuery q;
  q.libraryId = "lib";
  q.collectionType = "movies";
  q.sort = SortBy::Year;
  q.descending = true;
  q.genre = "Sci-Fi & Fantasy";
  q.decade = 1990;
  q.watched = WatchFilter::Unwatched;
  std::string path = jf::libraryPath(q, "u");
  CHECK(path.find("includeItemTypes=Movie&") != std::string::npos);
  CHECK(path.find("sortOrder=Descending") != std::string::npos);
  CHECK(path.find("genres=Sci-Fi%20%26%20Fantasy") != std::string::npos);
  CHECK(path.find("years=1990%2C1991") != std::string::npos && path.find("1999") != std::string::npos);
  CHECK(path.find("filters=IsUnplayed") != std::string::npos);
}

// XR overlay cards: rays and cursors first (the layer limit cuts handles
// first), and a turn arc's card covers the arc, not the circle round the
// screen's corner.
static void testOverlayCards() {
  OverlayShape arc;
  arc.kind = OverlayShape::Kind::Arc;
  arc.pose = {{1, 1, -2}, Quat::axisAngle({0, 0, 1}, radians(45))};
  arc.radius = 0.3f;
  arc.width = 0.01f;
  arc.aperture = radians(34);
  OverlayShape ray;
  ray.kind = OverlayShape::Kind::Ray;
  ray.a = {0.3f, -0.4f, 0};
  ray.b = {1, 1, -2};
  ray.width = 0.0035f;
  OverlayShape disc;
  disc.kind = OverlayShape::Kind::Disc;
  disc.pose = {{1, 1, -2}, {}};
  disc.size = {0.03f, 0.03f};
  std::vector<OverlayShape> shapes = {arc, ray, disc};
  std::vector<OverlayCard> cards = overlayCards(shapes, {0, 0, 0});
  CHECK(cards.size() == 3);
  CHECK(cards[0].shapes[0]->kind == OverlayShape::Kind::Ray && cards[1].shapes[0]->kind == OverlayShape::Kind::Disc);
  const OverlayCard& c = cards[2];
  // The card sits beyond the corner along the diagonal and is much smaller
  // than the circle.
  Vec3 local = arc.pose.inverseTransform(c.pose.position);
  CHECK(local.x > 0.2f && std::fabs(local.y) < 1e-4f);
  CHECK(c.half.x < 0.06f && c.half.y < 0.2f && c.half.y > 0.3f * std::sin(radians(34)));
  // Both ends of the arc lie inside it.
  for (float sgn : {-1.f, 1.f}) {
    Vec3 end = arc.pose.transform({0.3f * std::cos(radians(34)), sgn * 0.3f * std::sin(radians(34)), 0});
    Vec3 e = c.pose.inverseTransform(end);
    CHECK(std::fabs(e.x) < c.half.x && std::fabs(e.y) < c.half.y);
  }
}

// What detail and person pages show: Jellyfin's extra fields, the
// picture and sound badges, Seerr's facts, ratings, people and credits.
static void testDetailMapping() {
  using namespace media;
  auto j = nlohmann::json::parse(R"({
    "Id": "m2", "Type": "Movie", "Name": "Embers", "ProductionYear": 2021, "RunTimeTicks": 79200000000,
    "ProviderIds": {"Tmdb": "930002", "Imdb": "tt0930002", "TmdbCollection": "990001"},
    "Studios": [{"Name": "North Pier", "Id": "s1"}, {"Name": "Lamp House", "Id": "s2"}],
    "Tags": ["lighthouse", "sequel"], "LocalTrailerCount": 1, "SpecialFeatureCount": 0, "CriticRating": 91,
    "Chapters": [{"StartPositionTicks": 0, "Name": "Opening", "ImageTag": "c0"},
                 {"StartPositionTicks": 6000000000, "Name": "The Storm"}],
    "People": [{"Id": "p1", "Name": "Ana Ruiz", "Role": "Mara", "Type": "Actor"},
               {"Id": "p2", "Name": "Kit Moreau", "Type": "Director"},
               {"Id": "p3", "Name": "Jo Lindqvist", "Type": "Writer"},
               {"Id": "p2", "Name": "Kit Moreau", "Type": "Writer"}],
    "MediaSources": [{"Id": "ms", "MediaStreams": [
      {"Index": 0, "Type": "Video", "Codec": "hevc", "Width": 3840, "Height": 1600, "VideoRange": "HDR",
       "VideoRangeType": "DOVIWithHDR10"},
      {"Index": 1, "Type": "Audio", "Codec": "truehd", "Profile": "Dolby TrueHD + Dolby Atmos", "Channels": 8,
       "ChannelLayout": "7.1", "Language": "eng", "IsDefault": true},
      {"Index": 2, "Type": "Audio", "Codec": "ac3", "Channels": 6, "Language": "fre"},
      {"Index": 3, "Type": "Audio", "Codec": "aac", "Channels": 2, "Language": "eng", "Title": "Commentary"},
      {"Index": 4, "Type": "Subtitle", "Codec": "subrip", "Language": "eng", "Title": "English SDH"},
      {"Index": 5, "Type": "Subtitle", "Codec": "subrip", "Language": "ger"}]}]
  })");
  Item m = jf::parseItem(j);
  CHECK(m.details.imdbId == "tt0930002" && m.details.collectionTmdbId == "990001");
  CHECK(m.details.studios.size() == 2 && m.details.studios[0] == "North Pier" && m.details.tags.size() == 2);
  CHECK(m.details.trailerCount == 1 && m.details.extraCount == 0 && near(float(m.criticRating), 91.f));
  CHECK(m.details.chapters.size() == 2 && near(float(m.details.chapters[1].start), 600.f));
  CHECK(m.details.chapters[0].image.kind == ImageKind::Chapter && m.details.chapters[0].image.itemId == "m2" &&
        !m.details.chapters[1].image.valid());
  CHECK(m.sources[0].streams[0].videoRangeType == "DOVIWithHDR10" && m.sources[0].streams[1].channelLayout == "7.1");

  TechInfo t = techInfo(m);
  CHECK(t.resolution == "4K" && t.hdr == "Dolby Vision" && t.videoCodec == "HEVC");
  CHECK(t.audio == "Dolby Atmos" && t.channels == "7.1" && t.atmos && t.sdh);
  CHECK(t.audioLanguages.size() == 2 && t.audioLanguages[0] == "English" && t.audioLanguages[1] == "French");
  CHECK(t.subtitleLanguages.size() == 2 && t.subtitleLanguages[1] == "German");
  std::vector<std::string> badges = techBadges(t);
  CHECK(badges.size() == 5 && badges[0] == "4K" && badges[1] == "Dolby Vision" && badges[2] == "Dolby Atmos" &&
        badges[3] == "7.1" && badges[4] == "SDH");
  // A plain HD file with stereo sound: no surround badge.
  Item plain;
  plain.sources.push_back({});
  plain.sources[0].streams = {{0, "Video", "h264", "", "", "SDR"}, {1, "Audio", "aac"}};
  plain.sources[0].streams[0].width = 1920;
  plain.sources[0].streams[1].channels = 2;
  TechInfo pt = techInfo(plain);
  CHECK(pt.resolution == "HD" && pt.hdr.empty() && pt.channels == "Stereo" && techBadges(pt).size() == 1);

  std::vector<Person> crew = peopleOfType(m, {"Director"});
  CHECK(crew.size() == 1 && crew[0].name == "Kit Moreau");
  std::vector<Person> writers = peopleOfType(m, {"Writer"});
  CHECK(writers.size() == 2 && joinNames(writers, 5) == "Jo Lindqvist, Kit Moreau" && joinNames(writers, 1) == "Jo Lindqvist");

  // The store keeps it all.
  Item back;
  CHECK(deserialize(serialize(m), back) && back.details.chapters.size() == 2 && back.details.tags[1] == "sequel" &&
        back.sources[0].streams[1].profile == "Dolby TrueHD + Dolby Atmos");

  // Box sets: the one with the film's collection id.
  auto sets = nlohmann::json::parse(R"({"Items": [{"Id": "b1", "Type": "BoxSet", "Name": "Other",
    "ProviderIds": {"Tmdb": "1"}}, {"Id": "b2", "Type": "BoxSet", "Name": "The Lantern Collection",
    "ProviderIds": {"Tmdb": "990001"}}]})");
  CHECK(jf::findBoxSet(sets, "990001").id == "b2" && jf::findBoxSet(sets, "5").id.empty());
  CHECK(jf::boxSetItemsPath("b2", "u").find("parentId=b2") != std::string::npos);
  // A person's titles with their part in each.
  auto items = nlohmann::json::parse(R"({"Items": [
    {"Id": "a", "Type": "Movie", "Name": "A", "People": [{"Id": "p1", "Name": "Ana Ruiz", "Role": "Mara", "Type": "Actor"},
                                                         {"Id": "p1", "Name": "Ana Ruiz", "Type": "Producer"}]},
    {"Id": "b", "Type": "Series", "Name": "B", "People": [{"Id": "p1", "Name": "Ana Ruiz", "Type": "Director"}]}]})");
  std::vector<Item> mine = jf::parsePersonItems(items, "p1");
  CHECK(mine.size() == 2 && mine[0].details.credit == "Mara, Producer" && mine[1].details.credit == "Director");
  CHECK(mine[0].people.empty());
  auto person = nlohmann::json::parse(R"({"Id": "p1", "Type": "Person", "Name": "Ana Ruiz", "Overview": "Born by the sea.",
    "PremiereDate": "1970-05-12T00:00:00.0000000Z", "ProductionLocations": ["Valencia, Spain"],
    "ProviderIds": {"Tmdb": "700004", "Imdb": "nm0700004"}, "ImageTags": {"Primary": "pp"}})");
  Item who = jf::parseItem(person);
  CHECK(who.kind == ItemKind::Person && who.details.birthPlace == "Valencia, Spain" && who.tmdbId == "700004");
  CHECK(who.primary.valid() && who.premiereDate.substr(0, 10) == "1970-05-12");

  // Seerr: money, releases, crew and the collection of a movie.
  auto movie = nlohmann::json::parse(R"({"id": 930002, "title": "Embers", "budget": 90000000, "revenue": 1250000000,
    "originalLanguage": "en", "imdbId": "tt0930002", "collection": {"id": 990001, "name": "The Lantern Collection"},
    "productionCompanies": [{"id": 1, "name": "North Pier"}],
    "releases": {"results": [
      {"iso_3166_1": "GB", "release_dates": [{"type": 3, "release_date": "2021-03-01T00:00:00.000Z"}]},
      {"iso_3166_1": "US", "release_dates": [{"type": 3, "release_date": "2021-03-05T00:00:00.000Z"},
                                              {"type": 4, "release_date": "2021-05-01T00:00:00.000Z"}]}]},
    "credits": {"cast": [], "crew": [
      {"id": 2, "name": "Kit Moreau", "job": "Director", "department": "Directing"},
      {"id": 3, "name": "Jo Lindqvist", "job": "Screenplay", "department": "Writing"},
      {"id": 4, "name": "Sam Okafor", "job": "Producer", "department": "Production"},
      {"id": 5, "name": "Lee Marsh", "job": "Editor", "department": "Editing"}]}})");
  Item sm = seerr::parseMovie(movie);
  CHECK(sm.details.budget == 90000000 && sm.details.revenue == 1250000000 && sm.details.originalLanguage == "en");
  CHECK(sm.details.collectionTmdbId == "990001" && sm.details.imdbId == "tt0930002" && sm.details.studios.size() == 1);
  CHECK(sm.details.releases.size() == 2 && sm.details.releases[0].kind == "Theatrical" &&
        sm.details.releases[0].date == "2021-03-05" && sm.details.releases[1].kind == "Digital");
  CHECK(sm.people.size() == 3 && sm.people[0].type == "Director" && sm.people[1].type == "Writer" &&
        sm.people[1].role == "Screenplay" && sm.people[2].type == "Producer" && sm.people[0].id == "tmdbp:2");
  auto tv = nlohmann::json::parse(R"({"id": 920001, "name": "Harbor Lights", "status": "Returning Series",
    "numberOfEpisodes": 26, "networks": [{"id": 1, "name": "Channel Nine"}],
    "createdBy": [{"id": 9, "name": "Noor Haddad", "profilePath": "/n.png"}],
    "nextEpisodeToAir": {"airDate": "2027-01-04", "seasonNumber": 4, "episodeNumber": 1},
    "externalIds": {"tvdbId": 820001, "imdbId": "tt0920001"}, "seasons": []})");
  Item st = seerr::parseTv(tv);
  CHECK(st.details.studios.size() == 1 && st.details.studios[0] == "Channel Nine" && st.details.episodeCount == 26);
  CHECK(st.details.nextAirDate == "2027-01-04" && st.details.nextSeason == 4 && st.details.nextEpisode == 1);
  CHECK(st.details.imdbId == "tt0920001" && st.people.size() == 1 && st.people[0].role == "Creator");

  // Ratings: Rotten Tomatoes and IMDb for movies, Rotten Tomatoes for shows.
  Ratings r = seerr::parseMovieRatings(nlohmann::json::parse(R"({"rt": {"criticsRating": "Rotten", "criticsScore": 41,
    "audienceRating": "Upright", "audienceScore": 77}, "imdb": {"criticsScore": 6.9}})"));
  CHECK(r.critics == 41 && !r.criticsFresh && r.audience == 77 && r.audienceUpright && near(float(r.imdb), 6.9f));
  Ratings rt = seerr::parseTvRatings(nlohmann::json::parse(R"({"criticsRating": "Certified Fresh", "criticsScore": 96})"));
  CHECK(rt.critics == 96 && rt.criticsFresh && rt.audience == -1 && rt.imdb == 0 && rt.any());
  CHECK(!seerr::parseMovieRatings(nlohmann::json::object()).any());
  Ratings rb;
  CHECK(deserialize(serialize(r), rb) && rb.critics == 41 && !rb.criticsFresh);

  // People and what they made.
  Item sp = seerr::parsePerson(nlohmann::json::parse(R"({"id": 700004, "name": "Ana Ruiz", "biography": "Bio.",
    "birthday": "1970-05-12", "deathday": null, "placeOfBirth": "Valencia, Spain", "knownForDepartment": "Acting",
    "profilePath": "/c700004.png", "imdbId": "nm1"})"));
  CHECK(sp.id == "tmdbp:700004" && sp.kind == ItemKind::Person && sp.endDate.empty() && sp.details.department == "Acting");
  CHECK(sp.primary.tag == "/c700004.png" && sp.details.birthPlace == "Valencia, Spain");
  auto credits = nlohmann::json::parse(R"({"id": 700004, "cast": [
      {"id": 1, "mediaType": "movie", "title": "Old", "releaseDate": "2001-01-01", "character": "Ines", "posterPath": "/o.png"},
      {"id": 2, "mediaType": "tv", "name": "Show", "firstAirDate": "2015-01-01", "character": "June", "posterPath": "/s.png"},
      {"id": 3, "mediaType": "movie", "title": "Next", "character": "Lead", "posterPath": "/n.png"},
      {"id": 4, "mediaType": "tv", "name": "Award Night", "character": "Herself"}],
    "crew": [{"id": 1, "mediaType": "movie", "title": "Old", "releaseDate": "2001-01-01", "job": "Producer"}]})");
  std::vector<Item> cr = seerr::parseCredits(credits);
  CHECK(cr.size() == 3 && cr[0].name == "Next" && cr[1].name == "Show" && cr[2].name == "Old");
  CHECK(cr[2].details.credit == "Ines, Producer" && cr[1].kind == ItemKind::Series);

  // Words and numbers.
  CHECK(clockText(21, 42, false) == "21:42" && clockText(21, 42, true) == "9:42 PM");
  CHECK(steam24HourClock(R"("FriendsUIJSON"		"{\"nChatFontSize\":2,\"b24HourClock\":true,\"x\":1}")") == 1);
  CHECK(steam24HourClock(R"({\"b24HourClock\":false})") == 0 && steam24HourClock("{}") == -1);
  CHECK(clockText(0, 5, true) == "12:05 AM" && clockText(12, 0, true) == "12:00 PM" && clockText(7, 3, false) == "07:03");
  CHECK(dateText("2021-03-05") == "5 Mar 2021" && dateText("2021-03-05T00:00:00Z", true) == "5 March 2021");
  CHECK(dateText("soon").empty() && dateText("").empty());
  CHECK(yearsBetween("1970-05-12", "2026-05-11") == 55 && yearsBetween("1970-05-12", "2026-05-12") == 56);
  CHECK(yearsBetween("x", "2026-01-01") == -1);
  CHECK(moneyText(165000000) == "$165 million" && moneyText(1250000000) == "$1.2 billion" &&
        moneyText(1000000000) == "$1 billion" && moneyText(850000) == "$850,000" && moneyText(0).empty());
  CHECK(moneyText(2500000) == "$2.5 million");
  CHECK(extraTypeName("BehindTheScenes") == "Behind the Scenes" && extraTypeName("") == "Extra" &&
        extraTypeName("Featurette") == "Featurette");
  CHECK(endsAtText(0).empty() && endsAtText(3600).rfind("Ends at ", 0) == 0);

  Row row{"b2", "The Lantern Collection", RowKind::Library, {}, {m}};
  Row rowBack;
  CHECK(deserialize(serialize(row), rowBack) && rowBack.title == row.title && rowBack.items.size() == 1);
}

// Seerr shapes as in seerr-api.yml and server/models (3.5).
static void testSeerrMapping() {
  using namespace media;
  auto page = nlohmann::json::parse(R"({"page": 1, "totalPages": 1, "results": [
    {"id": 603, "mediaType": "movie", "title": "A Film", "releaseDate": "1999-03-31", "voteAverage": 8.2,
     "posterPath": "/p.jpg", "backdropPath": "/b.jpg", "overview": "x",
     "mediaInfo": {"status": 5, "jellyfinMediaId": "jf1", "tvdbId": null, "downloadStatus": []}},
    {"id": 1399, "mediaType": "tv", "name": "A Show", "firstAirDate": "2011-04-17", "posterPath": "/s.jpg"},
    {"id": 7, "mediaType": "person", "name": "Someone", "knownFor": []},
    {"id": 9, "mediaType": "collection", "title": "A Set"}]})");
  std::vector<Item> r = seerr::parseResults(page);
  CHECK(r.size() == 2 && r[0].id == "tmdb:movie:603" && r[0].year == 1999 && isRequestItem(r[0]));
  CHECK(r[0].primary.itemId == "tmdb" && r[0].primary.tag == "/p.jpg" && !isPlayable(r[0]));
  CHECK(r[0].request.status == RequestStatus::Available && r[0].request.libraryId == "jf1");
  CHECK(r[1].kind == ItemKind::Series && r[1].request.status == RequestStatus::None);

  auto movie = nlohmann::json::parse(R"({"id": 603, "title": "A Film", "runtime": 136, "releaseDate": "1999-03-31",
    "genres": [{"id": 1, "name": "Action"}],
    "releases": {"results": [{"iso_3166_1": "DE", "release_dates": [{"certification": "16"}]},
                             {"iso_3166_1": "US", "release_dates": [{"certification": ""}, {"certification": "R"}]}]},
    "credits": {"cast": [{"id": 5, "name": "Lead", "character": "Hero", "profilePath": "/c.jpg"}], "crew": []}})");
  Item m = seerr::parseMovie(movie);
  CHECK(m.officialRating == "R" && near(float(m.runtime), 136 * 60.f) && m.genres.size() == 1);
  CHECK(m.people.size() == 1 && m.people[0].role == "Hero" && m.people[0].image.kind == ImageKind::Thumb);

  // Seasons: specials left out; state from media seasons, then from open requests.
  auto tv = nlohmann::json::parse(R"({"id": 1399, "name": "A Show", "status": "Returning Series",
    "externalIds": {"tvdbId": 121361},
    "seasons": [{"seasonNumber": 0, "episodeCount": 3}, {"seasonNumber": 1, "episodeCount": 10, "name": "Season 1"},
                {"seasonNumber": 2, "episodeCount": 10}, {"seasonNumber": 3, "episodeCount": 8}],
    "mediaInfo": {"status": 4, "seasons": [{"seasonNumber": 1, "status": 5}],
                  "requests": [{"id": 4, "status": 1, "seasons": [{"seasonNumber": 2, "status": 1}]}]}})");
  Item show = seerr::parseTv(tv);
  CHECK(show.tvdbId == "121361" && show.status == "Continuing" && show.request.status == RequestStatus::Partial);
  CHECK(show.request.seasons.size() == 3 && show.childCount == 3);
  CHECK(show.request.seasons[0].status == RequestStatus::Available);
  CHECK(show.request.seasons[1].status == RequestStatus::Pending && show.request.seasons[1].name == "Season 2");
  CHECK(show.request.seasons[2].status == RequestStatus::None);
  std::vector<Item> seasons = seerr::parseSeasonItems(tv);
  CHECK(seasons.size() == 3 && seasons[1].id == "tmdb:tv:1399:s2" && seasons[1].childCount == 10);

  CHECK(seerr::tmdbSize(ImageKind::Primary, 240) == "w342" && seerr::tmdbSize(ImageKind::Backdrop, 1920) == "original");
  CHECK(seerr::sessionCookie({"_csrf=1; Path=/", "connect.sid=s%3Aab.cd; Path=/; HttpOnly"}) == "connect.sid=s%3Aab.cd");
  auto me = nlohmann::json::parse(R"({"id": 3, "permissions": 32})");
  auto quota = nlohmann::json::parse(R"({"movie": {"limit": 5, "days": 7, "used": 5, "remaining": 0, "restricted": true},
                                         "tv": {"limit": 0, "used": 2, "restricted": false}})");
  RequestAccess a = seerr::parseAccess(me, quota);
  CHECK(a.movies && a.shows && a.moviesLeft == 0 && a.movieLimit == 5 && a.showsLeft == -1);
}

// What a title's state reads as, from media status, requests and downloads.
static void testRequestStates() {
  using namespace media;
  auto state = [](const char* text) { return seerr::parseMediaInfo(nlohmann::json::parse(text)); };
  CHECK(seerr::parseMediaInfo(nlohmann::json()).status == RequestStatus::None);
  CHECK(state(R"({"status": 2})").status == RequestStatus::Pending);
  CHECK(state(R"({"status": 3})").status == RequestStatus::Approved);
  RequestInfo d = state(R"({"status": 3, "downloadStatus": [{"size": 1000, "sizeLeft": 750}, {"size": 1000, "sizeLeft": 750}]})");
  CHECK(d.status == RequestStatus::Downloading && near(d.progress, 0.25f));
  CHECK(state(R"({"status": 3, "requests": [{"id": 1, "status": 4}]})").status == RequestStatus::Failed);
  CHECK(state(R"({"status": 1, "requests": [{"id": 1, "status": 2}, {"id": 2, "status": 3}]})").status ==
        RequestStatus::Declined);
  CHECK(state(R"({"status": 7, "requests": [{"id": 1, "status": 5}]})").status == RequestStatus::None);
  CHECK(state(R"({"status": 5, "jellyfinMediaId": "x"})").libraryId == "x");

  auto req = nlohmann::json::parse(R"({"id": 9, "status": 2, "type": "movie", "createdAt": "2026-11-01T10:00:00.000Z",
                                       "media": {"tmdbId": 603, "status": 5, "jellyfinMediaId": "jf1"}})");
  RequestInfo ri = seerr::parseRequestState(req);
  CHECK(ri.status == RequestStatus::Available && ri.libraryId == "jf1" && ri.requested > 1700000000);
  req["status"] = 3;
  CHECK(seerr::parseRequestState(req).status == RequestStatus::Declined);

  using K = RequestOutcome::Kind;
  CHECK(seerr::parseRequestAnswer(201, R"({"id": 1, "status": 1, "media": {"status": 2}})").info.status ==
        RequestStatus::Pending);
  CHECK(seerr::parseRequestAnswer(403, R"({"message": "Movie Quota exceeded."})").kind == K::Quota);
  CHECK(seerr::parseRequestAnswer(403, R"({"message": "You do not have permission to make movie requests."})").kind ==
        K::NoPermission);
  CHECK(seerr::parseRequestAnswer(403, R"({"status": 403, "error": "You do not have permission to access this endpoint"})")
            .kind == K::SignedOut);
  CHECK(seerr::parseRequestAnswer(409, R"({"message": "Request for this media already exists."})").kind == K::Exists);
  CHECK(seerr::parseRequestAnswer(202, R"({"message": "No seasons available to request"})").kind == K::Nothing);
}

// Library first; a Seerr title the library has (by TMDB id, TVDB id or
// Seerr's link to the library item) shows once.
static void testSearchMerge() {
  using namespace media;
  auto lib = [](const char* id, ItemKind k, const char* tmdb, const char* tvdb) {
    SearchResult r;
    r.item.id = id;
    r.item.kind = k;
    r.item.tmdbId = tmdb;
    r.item.tvdbId = tvdb;
    return r;
  };
  auto ext = [](ItemKind k, const char* tmdb, const char* tvdb, const char* libraryId) {
    Item it;
    it.kind = k;
    it.tmdbId = tmdb;
    it.tvdbId = tvdb;
    it.id = requestItemId(k, tmdb);
    it.request.libraryId = libraryId;
    return it;
  };
  std::vector<SearchResult> library = {lib("a", ItemKind::Movie, "1", ""), lib("b", ItemKind::Series, "", "7"),
                                       lib("c", ItemKind::Episode, "", ""), lib("d", ItemKind::Movie, "", "")};
  std::vector<Item> found = {ext(ItemKind::Movie, "1", "", ""),    // same TMDB id
                             ext(ItemKind::Series, "2", "7", ""),  // same TVDB id
                             ext(ItemKind::Movie, "3", "", "d"),   // Seerr links it to "d"
                             ext(ItemKind::Series, "1", "", ""),   // a show with a movie's id: kept
                             ext(ItemKind::Movie, "4", "", "")};
  std::vector<SearchResult> out = seerr::mergeSearch(library, found);
  CHECK(out.size() == 6);
  CHECK(out[0].item.id == "a" && out[3].item.id == "d" && out[3].source == SearchResult::Source::Library);
  CHECK(out[4].item.id == "tmdb:tv:1" && out[4].source == SearchResult::Source::Request);
  CHECK(out[5].item.id == "tmdb:movie:4");
}

// Answers requests from a table; fails everything while `down` is set.
class FakeTransport : public net::Transport {
 public:
  std::atomic<int> calls{0};
  std::atomic<bool> down{false};
  net::Response send(const net::Request& r) override {
    ++calls;
    net::Response res;
    if (down) {
      res.error = "Couldn't connect to server";
      return res;
    }
    res.status = 200;
    if (r.url.find("/Items/m1") != std::string::npos)
      res.body = R"({"Id":"m1","Type":"Movie","Name":"Fresh name"})";
    else if (r.url.find("/Shows/s1/Episodes") != std::string::npos)
      res.body = R"({"Items":[{"Id":"e1","Type":"Episode","MediaSources":[{"Id":"a","Size":1000},{"Id":"b","Size":9}]},
                    {"Id":"e2","Type":"Episode","MediaSources":[{"Id":"c","Size":500}]},
                    {"Id":"e3","Type":"Episode"}]})";
    else
      res.status = 404;
    return res;
  }
};

static void testRepositoryCache() {
  using namespace media;
  MainQueue main;
  FakeTransport t;
  CacheStore store;
  CHECK(store.open(":memory:"));
  Session s;
  s.serverUrl = "http://fake";
  s.userId = "u";
  s.accessToken = "t";
  JellyfinRepository repo(s, &store, &t, &main, 2);
  std::vector<Result<Item>> got;
  auto run = [&](size_t want) {
    auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (got.size() < want && std::chrono::steady_clock::now() < until) {
      main.drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  };
  auto cb = [&](const Result<Item>& r) { got.push_back(r); };

  // Empty store: one fresh answer, which lands in the store.
  repo.item("m1", cb);
  run(1);
  CHECK(got.size() == 1 && got[0].ok && !got[0].cached && got[0].final && got[0].value.name == "Fresh name");
  // Now the store answers first, then the server.
  got.clear();
  repo.item("m1", cb);
  run(2);
  CHECK(got.size() == 2 && got[0].cached && !got[0].final && got[0].value.name == "Fresh name");
  CHECK(got[1].ok && !got[1].cached && got[1].final);
  // Download sizes: the first source of each episode, summed; a film's
  // known size without asking.
  std::vector<Result<int64_t>> sizes;
  auto sizeCb = [&](const Result<int64_t>& r) { sizes.push_back(r); };
  Item show;
  show.id = "s1";
  show.kind = ItemKind::Series;
  repo.downloadSize(show, sizeCb);
  Item film;
  film.id = "m2";
  film.kind = ItemKind::Movie;
  film.sources.push_back({});
  film.sources[0].size = 42;
  repo.downloadSize(film, sizeCb);
  for (int i = 0; i < 1500 && sizes.size() < 2; ++i) {
    main.drain();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(sizes.size() == 2);
  CHECK(sizes.size() == 2 && sizes[0].ok && sizes[1].ok && sizes[0].value + sizes[1].value == 1542);
  CHECK(bytesText(4200000000) == "4.2 GB" && bytesText(850000000) == "850 MB" && bytesText(123000000000) == "123 GB");

  // Server gone: the cached copy still comes, then a failure marked cached.
  t.down = true;
  got.clear();
  repo.item("m1", cb);
  run(2);
  CHECK(got.size() == 2 && got[0].ok && got[0].cached && !got[1].ok && got[1].cached && got[1].final);
  CHECK(!repo.reachable());

  // Sessions are saved owner-only.
  std::string dir = (std::filesystem::temp_directory_path() / "manatee-test-session").string();
  std::filesystem::create_directories(dir);
  CHECK(saveSession(dir + "/session.json", s));
  struct stat st {};
  CHECK(stat((dir + "/session.json").c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
  Session back;
  CHECK(loadSession(dir + "/session.json", back) && back.accessToken == "t");
  std::filesystem::remove_all(dir);
  CHECK(normalizeServerUrl(" host:8096/ ") == "http://host:8096");
}

static void testVirtualList() {
  using namespace ui;
  FontSystem fonts;  // layout of plain nodes needs no fonts loaded
  Node root;
  auto* list = root.add<VirtualList>(Vec2{200, 300}, 20, 0);
  list->width = 1000;
  list->height = 340;
  list->padding = Insets{100, 20, 100, 20};
  int created = 0;
  list->create = [&] {
    ++created;
    auto n = std::make_unique<Node>();
    n->focusable = true;
    return n;
  };
  list->bind = [](Node*, int) {};
  list->setCount(100);
  layout(root, {0, 0, 1000, 400}, fonts);
  root.animate(0.016f);
  // Only what shows (about 4 items) plus the margin gets built.
  CHECK(created > 0 && created <= 8);
  Node* first = list->built(0);
  CHECK(first && near(first->frame.x, 100));

  // Focus moves right past the view: the list scrolls, builds ahead and
  // keeps the focused item.
  FocusManager focus;
  focus.setScopes({{&root, {0, 0}, 1, false}});
  focus.setFocus(first);
  for (int i = 0; i < 6; ++i) {
    CHECK(focus.move(Dir::Right));
    for (int f = 0; f < 120; ++f) {
      root.animate(1.0f / 60);
      if (root.layoutDirty) layout(root, {0, 0, 1000, 400}, fonts);
    }
  }
  CHECK(list->focusedIndex() == 6);
  Node* f = focus.focused();
  CHECK(f && list->indexOf(f) == 6);
  // Fully in view, inside the reveal margin.
  CHECK(f && f->frame.x >= list->revealMargin - 1 && f->frame.right() <= 1000 - list->revealMargin + 1);
  CHECK(created <= 14);  // nodes are reused, not made per item (6 moves, ~4 visible)
  // Shrinking the count keeps a valid focus index.
  list->setCount(3);
  CHECK(list->focusedIndex() == 2);
}

static std::string tempDir(const char* name) {
  std::string dir = (std::filesystem::temp_directory_path() / name).string();
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  return dir;
}

static std::string readFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

// A version 1 store (phase 2) opens as version 2 with its cache intact.
// The one file called `name` under `dir`, or "".
static std::string findFile(const std::string& dir, const std::string& name) {
  std::error_code ec;
  for (auto it = std::filesystem::recursive_directory_iterator(dir, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
    if (it->path().filename() == name) return it->path().string();
  return {};
}

static void testStoreMigration() {
  using namespace media;
  std::string dir = tempDir("manatee-test-migrate");
  std::string path = dir + "/meta.db";
  sqlite3* db = nullptr;
  sqlite3_open(path.c_str(), &db);
  sqlite3_exec(db,
               "CREATE TABLE entries(key TEXT PRIMARY KEY, value TEXT NOT NULL, updated INTEGER NOT NULL);"
               "INSERT INTO entries VALUES('home', '{}', 1); PRAGMA user_version=1;",
               nullptr, nullptr, nullptr);
  sqlite3_close(db);
  CacheStore store;
  CHECK(store.open(path));
  std::string v;
  CHECK(store.get("home", v) && v == "{}");
  int version = 0;
  store.with([&](sqlite3* d) {
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(d, "PRAGMA user_version", -1, &st, nullptr);
    if (sqlite3_step(st) == SQLITE_ROW) version = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
  });
  CHECK(version == CacheStore::kSchemaVersion);
  DownloadRow r;
  r.itemId = "e1";
  r.kind = ItemKind::Episode;
  r.volume = "internal";
  r.item.name = "Pilot";
  offline_store::saveDownload(store, r);
  r.state = DownloadState::Done;
  offline_store::saveDownload(store, r);  // upsert keeps one row
  auto rows = offline_store::loadDownloads(store);
  CHECK(rows.size() == 1 && rows[0].state == DownloadState::Done && rows[0].item.name == "Pilot");
  store.close();
  std::filesystem::remove_all(dir);
}

class FakeVolumes : public media::VolumeSource {
 public:
  std::string table;
  int64_t freeBytes = int64_t(1) << 40;
  std::string mounts() override { return table; }
  bool space(const std::string&, int64_t& total, int64_t& free) override {
    total = int64_t(2) << 40;
    free = freeBytes;
    return true;
  }
};

// Files on the headset: places, folder listing, item ids.
static void testLocalFiles() {
  using namespace media;
  CHECK(isVideoFile("a.mkv") && isVideoFile("B.MP4") && isVideoFile("x.y.webm"));
  CHECK(!isVideoFile("a.srt") && !isVideoFile("mkv") && !isVideoFile("notes.txt") && !isVideoFile(".mp4x"));
  std::string mounts = "proc /proc proc rw 0 0\n"
                       "/dev/nvme0n1p2 / ext4 rw 0 0\n"
                       "tmpfs /run/media/deck/tmp tmpfs rw 0 0\n"
                       "/dev/mmcblk0p1 /run/media/deck/MY\\040CARD exfat rw 0 0\n"
                       "/dev/sda1 /run/media/deck/sda1 vfat rw 0 0\n"
                       "/dev/sdb1 /home/deck/other ext4 rw 0 0\n";
  auto places = localPlaces("/home/deck", mounts, {"/run/media/"});
  CHECK(places.size() == 3);
  CHECK(places.size() == 3 && places[0].name == "Videos" && places[0].path == "/home/deck/Videos" && !places[0].removable);
  CHECK(places.size() == 3 && places[1].card && places[1].name == "microSD card \xC2\xB7 MY CARD" &&
        places[1].path == "/run/media/deck/MY CARD");
  CHECK(places.size() == 3 && !places[2].card && places[2].removable && places[2].name == "USB drive");

  std::string dir = tempDir("manatee-test-files");
  auto touch = [](const std::string& p, size_t n) {
    std::ofstream f(p);
    f << std::string(n, 'x');
  };
  std::filesystem::create_directories(dir + "/b shows");
  std::filesystem::create_directories(dir + "/A films");
  std::filesystem::create_directories(dir + "/.hidden");
  touch(dir + "/zeta.MKV", 10);
  touch(dir + "/Alpha.mp4", 20);
  touch(dir + "/alpha.srt", 5);
  touch(dir + "/.secret.mp4", 5);
  std::vector<LocalEntry> list;
  std::string error;
  CHECK(listFolder(dir, list, error) && error.empty());
  CHECK(list.size() == 4);
  if (list.size() == 4) {
    CHECK(list[0].folder && list[0].name == "A films");
    CHECK(list[1].folder && list[1].name == "b shows");
    CHECK(!list[2].folder && list[2].name == "Alpha.mp4" && list[2].size == 20 && list[2].path == dir + "/Alpha.mp4");
    CHECK(!list[3].folder && list[3].name == "zeta.MKV" && list[3].modified > 0);
  }
  CHECK(!listFolder(dir + "/missing", list, error) && !error.empty() && list.empty());

  Item it = localFileItem("/home/deck/Videos/My Film.2019.mkv");
  CHECK(it.id.rfind("web:file:", 0) == 0 && it.id.size() == 9 + 16 && isWebId(it.id));
  CHECK(it.name == "My Film.2019" && it.kind == ItemKind::Video && isPlayable(it));
  CHECK(localFileItem("/a.mkv").id != localFileItem("/b.mkv").id);
  CHECK(localFileItem("/a.mkv").id == localFileItem("/a.mkv").id);
  std::filesystem::remove_all(dir);
}

// Stills for the Files page: where they come from, what part of the frame
// they show, the cache and its worker.
static void testStillShape() {
  CHECK(stillTime(120) == 60 && stillTime(0.5) == 0.25);
  CHECK(stillTime(0) == 0 && stillTime(-3) == 0 && stillTime(NAN) == 0 && stillTime(INFINITY) == 0);

  auto shape = [](const char* id, int w, int h, double sar = 1) {
    VideoLayout l;
    CHECK(layoutFromId(id, l));
    return stillShape(l, w, h, sar, 640, 480);
  };
  auto sized = [](const StillShape& s, int w, int h) { return s.width == w && s.height == h; };
  auto crop = [](const StillShape& s, int x, int y, int w, int h) {
    return s.crop.x == x && s.crop.y == y && s.crop.w == w && s.crop.h == h;
  };
  StillShape s = shape("flat", 1920, 1080);
  CHECK(sized(s, 640, 360) && crop(s, 0, 0, 1920, 1080));
  CHECK(sized(shape("flat", 320, 180), 320, 180));          // never larger than the video
  CHECK(sized(shape("flat", 720, 576, 64 / 45.0), 640, 360));  // a DVD's wide pixels
  CHECK(sized(shape("flat", 1080, 1920), 270, 480));
  // One eye, at a film's shape whether its half is squeezed or not.
  s = shape("sbs-half", 1920, 1080);
  CHECK(sized(s, 640, 360) && crop(s, 2, 0, 956, 1080));
  s = shape("sbs-full", 3840, 1080);
  CHECK(sized(s, 640, 360) && crop(s, 2, 0, 1916, 1080));
  s = shape("tb-half", 1920, 1080);
  CHECK(sized(s, 640, 360) && crop(s, 0, 2, 1920, 536));
  s = shape("tb-full-swap", 1920, 2160);  // the left eye is the lower half
  CHECK(sized(s, 640, 360) && crop(s, 0, 1082, 1920, 1076));
  s = shape("180-sbs", 7680, 3840);
  CHECK(sized(s, 480, 480) && crop(s, 2, 0, 3836, 3840));
  CHECK(sized(shape("360", 3840, 1920), 640, 320));
  CHECK(sized(shape("360-tb", 3840, 3840), 640, 320));
  s = shape("flat", 10000, 10);
  CHECK(s.width == 640 && s.height >= 8);

  // SDR white stays near white, the peak lands on 1, always rising.
  CHECK(near(toneMap(0.3f, 10), 0.3f) && near(toneMap(0.5f, 10), 0.5f) && near(toneMap(10, 10), 1, 1e-3f));
  CHECK(toneMap(1, 10) > 0.6f && toneMap(1, 10) < 0.95f && near(toneMap(0.8f, 1), 0.8f) && toneMap(5, 1) == 1);
  for (float x = 0; x < 9.9f; x += 0.1f) CHECK(toneMap(x + 0.1f, 10) > toneMap(x, 10));

  // Software decoders only.
  bool h264 = false, hevc = false;
  for (const std::string& n : stillDecoders()) {
    CHECK(n.find("v4l2m2m") == std::string::npos && n.find("cuvid") == std::string::npos &&
          n.find("_qsv") == std::string::npos);
    h264 |= n == "h264";
    hevc |= n == "hevc";
  }
  CHECK(h264 && hevc);
}

static void testStillCache() {
  std::string dir = tempDir("manatee-test-stills");
  std::string key = StillCache::keyFor("/v/a.mkv", 10, 20, "");
  CHECK(key == StillCache::keyFor("/v/a.mkv", 10, 20, ""));
  CHECK(key != StillCache::keyFor("/v/b.mkv", 10, 20, "") && key != StillCache::keyFor("/v/a.mkv", 11, 20, ""));
  CHECK(key != StillCache::keyFor("/v/a.mkv", 10, 21, "") && key != StillCache::keyFor("/v/a.mkv", 10, 20, "180-sbs"));
  CHECK(StillCache::fileFor("/c", key) == StillCache::fileFor("/c", key));
  CHECK(StillCache::fileFor("/c", key) != StillCache::fileFor("/c", key + "x"));

  std::atomic<int> made{0}, stopped{0};
  StillCache::Options o;
  o.dir = dir + "/stills";
  o.dwellMs = 40;
  o.make = [&](const std::string& path, const std::string&, const std::atomic<bool>& cancel, VideoStill& out,
               std::string& error) {
    if (path == "/slow") {
      while (!cancel) std::this_thread::sleep_for(std::chrono::milliseconds(1));
      ++stopped;
      return false;
    }
    ++made;
    out.duration = 61.5;
    out.videoWidth = 1920;
    out.videoHeight = 1080;
    if (path == "/broken") return false;
    out.width = 64;
    out.height = 36;
    out.rgb.assign(64 * 36 * 3, 200);
    return true;
  };
  MainQueue q;
  // Frames as the app runs them, until `path` is known.
  auto ask = [&](StillCache& c, const char* path, int ms = 2000) -> const StillInfo* {
    for (int t = 0; t < ms; t += 2) {
      q.drain();
      const StillInfo* s = c.get(path, 1, 2);
      c.endFrame(true);
      if (s) return s;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return nullptr;
  };
  {
    StillCache c(o, &q);
    // A ray sweeping over rows makes nothing.
    for (int i = 0; i < 20; ++i) ask(c, ("/sweep" + std::to_string(i)).c_str(), 4);
    CHECK(made == 0 && c.busy());
    const StillInfo* s = ask(c, "/a");
    CHECK(s && s->ok && made == 1 && !c.busy());
    CHECK(s && near(float(s->duration), 61.5f) && s->videoWidth == 1920 && s->videoHeight == 1080);
    CHECK(s && s->file.rfind(o.dir, 0) == 0);
    CHECK(c.get("/a", 1, 2) && made == 1);  // at once the second time
    // The JPEG still reads as one with the facts in it.
    std::ifstream f(s ? s->file : "", std::ios::binary);
    std::stringstream bytes;
    bytes << f.rdbuf();
    std::string b = bytes.str();
    auto img = media::decodeImage(reinterpret_cast<const uint8_t*>(b.data()), b.size());
    CHECK(img && img->width == 64 && img->height == 36);

    s = ask(c, "/broken");
    CHECK(s && !s->ok && near(float(s->duration), 61.5f) && made == 2);
    ask(c, "/broken");
    CHECK(made == 2);  // not tried again and again

    // A job stops when the page asks for another file, for none, or when a
    // video starts, which also keeps new ones from starting.
    ask(c, "/slow", 100);
    CHECK(c.busy() && ask(c, "/b") && stopped == 1);
    ask(c, "/slow", 100);
    c.endFrame(true);
    c.endFrame(true);
    CHECK(!c.busy());
    ask(c, "/slow", 100);
    c.get("/slow", 1, 2);
    c.endFrame(false);
    CHECK(!c.busy() && !c.get("/new", 1, 2) && !c.busy());
    CHECK(ask(c, "/c") && stopped == 3);
    ask(c, "/slow", 100);
  }
  CHECK(stopped == 4);  // closing the cache stops the last one
  q.drain();            // late answers to a cache that is gone

  // The next run finds them on disk, without the wait.
  {
    StillCache::Options again = o;
    again.dwellMs = 60000;
    int before = made;
    StillCache c(again, &q);
    const StillInfo* s = ask(c, "/a");
    CHECK(s && s->ok && s->videoWidth == 1920 && near(float(s->duration), 61.5f) && made == before);
  }
  // A worker stuck in a read does not hold up closing.
  {
    auto release = std::make_shared<std::atomic<bool>>(false);
    StillCache::Options stuck = o;
    stuck.make = [release](const std::string&, const std::string&, const std::atomic<bool>&, VideoStill&, std::string&) {
      while (!*release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
      return false;
    };
    auto start = std::chrono::steady_clock::now();
    {
      StillCache c(stuck, &q);
      ask(c, "/stuck", 100);
      start = std::chrono::steady_clock::now();
    }
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(1000));
    *release = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  // Over the limit the oldest go.
  std::string full = dir + "/full";
  std::filesystem::create_directories(full);
  for (int i = 0; i < 10; ++i) {
    std::string p = full + "/" + std::to_string(i);
    std::ofstream(p) << std::string(100, 'x');
    std::filesystem::last_write_time(p, std::filesystem::file_time_type::clock::now() - std::chrono::hours(10 - i));
  }
  media::trimDir(full, 500);
  CHECK(!std::filesystem::exists(full + "/0") && std::filesystem::exists(full + "/9"));
  std::filesystem::remove_all(dir);
}

// Real files, made with ffmpeg; skipped where the program is missing.
static void testMakeStill() {
  std::string dir = tempDir("manatee-test-makestill");
  std::atomic<bool> go{false}, cancelled{true};
  VideoStill s;
  std::string error;
  auto junk = [&](const std::string& name, const std::string& bytes) {
    std::ofstream(dir + "/" + name, std::ios::binary) << bytes;
    return dir + "/" + name;
  };
  CHECK(!makeStill(dir + "/missing.mkv", "", go, s, error) && !error.empty());
  CHECK(!makeStill(junk("empty.mp4", ""), "", go, s, error));
  CHECK(!makeStill(junk("text.mkv", std::string(5000, 'x')), "", go, s, error) && s.rgb.empty());
  CHECK(!makeStill(junk("list.mkv", "#EXTM3U\n#EXT-X-TARGETDURATION:5\n#EXTINF:5,\nhttp://127.0.0.1:9/a.ts\n"), "", go,
                   s, error));

  if (std::system("ffmpeg -version >/dev/null 2>&1") != 0) {
    std::printf("SKIP stills from real files: no ffmpeg\n");
    std::filesystem::remove_all(dir);
    return;
  }
  auto ff = [&](const std::string& args) {
    return std::system(("cd '" + dir + "' && ffmpeg -nostdin -v error -y " + args + " >/dev/null 2>&1").c_str()) == 0;
  };
  auto still = [&](const char* name, const char* layout = "") {
    return makeStill(dir + "/" + name, layout, go, s, error);
  };
  // The color at a point given in fractions of the picture.
  auto is = [&](float fx, float fy, int r, int g, int b) {
    if (s.rgb.empty()) return false;
    const uint8_t* p = &s.rgb[(size_t(fy * s.height) * s.width + size_t(fx * s.width)) * 3];
    return std::abs(p[0] - r) < 24 && std::abs(p[1] - g) < 24 && std::abs(p[2] - b) < 24;
  };
  // Red for two seconds, then green, then blue, a keyframe a second.
  const std::string three = "-f lavfi -i color=red:s=320x180:r=10:d=2 -f lavfi -i color=0x00ff00:s=320x180:r=10:d=2 "
                            "-f lavfi -i color=blue:s=320x180:r=10:d=2 -filter_complex '[0][1][2]concat=n=3' ";
  const std::string enc = "-c:v mpeg4 -q:v 2 -g 10 ";
  if (!ff(three + enc + "plain.mkv")) {
    std::printf("SKIP stills from real files: ffmpeg made no clip\n");
    std::filesystem::remove_all(dir);
    return;
  }
  CHECK(still("plain.mkv") && s.width == 320 && s.height == 180 && is(0.5f, 0.5f, 0, 255, 0));
  CHECK(near(float(s.duration), 6, 0.2f) && s.videoWidth == 320 && s.videoHeight == 180);
  // Stopped before it starts.
  CHECK(!makeStill(dir + "/plain.mkv", "", cancelled, s, error) && s.rgb.empty());

  // Cut short: the middle is gone, so the start.
  CHECK(ff(three + enc + "-movflags +faststart whole.mp4"));
  std::filesystem::copy_file(dir + "/whole.mp4", dir + "/cut.mp4");
  std::filesystem::resize_file(dir + "/cut.mp4", std::filesystem::file_size(dir + "/cut.mp4") * 4 / 10);
  CHECK(still("whole.mp4") && is(0.5f, 0.5f, 0, 255, 0));
  CHECK(still("cut.mp4") && is(0.5f, 0.5f, 255, 0, 0));
  // No index and no duration (written to a pipe).
  CHECK(std::system(("cd '" + dir + "' && ffmpeg -nostdin -v error " + three + enc +
                     "-f matroska - 2>/dev/null | cat > piped.mkv")
                        .c_str()) == 0);
  CHECK(still("piped.mkv") && (is(0.5f, 0.5f, 255, 0, 0) || is(0.5f, 0.5f, 0, 255, 0)));
  CHECK(ff(three + "-c:v mpeg2video -q:v 2 -g 10 stream.ts"));
  // A transport stream has no index: the first keyframe after the middle.
  CHECK(still("stream.ts") && is(0.5f, 0.5f, 0, 0, 255));

  // Sound only, and sound with a cover.
  CHECK(ff("-f lavfi -i sine=d=2 -c:a aac sound.mp4"));
  CHECK(!still("sound.mp4") && s.duration > 1 && s.videoWidth == 0);
  CHECK(ff("-f lavfi -i sine=d=2 -f lavfi -i color=red:s=64x64:d=0.1 -map 0 -map 1 -frames:v 1 -c:a aac -c:v mjpeg "
           "-disposition:v attached_pic cover.mp4"));
  CHECK(!still("cover.mp4") && s.rgb.empty());

  // Wide pixels, and a phone's video turned a quarter.
  CHECK(ff("-f lavfi -i color=red:s=160x180:r=10:d=1 -vf setsar=2 " + enc + "wide.mkv"));
  CHECK(still("wide.mkv") && s.width == 320 && s.height == 180);
  CHECK(ff("-f lavfi -i color=red:s=320x180:r=10:d=1 -vf drawbox=x=160:w=160:h=180:t=fill:c=blue " + enc + "flat.mp4"));
  CHECK(ff("-display_rotation -90 -i flat.mp4 -c copy turned.mp4"));
  CHECK(still("turned.mp4") && s.width == 180 && s.height == 320 && s.videoWidth == 180 && s.videoHeight == 320);
  CHECK(is(0.5f, 0.2f, 255, 0, 0) && is(0.5f, 0.8f, 0, 0, 255));  // clockwise: the left end is up

  // 3D and 180: the left eye alone, from the name, the pick or the mark.
  const std::string eyes = "-f lavfi -i color=red:s=640x320:r=10:d=1 -vf drawbox=x=320:w=320:h=320:t=fill:c=blue ";
  CHECK(ff(eyes + enc + "a_180_LR.mkv") && ff(eyes + enc + "b.mkv"));
  CHECK(still("a_180_LR.mkv") && s.width == s.height && is(0.02f, 0.5f, 255, 0, 0) && is(0.98f, 0.5f, 255, 0, 0));
  CHECK(still("b.mkv") && s.width == 640 && is(0.9f, 0.5f, 0, 0, 255));
  CHECK(still("b.mkv", "sbs-half-swap") && s.width == 640 && s.height == 320 && is(0.02f, 0.5f, 0, 0, 255));
  CHECK(ff(eyes + enc + "-metadata:s:v:0 stereo_mode=left_right marked.mkv"));
  CHECK(still("marked.mkv") && is(0.98f, 0.5f, 255, 0, 0));

  // HDR: the grey a screen shows at 203 nits (SDR white) is light, not the
  // dull grey of the code value, and black stays black.
  if (ff("-f lavfi -i color=black:s=320x180:r=10:d=1 -vf "
         "format=yuv420p10le,drawbox=x=0:w=160:h=180:t=fill:c=0x949494,setparams=color_primaries=bt2020:color_trc="
         "smpte2084:colorspace=bt2020nc:range=tv -c:v ffv1 hdr.mkv")) {
    CHECK(still("hdr.mkv") && is(0.8f, 0.5f, 0, 0, 0));
    CHECK(s.rgb.size() > 0 && s.rgb[size_t(90 * 320 + 80) * 3] > 225);
  }
  std::filesystem::remove_all(dir);
}

static void testVolumes() {
  using namespace media;
  std::string dir = tempDir("manatee-test-volumes");
  std::string sd = dir + "/run/media/deck/MY CARD", usb = dir + "/run/media/deck/sda1";
  std::filesystem::create_directories(sd);
  std::filesystem::create_directories(usb);
  std::string sdEsc = dir + "/run/media/deck/MY\\040CARD";
  FakeVolumes src;
  src.table = "proc /proc proc rw 0 0\n"
              "/dev/nvme0n1p2 / ext4 rw 0 0\n"
              "tmpfs " + dir + "/run/media/deck/tmp tmpfs rw 0 0\n"
              "/dev/mmcblk0p1 " + sdEsc + " exfat rw 0 0\n"
              "/dev/sda1 " + usb + " vfat rw 0 0\n";
  VolumeList vols(&src, dir + "/internal");
  vols.removablePrefixes = {dir + "/run/media/"};
  auto list = vols.list();
  CHECK(list.size() == 3 && list[0].id == VolumeList::kInternal && list[0].available);
  CHECK(list.size() == 3 && list[1].label == "microSD card \xC2\xB7 MY CARD" && list[1].path == sd + "/manatee");
  CHECK(list.size() == 3 && list[2].label == "USB drive" && list[2].removable);
  // Preparing a card writes a marker; it keeps its id wherever it mounts.
  Volume card = list[1];
  CHECK(vols.prepare(card) && card.id.rfind("card-", 0) == 0);
  Volume found;
  CHECK(vols.find(card.id, found) && found.path == sd + "/manatee");
  // Card out: its folder is still there, but it is not mounted.
  src.table = "/dev/sda1 " + usb + " vfat rw 0 0\n";
  CHECK(!vols.find(card.id, found));
  CHECK(vols.list().size() == 2);
  std::filesystem::remove_all(dir);
}

// The app was called matinee: its folders move to the new name once, a
// card keeps its downloads and id, and the old unit goes.
static void testOldName() {
  namespace fs = std::filesystem;
  std::string dir = tempDir("manatee-test-oldname");
  auto write = [](const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path) << text;
  };
  std::string note;
  // Nothing there: the new folder, nothing done.
  CHECK(adoptOldDir(dir + "/a/matinee", dir + "/a/manatee", true, note) == dir + "/a/manatee" && note.empty());
  // Only the old one: moved with what is in it.
  write(dir + "/b/matinee/device-id", "dev-1\n");
  write(dir + "/b/matinee/downloads/m1/film.mkv", "x");
  CHECK(adoptOldDir(dir + "/b/matinee", dir + "/b/manatee", true, note) == dir + "/b/manatee");
  CHECK(!note.empty() && !fs::exists(dir + "/b/matinee"));
  CHECK(readFile(dir + "/b/manatee/device-id") == "dev-1\n" && fs::exists(dir + "/b/manatee/downloads/m1/film.mkv"));
  // Both: the new one wins and the old one is left alone.
  write(dir + "/c/matinee/settings.conf", "old");
  write(dir + "/c/manatee/settings.conf", "new");
  note.clear();
  CHECK(adoptOldDir(dir + "/c/matinee", dir + "/c/manatee", true, note) == dir + "/c/manatee" && note.empty());
  CHECK(readFile(dir + "/c/matinee/settings.conf") == "old");
  // An old app still runs: its folder is used as it is.
  write(dir + "/d/matinee/session.json", "{}");
  CHECK(adoptOldDir(dir + "/d/matinee", dir + "/d/manatee", false, note) == dir + "/d/matinee");
  CHECK(fs::exists(dir + "/d/matinee/session.json") && !fs::exists(dir + "/d/manatee"));
  // The move fails (the new place is under a file): the old folder stays in use.
  write(dir + "/e/matinee/session.json", "{}");
  write(dir + "/e/file", "");
  note.clear();
  CHECK(adoptOldDir(dir + "/e/matinee", dir + "/e/file/manatee", true, note) == dir + "/e/matinee");
  CHECK(note.find("could not move") != std::string::npos && fs::exists(dir + "/e/matinee/session.json"));

  // A card with downloads under the old name: the folder moves, the id
  // comes from the old marker, and the marker gets the new name.
  {
    using namespace media;
    std::string sd = dir + "/run/media/deck/SD";
    write(sd + "/matinee/.matinee-volume", "card-0123456789ab\n");
    write(sd + "/matinee/e4e2/m1/film.mkv", "x");
    FakeVolumes src;
    src.table = "/dev/mmcblk0p1 " + sd + " ext4 rw 0 0\n";
    VolumeList vols(&src, dir + "/internal");
    vols.removablePrefixes = {dir + "/run/media/"};
    auto list = vols.list();
    CHECK(list.size() == 2 && list[1].path == sd + "/manatee" && list[1].id == "card-0123456789ab");
    CHECK(fs::exists(sd + "/manatee/e4e2/m1/film.mkv") && !fs::exists(sd + "/matinee"));
    CHECK(readFile(sd + "/manatee/.manatee-volume") == "card-0123456789ab\n");
    Volume card = list[1];
    CHECK(vols.prepare(card) && card.id == "card-0123456789ab");
    // A card the old folder cannot leave (here its top folder is read
    // only) keeps using it, old marker and all.
    std::string sd2 = dir + "/run/media/deck/SD2";
    write(sd2 + "/matinee/.matinee-volume", "card-ba9876543210\n");
    fs::permissions(sd2, fs::perms::owner_read | fs::perms::owner_exec);
    src.table = "/dev/mmcblk1p1 " + sd2 + " ext4 rw 0 0\n";
    list = vols.list();
    if (geteuid() != 0)
      CHECK(list.size() == 2 && list[1].path == sd2 + "/matinee" && list[1].id == "card-ba9876543210");
    fs::permissions(sd2, fs::perms::owner_all);
  }

  // The old unit, written by the old app, goes; someone else's is left.
  {
    std::string units = dir + "/units", data = dir + "/olddata";
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    std::string keepRt = rt ? rt : "";
    unsetenv("XDG_RUNTIME_DIR");  // no systemctl calls from a test
    write(units + "/matinee-downloads.service", "# Written by matinee: downloads\n[Unit]\n");
    std::vector<std::string> notes;
    CHECK(media::background::retireOldName(notes, units, data));
    CHECK(!fs::exists(units + "/matinee-downloads.service") && notes.size() == 1);
    write(units + "/matinee-downloads.service", "[Unit]\nDescription=mine\n");
    notes.clear();
    CHECK(media::background::retireOldName(notes, units, data) && notes.empty());
    CHECK(fs::exists(units + "/matinee-downloads.service"));
    // An old app holding the old queue lock: its folders stay put.
    fs::create_directories(data);
    media::background::QueueLock held(data + "/downloads.lock");
    CHECK(held.tryLock());
    CHECK(!media::background::retireOldName(notes, units, data));
    held.release();
    CHECK(media::background::retireOldName(notes, units, data));
    if (!keepRt.empty()) setenv("XDG_RUNTIME_DIR", keepRt.c_str(), 1);
  }
  fs::remove_all(dir);
}

// Serves one movie: metadata, art, a subtitle and the file, with ranges.
// It can drop the connection once at a byte offset, or hold the transfer
// at an offset until released (or cancelled).
class FakeMedia : public net::Transport {
 public:
  std::string blob;
  std::atomic<int64_t> dropAt{-1};
  std::atomic<bool> hold{false};
  std::atomic<int64_t> holdAt{0};
  std::mutex mu;
  std::vector<std::string> ranges;  // Range header of each stream request

  net::Response send(const net::Request& r) override {
    net::Response res;
    const std::string& u = r.url;
    if (u.find("/Items/m1?") != std::string::npos) {
      res.status = 200;
      res.body = R"({"Id":"m1","Type":"Movie","Name":"Clip","RunTimeTicks":600000000,"ImageTags":{"Primary":"p1"},
        "MediaSources":[{"Id":"m1","Container":"mkv","Size":)" + std::to_string(blob.size()) + R"(,
        "MediaStreams":[{"Index":2,"Type":"Subtitle","Codec":"subrip","Language":"eng","IsExternal":true}]}]})";
    } else if (u.find("/Images/") != std::string::npos) {
      res.status = 200;
      res.body = "\xFF\xD8 not really a jpeg";
    } else if (u.find("/Subtitles/") != std::string::npos) {
      res.status = 200;
      res.body = "1\n00:00:01,000 --> 00:00:02,000\nhello\n";
    } else if (u.find("/stream") != std::string::npos) {
      std::string range;
      for (auto& h : r.headers)
        if (h.rfind("Range: ", 0) == 0) range = h.substr(7);
      {
        std::lock_guard<std::mutex> lock(mu);
        ranges.push_back(range);
      }
      int64_t size = int64_t(blob.size()), start = 0;
      if (!range.empty()) start = std::atoll(range.c_str() + 6);
      int status = start > 0 ? 206 : 200;
      std::string cr = "bytes " + std::to_string(start) + "-" + std::to_string(size - 1) + "/" + std::to_string(size);
      if (r.onStart && !r.onStart(status, start > 0 ? cr : "", size - start)) {
        res.error = "aborted";
        res.aborted = true;
        return res;
      }
      for (int64_t pos = start; pos < size;) {
        if (dropAt >= 0 && pos >= dropAt) {
          dropAt = -1;
          res.error = "Connection reset by peer";
          return res;
        }
        while (hold && pos >= holdAt && !(r.cancel && *r.cancel))
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (r.cancel && *r.cancel) {
          res.error = "aborted";
          res.aborted = true;
          return res;
        }
        int64_t n = std::min<int64_t>(64 << 10, size - pos);
        if (dropAt >= 0) n = std::min<int64_t>(n, std::max<int64_t>(1, dropAt - pos));
        if (hold) n = std::min<int64_t>(n, std::max<int64_t>(1, holdAt - pos));
        if (!r.onData(blob.data() + pos, size_t(n))) {
          res.error = "write failed";
          res.aborted = true;
          return res;
        }
        pos += n;
      }
      res.status = status;
    } else {
      res.status = 404;
    }
    return res;
  }
  std::string lastRange() {
    std::lock_guard<std::mutex> lock(mu);
    return ranges.empty() ? "?" : ranges.back();
  }
};

static void testDownloads() {
  using namespace media;
  std::string dir = tempDir("manatee-test-downloads");
  CacheStore store;
  CHECK(store.open(dir + "/meta.db"));
  FakeVolumes src;
  VolumeList vols(&src, dir + "/internal");
  MainQueue main;
  FakeMedia t;
  t.blob.resize(3 << 20);
  for (size_t i = 0; i < t.blob.size(); ++i) t.blob[i] = char((i * 7919) >> 3);
  Item m;
  m.id = "m1";
  m.kind = ItemKind::Movie;
  DownloadManager::Server srv{"http://fake", "u", "d", "Authorization: x"};
  std::string media = dir + "/internal";
  auto waitFor = [&](const std::function<bool()>& pred) {
    for (int i = 0; i < 1500 && !pred(); ++i) {
      main.drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return pred();
  };
  {
    DownloadManager dm(&store, &t, &main, &vols, dir + "/art", "k", 2);
    dm.retryDelay = 0.02;
    dm.setServer(srv);
    // The connection drops part way: it resumes from there with a range.
    t.dropAt = (1 << 20) + 123;
    dm.add(m);
    CHECK(waitFor([&] { return dm.info(m).state == DownloadState::Done; }));
    CHECK(t.ranges.size() == 2 && t.ranges[0].empty() && t.ranges[1] == "bytes=1048699-");
    Playable p;
    CHECK(dm.localPlayable("m1", p) && p.subtitles.size() == 1 && p.subtitles[0].language == "eng");
    CHECK(readFile(p.url) == t.blob && findFile(media, "media.mkv.part").empty());
    CHECK(readFile(p.subtitles[0].url).find("hello") != std::string::npos);
    CHECK(!dm.artPath(ImageRef{"m1", ImageKind::Primary, "p1", 0}).empty());

    // Remove: files and artwork go.
    dm.remove(m);
    CHECK(waitFor([&] { return dm.idle() && findFile(media, "media.mkv").empty(); }));
    CHECK(dm.info(m).state == DownloadState::None && dm.artPath(ImageRef{"m1", ImageKind::Primary, "p1", 0}).empty());

    // Pause mid-transfer keeps the part file; resume asks for the rest.
    t.hold = true;
    t.holdAt = 2 << 20;
    dm.add(m);
    CHECK(waitFor([&] { return dm.info(m).bytes >= (2 << 20); }));
    dm.pause(m, true);
    CHECK(waitFor([&] { return dm.info(m).state == DownloadState::Paused; }));
    CHECK(std::filesystem::file_size(findFile(media, "media.mkv.part")) == size_t(2 << 20));
    t.hold = false;
    dm.pause(m, false);
    CHECK(waitFor([&] { return dm.info(m).state == DownloadState::Done; }));
    CHECK(t.lastRange() == "bytes=2097152-" && readFile(findFile(media, "media.mkv")) == t.blob);
    dm.remove(m);
    CHECK(waitFor([&] { return dm.idle(); }));

    // Quit mid-transfer.
    t.hold = true;
    t.holdAt = 1 << 20;
    dm.add(m);
    CHECK(waitFor([&] { return dm.info(m).bytes >= (1 << 20); }));
  }
  {
    // Next start: still queued, resumes from the synced length.
    t.hold = false;
    DownloadManager dm(&store, &t, &main, &vols, dir + "/art", "k", 2);
    CHECK(dm.info(m).state == DownloadState::Queued);
    dm.setServer(srv);
    CHECK(waitFor([&] { return dm.info(m).state == DownloadState::Done; }));
    CHECK(t.lastRange() == "bytes=1048576-" && readFile(findFile(media, "media.mkv")) == t.blob);
    dm.remove(m);
    CHECK(waitFor([&] { return dm.idle(); }));
    // Not enough room: fails before writing anything.
    src.freeBytes = 1 << 20;
    dm.add(m);
    CHECK(waitFor([&] { return dm.info(m).state == DownloadState::Failed; }));
    CHECK(dm.info(m).error == "Not enough space" && findFile(media, "media.mkv.part").empty());
  }
  store.close();
  std::filesystem::remove_all(dir);
}

static void testSync() {
  using namespace media;
  // The conflict rule.
  LocalState l{"a", 600, false, 2000, true};
  ServerUserData s{false, 100, 1000};
  SyncPlan p = planSync(l, s);
  CHECK(p.send && !p.played && near(float(p.position), 600));  // local is newer
  s.lastPlayed = 3000;
  p = planSync(l, s);
  CHECK(!p.send && near(float(p.position), 100));  // server is newer
  s = {true, 0, 1000};
  p = planSync(l, s);
  CHECK(!p.send && p.played && p.position == 0);  // never un-watched; the server's finish stands
  l.played = true;
  p = planSync(l, s);
  CHECK(p.send && p.played && near(float(p.position), 600));  // a rewatch keeps its point
  l = {"a", 0, false, 500, true};
  p = planSync(l, s);
  CHECK(!p.send && p.played);  // an older "unwatched" does not undo the server
  l = {"a", 0, true, 4000, true};
  s = {false, 300, 1000};
  p = planSync(l, s);
  CHECK(p.send && p.played && p.position == 0);  // finished offline
  // Stopped at 95%: the server counted it as played, and a local copy
  // that missed that sends no resume point, even with a clock ahead.
  l = {"a", 950, false, 5000, true};
  s = {true, 0, 1000};
  p = planSync(l, s);
  CHECK(!p.send && p.played && p.position == 0);
  s = {true, 950, 1000};  // already stuck on the server: left to the cleanup
  CHECK(!planSync(l, s).send);
  // Started again on this device later, stopped at 30%: still goes up.
  l = {"a", 300, true, 5000, true};
  s = {true, 0, 1000};
  p = planSync(l, s);
  CHECK(p.send && p.played && near(float(p.position), 300));
  // Finished here after the server's last play: position 0.
  l = {"a", 0, true, 5000, true};
  s = {true, 500, 1000};
  p = planSync(l, s);
  CHECK(p.send && p.played && p.position == 0);
  CHECK(isoFromMs(parseIsoMs("2026-12-04T20:12:33.1234567Z")) == "2026-12-04T20:12:33.123Z");

  // Local progress survives closing the store, dirty until synced.
  std::string dir = tempDir("manatee-test-sync");
  {
    CacheStore store;
    store.open(dir + "/meta.db");
    LocalStates states(&store);
    states.save("x", 42, false);
  }
  CacheStore store;
  store.open(dir + "/meta.db");
  LocalStates states(&store);
  LocalState got;
  CHECK(states.get("x", got) && got.dirty && near(float(got.position), 42));
  states.markSynced("x", got.updated - 1);  // changed since: stays dirty
  CHECK(states.dirty().size() == 1);
  states.markSynced("x", got.updated);
  CHECK(states.dirty().empty());
  Item it;
  it.id = "x";
  it.runtime = 100;
  states.apply(it, false);
  CHECK(it.user.inProgress() && near(float(it.user.playedPercent), 42));
  store.close();
  std::filesystem::remove_all(dir);

  // Subtitles follow the server's preference: an external English track
  // when the file has none embedded.
  Playable pl;
  MediaSource src;
  MediaStream embedded;
  embedded.type = "Subtitle";
  embedded.codec = "ass";
  embedded.language = "jpn";
  src.streams.push_back(embedded);
  pl.item.sources.push_back(src);
  pl.subtitles.push_back({"/s.srt", "", "eng", "subrip", false, false});
  chooseSubtitles(pl, {"eng", "Always"});
  CHECK(pl.selectSubtitle == 0 && pl.subtitleLanguage == "eng" && !pl.subtitlesOff);
  chooseSubtitles(pl, {"eng", "None"});
  CHECK(pl.subtitlesOff && pl.selectSubtitle < 0);
}


// A playback that died before its stop: the next sync stops it where it was
// left, undoing what Jellyfin's own clock did to it meanwhile, but leaves a
// copy alone that came from somewhere else since.
static void testOpenPlayback() {
  using namespace media;
  const int64_t T = 1800000000000;  // the last save, Unix ms
  const int64_t minute = 60000;
  OpenPlayback o;
  o.itemId = "m1";
  o.runtime = 1000;
  o.position = 600;
  o.updated = T;
  // The server's last progress report lags a few seconds: stop at 600.
  RecoveryPlan p = planRecovery(o, {false, 595, T - 5000});
  CHECK(p.stop && !p.played && near(float(p.position), 600));
  // Stopped idle 7 minutes later at the clock's position.
  p = planRecovery(o, {false, 600 + 420, T + 7 * minute});
  CHECK(p.stop && !p.played && near(float(p.position), 600));
  // The clock ran past 90%: the server holds it as played.
  o.position = 850;
  p = planRecovery(o, {true, 0, T + 8 * minute});
  CHECK(p.stop && !p.played && near(float(p.position), 850));
  // A rewatch stays played.
  o.wasPlayed = true;
  p = planRecovery(o, {true, 0, T + 8 * minute});
  CHECK(p.stop && p.played && near(float(p.position), 850));
  o.wasPlayed = false;
  // Played somewhere else since: hours later, further than the clock
  // could go, or back from where it was.
  CHECK(!planRecovery(o, {false, 300, T + 3 * 60 * minute}).stop);
  CHECK(!planRecovery(o, {false, 990, T + 1 * minute}).stop);
  o.position = 100;
  CHECK(!planRecovery(o, {true, 0, T + 2 * minute}).stop);  // 90% is 800 s away
  o.position = 600;
  CHECK(!planRecovery(o, {false, 200, T + 2 * minute}).stop);
  // Past 90% when it died: the resume rule.
  o.position = 950;
  p = planRecovery(o, {false, 940, T - 5000});
  CHECK(p.stop && p.played && p.position == 0);

  std::string dir = tempDir("manatee-test-open");
  {
    CacheStore store;
    store.open(dir + "/meta.db");
    OpenPlaybacks open(&store, "playing/u");
    OpenPlayback a;
    a.itemId = "m1";
    a.mediaSourceId = "src1";
    a.playSessionId = "ps1";
    a.runtime = 1000;
    a.position = 10;
    open.begin(a);
    open.progress("m1", 600);
    a.itemId = "m2";
    open.begin(a);
    open.end("m2");
    LocalStates states(&store);
    states.save("m1", 603, false);  // the device's last save, then the crash
  }
  CacheStore store;
  store.open(dir + "/meta.db");
  OpenPlaybacks open(&store, "playing/u");
  LocalStates states(&store);
  auto all = open.all();
  CHECK(all.size() == 1 && all[0].itemId == "m1" && all[0].playSessionId == "ps1" && near(float(all[0].position), 600));

  // The server ran the clock to 92% and stopped it there, 8 minutes on.
  struct Sent {
    std::string method, path, body;
  };
  std::vector<Sent> sent;
  bool down = true;
  int64_t idleStop = all[0].updated + 8 * minute;
  SendFn send = [&](const std::string& m, const std::string& path, const std::string& body) {
    net::Response r;
    if (down) {
      r.error = "Couldn't connect to server";
      return r;
    }
    sent.push_back({m, path, body});
    r.status = 200;
    if (m == "GET")
      r.body = nlohmann::json{{"Played", true}, {"PlaybackPositionTicks", 0}, {"LastPlayedDate", isoFromMs(idleStop)}}.dump();
    return r;
  };
  // No server: kept for the next pass.
  CHECK(!recoverPlaybacks(open, states, "u", {}, send) && open.all().size() == 1);
  down = false;
  // Playing again now: left to that playback.
  CHECK(recoverPlaybacks(open, states, "u", {"m1"}, send) && sent.empty() && open.all().size() == 1);
  CHECK(recoverPlaybacks(open, states, "u", {}, send));
  CHECK(sent.size() == 3 && sent[1].path == "/Sessions/Playing/Stopped");
  auto stop = nlohmann::json::parse(sent[1].body);
  CHECK(stop["PlaySessionId"] == "ps1" && stop["MediaSourceId"] == "src1" &&
        stop["PositionTicks"] == jf::secondsToTicks(600));
  auto data = nlohmann::json::parse(sent[2].body);
  CHECK(data["Played"] == false && data["PlaybackPositionTicks"] == jf::secondsToTicks(600) &&
        data["LastPlayedDate"] == isoFromMs(all[0].updated));
  LocalState l;
  CHECK(states.get("m1", l) && !l.dirty && near(float(l.position), 600) && !l.played);
  CHECK(open.all().empty());
  // Gone from the store too.
  OpenPlaybacks again(&store, "playing/u");
  CHECK(again.all().empty());
  store.close();
  std::filesystem::remove_all(dir);
}

// Playback reports reach the server in the order they were made, so a
// progress report never lands after the stop.
class SlowReports : public net::Transport {
 public:
  std::mutex mu;
  std::atomic<int> started{0};
  std::vector<std::string> order;  // as they finish
  net::Response send(const net::Request& r) override {
    // The first requests take longest: a pool would reorder them.
    int n = started++;
    std::this_thread::sleep_for(std::chrono::milliseconds(std::max(0, 40 - 10 * n)));
    nlohmann::json j = nlohmann::json::parse(r.body, nullptr, false);
    std::string what = r.url.substr(r.url.find("/Sessions/")) + ":" +
                       std::to_string(j.value("PositionTicks", int64_t(0)) / 10000000);
    {
      std::lock_guard<std::mutex> lock(mu);
      order.push_back(what);
    }
    net::Response res;
    res.status = 204;
    return res;
  }
};

static void testReportOrder() {
  using namespace media;
  MainQueue main;
  SlowReports t;
  CacheStore store;
  CHECK(store.open(":memory:"));
  Session s;
  s.serverUrl = "http://fake";
  s.userId = "u";
  s.accessToken = "t";
  std::vector<std::string> stopped;
  {
    JellyfinRepository repo(s, &store, &t, &main, 6);
    repo.onStopReported = [&](const std::string& id, bool ok) {
      if (ok) stopped.push_back(id);
    };
    Playable p;
    p.item.id = "m1";
    repo.reportStart(p, 1, false);
    repo.reportProgress(p, 2, true);
    repo.reportProgress(p, 3, false);
    repo.reportStop(p, 4);
    repo.flush(3000);
  }
  CHECK(t.order.size() == 4);
  CHECK(t.order.size() == 4 && t.order[0] == "/Sessions/Playing:1" && t.order[1] == "/Sessions/Playing/Progress:2" &&
        t.order[2] == "/Sessions/Playing/Progress:3" && t.order[3] == "/Sessions/Playing/Stopped:4");
  CHECK(stopped.size() == 1 && stopped[0] == "m1");
}

// Synthetic head streams: the screen, as the runtime would draw it from its
// own head pose, must stay put in view and change smoothly.
static void testStabilizer() {
  static constexpr float dt = 1.0f / 90;
  static const Vec3 screen{0, 0, -2.4f};  // app world, anchored at the start
  struct Run {
    HeadStabilizer s;
    Vec3 last;
    bool first = true;
    float maxStep = 0, maxDev = 0;
    bool finiteAll = true;
    void feed(const TrackedPose& tp) {
      s.update(tp, dt);
      // Where the runtime shows the screen, relative to the head it renders
      // from (translation only; turning the head is meant to move it).
      Vec3 inEye = screen + s.offset() - s.runtimeHead().position;
      finiteAll &= std::isfinite(inEye.x) && std::isfinite(inEye.y) && std::isfinite(inEye.z) && finite(s.head());
      if (!first) maxStep = std::max(maxStep, length(inEye - last));
      maxDev = std::max(maxDev, length(inEye - screen));
      last = inEye;
      first = false;
    }
  };
  auto pose = [](Vec3 p, float yawDeg = 0) {
    TrackedPose t;
    t.pose = {p, Quat::axisAngle({0, 1, 0}, radians(yawDeg))};
    return t;
  };
  const float nan = std::nanf("");

  // Drift while only inferred, a jump while "tracked", a dropout with
  // garbage and NaNs, then tracking back 10 cm away.
  {
    Run r;
    for (int i = 0; i < 90; ++i) r.feed(pose({0, 0, 0}));
    for (int i = 0; i < 450; ++i) {  // 0.5 m slide over 5 s, inferred
      TrackedPose t = pose({0.5f * i / 450, 0, 0});
      t.positionTracked = false;
      r.feed(t);
    }
    CHECK(r.s.fallback());  // bad for over 3 s: orientation only
    for (int i = 0; i < 90; ++i) r.feed(pose({0.5f, 0, 0}));
    r.feed(pose({1.3f, 0, 0.4f}));  // 0.9 m in one frame
    for (int i = 0; i < 90; ++i) r.feed(pose({1.3f, 0, 0.4f}));
    for (int i = 0; i < 180; ++i) {  // dropout: invalid, garbage, NaN
      TrackedPose t = pose(i % 3 ? Vec3{0, 0, 0} : Vec3{nan, nan, nan});
      t.positionValid = false;
      if (i % 7 == 0) t.pose.orientation = {nan, 0, 0, 1};
      r.feed(t);
    }
    for (int i = 0; i < 900; ++i) r.feed(pose({1.4f, 0, 0.4f}));
    CHECK(!r.s.fallback());
    CHECK(r.finiteAll);
    CHECK(r.maxStep < 0.003f);  // no visible jump in any frame
    CHECK(r.maxDev < 0.15f);    // never far from where it was
    CHECK(r.s.rejectedJumps() >= 1);
  }
  // A small dropout eases back to world-locked; the screen moves less than
  // the ease-out speed allows.
  {
    Run r;
    for (int i = 0; i < 90; ++i) r.feed(pose({0, 0, 0}));
    for (int i = 0; i < 45; ++i) {
      TrackedPose t = pose({0, 0, 0});
      t.positionValid = false;
      r.feed(t);
    }
    for (int i = 0; i < 400; ++i) r.feed(pose({0.06f, 0, 0}));
    CHECK(near(r.s.offset(), {0, 0, 0}, 1e-3f));
    CHECK(r.maxStep < HeadStabilizer::kEaseOutSpeed * dt + 1e-4f);
  }
  // Plane mode: leaning and drifting never move the screen in view.
  {
    Run r;
    r.s.setPlaneMode(true);
    for (int i = 0; i < 900; ++i) {
      float t = i * dt;
      r.feed(pose({0.2f * std::sin(t), 0.05f * t, -0.1f * t}, 10 * std::sin(t * 0.7f)));
    }
    CHECK(r.maxDev < 1e-3f);
    CHECK(r.finiteAll);
  }

  // Slow vehicle turn (3 degrees/s) while sitting still: the screen follows
  // now and then, never far behind.
  {
    YawFollow f;
    float head = 0, screenYaw = 0, worst = 0;
    int follows = 0;
    for (int i = 0; i < 90 * 60; ++i) {
      head += radians(3) * dt;
      if (f.update(head, screenYaw, dt)) {
        screenYaw = head;
        ++follows;
      }
      worst = std::max(worst, std::fabs(wrapAngle(head - screenYaw)));
    }
    CHECK(follows >= 4);
    CHECK(worst < f.zone + radians(3) * (f.dwell + 0.5f));
  }
  // Looking at a neighbour (a quick turn, then holding still) does not drag
  // the screen along for a while; looking back resets it.
  {
    YawFollow f;
    float head = 0;
    bool moved = false;
    for (int i = 0; i < 45; ++i) moved |= f.update(head, 0, dt);
    for (int i = 0; i < 45; ++i) {
      head += radians(60) * 1.5f * dt;  // 60 degrees in half a second
      moved |= f.update(head, 0, dt);
    }
    for (int i = 0; i < 90 * 5; ++i) moved |= f.update(head, 0, dt);
    CHECK(!moved);
    for (int i = 0; i < 90 * 4; ++i) moved |= f.update(head, 0, dt);
    CHECK(moved);  // after the long dwell it does come along
  }
}

// Small rules around input and playback: tap or hold, the ray filter, the
// headset refresh rate for a film, and when Up Next shows.
static void testInputAndPlaybackRules() {
  TapHold b(0.5);
  CHECK(b.update(true, 0) == TapHold::Event::None);
  CHECK(b.update(false, 0.2) == TapHold::Event::Tap);
  b.update(true, 1.0);
  CHECK(b.update(true, 1.6) == TapHold::Event::Hold);
  CHECK(b.update(false, 1.8) == TapHold::Event::None);

  // Tremor (0.3 degrees at 8 Hz) is damped; a deliberate turn arrives.
  RayFilter f;
  float worst = 0;
  for (int i = 0; i < 180; ++i) {
    float a = radians(0.3f) * std::sin(i / 90.f * 8 * 2 * kPi);
    Vec3 out = f.update(Quat::axisAngle({0, 1, 0}, a).rotate({0, 0, -1}), 1.f / 90);
    if (i > 45) worst = std::max(worst, std::fabs(std::atan2(-out.x, -out.z)));
  }
  CHECK(degrees(worst) < 0.15f);
  Vec3 out;
  for (int i = 0; i < 30; ++i) out = f.update(Quat::axisAngle({0, 1, 0}, radians(20)).rotate({0, 0, -1}), 1.f / 90);
  CHECK(std::fabs(degrees(std::atan2(-out.x, -out.z)) - 20) < 1.0f);
  // The point filter: hand tremor (1 mm at 8 Hz) is damped, a 10 cm move
  // arrives, and the result hardly depends on the frame rate.
  {
    PointFilter pf;
    float worstP = 0;
    for (int i = 0; i < 180; ++i) {
      Vec3 o = pf.update({0.001f * std::sin(i / 90.f * 8 * 2 * kPi), 0, 0}, 1.f / 90);
      if (i > 45) worstP = std::max(worstP, std::fabs(o.x));
    }
    CHECK(worstP < 0.0005f);
    Vec3 o;
    for (int i = 0; i < 30; ++i) o = pf.update({0.1f, 0, 0}, 1.f / 90);
    CHECK(std::fabs(o.x - 0.1f) < 0.01f);
    auto after = [](float hz) {
      PointFilter f;
      Vec3 v;
      for (int i = 0; i <= int(0.1f * hz); ++i) v = f.update({0, 0, 0}, 1 / hz);
      for (int i = 0; i < int(0.1f * hz); ++i) v = f.update({0.05f, 0, 0}, 1 / hz);
      return v.x;
    };
    CHECK(std::fabs(after(72) - after(120)) < 0.004f);
  }
  Vec3 up = tiltRay({0, 0, -1}, {1, 0, 0}, 30);
  CHECK(near(up, {0, 0.5f, -0.8660f}));

  // Ray tilt: off by default, eases to 30 degrees, controllers only.
  RayTilt tilt;
  CHECK(!tilt.on() && tilt.angle() == 0);
  PointerState ctl, hand, mouse;
  ctl.source = PointerSource::Controller;
  hand.source = PointerSource::Hand;
  mouse.source = PointerSource::Mouse;
  for (PointerState* p : {&ctl, &hand, &mouse}) {
    p->ray.dir = {0, 0, -1};
    p->right = {1, 0, 0};
  }
  tilt.apply(ctl);
  CHECK(near(ctl.ray.dir, {0, 0, -1}));
  tilt.toggle();
  CHECK(tilt.on());
  tilt.step(1.f / 90);
  CHECK(tilt.angle() > 0 && tilt.angle() < 10);  // no jump on the first frame
  for (int i = 0; i < 90; ++i) tilt.step(1.f / 90);
  CHECK(tilt.angle() == RayTilt::kDegrees);
  CHECK(!tilt.step(1.f / 90));
  tilt.apply(ctl);
  tilt.apply(hand);
  tilt.apply(mouse);
  CHECK(near(ctl.ray.dir, {0, 0.5f, -0.8660f}));
  CHECK(near(hand.ray.dir, {0, 0, -1}));
  CHECK(near(mouse.ray.dir, {0, 0, -1}));
  tilt.toggle();
  for (int i = 0; i < 90; ++i) tilt.step(1.f / 90);
  CHECK(!tilt.on() && tilt.angle() == 0);
  tilt.set(true);
  tilt.snap();
  CHECK(tilt.angle() == RayTilt::kDegrees);

  std::vector<float> rates{72, 80, 90, 120, 144};
  CHECK(chooseRefreshRate(rates, 23.976) == 72);
  CHECK(chooseRefreshRate(rates, 30) == 90);
  CHECK(chooseRefreshRate(rates, 25) == 0 + 90);  // no multiple offered
  CHECK(chooseRefreshRate(rates, 0) == 90);
  CHECK(chooseRefreshRate({}, 24) == 0);

  // Decode policy: 10-bit streams must not come out of an 8-bit decoder,
  // and three failures in a row keep a codec and profile in software.
  CHECK(deepProfile("Main 10") && deepProfile("High 10") && deepProfile("Profile 2"));
  CHECK(!deepProfile("Main") && !deepProfile("High") && !deepProfile("Profile 0"));
  CHECK(eightBitFormat("nv12") && !eightBitFormat("yuv420p10") && !eightBitFormat("p010"));
  CHECK(deepFormat("yuv420p10") && deepFormat("p010") && !deepFormat("nv12") && !deepFormat("yuv420p"));
  DecodePolicy pol;
  CHECK(pol.recordFailure(DecodePolicy::key("hevc", true)) == 1 && !pol.failed("hevc/deep"));
  CHECK(pol.recordFailure("hevc/deep") == 2 && !pol.failed("hevc/deep"));
  pol.recordSuccess("hevc/deep");  // a file in hardware starts the count again
  CHECK(pol.recordFailure("hevc/deep") == 1 && pol.recordFailure("hevc/deep") == 2 && !pol.failed("hevc/deep"));
  CHECK(pol.recordFailure("hevc/deep") == 3 && pol.failed("hevc/deep"));
  CHECK(!pol.failed(DecodePolicy::key("hevc", false)));
  pol.recordFailure("h264/8-bit");
  pol.recordFailure("h264/8-bit");
  pol.recordSuccess("hevc/8-bit");  // another class's success leaves the count
  CHECK(pol.recordFailure("h264/8-bit") == 3 && pol.failed("h264/8-bit"));
  pol.block("vp9/8-bit");  // wrong pictures: software at once
  CHECK(pol.failed("vp9/8-bit") && !pol.failed("vp9/deep"));
  DecodePolicy v4l2("v4l2m2m-copy,auto-safe");
  CHECK(v4l2.failed("hevc/deep") && !v4l2.failed("hevc/8-bit") && !DecodePolicy("auto-safe").failed("hevc/deep"));
  v4l2.setTenBitHevc(true);
  CHECK(!v4l2.failed("hevc/deep") && v4l2.failed("h264/deep") && v4l2.failed("vp9/deep"));
  CHECK(v4l2.tooDeep("Main 12", 0) && v4l2.tooDeep("", 12) && !v4l2.tooDeep("Main 10", 10));

  std::vector<Chapter> ch{{0, "Opening Credits"}, {90, "Part A"}, {1300, "Ending"}, {1390, "Preview"}};
  CHECK(near(float(upNextLead(ch, 1420, 30)), 120));
  CHECK(near(float(upNextLead({{0, "Intro"}, {600, "Chapter 2"}}, 1420, 30)), 30));
  CHECK(near(float(upNextLead({{5200, "End Credits"}}, 5400, 30)), 200));
}

// Audio and subtitle choice: language codes, the track ranking, and which
// choice wins (the show's own pick, the library default, the server).
static void testTracks() {
  using namespace media;
  CHECK(normLang("ja") == "jpn" && normLang("JP") == "jpn" && normLang("ja-JP") == "jpn");
  CHECK(sameLang("chi", "zh") && sameLang("zho", "zh-Hans") && sameLang("en", "eng") && !sameLang("und", "und"));
  CHECK(langName("ger") == "German" && normLang("") == "");

  std::vector<TrackInfo> audio = {{1, "eng", "Stereo", true, false, false, 2},
                                  {2, "jpn", "Commentary", false, false, false, 6},
                                  {3, "jpn", "", false, false, false, 2},
                                  {4, "ja", "5.1", false, false, false, 6}};
  CHECK(resolveAudio(audio, "jpn") == 4);  // not commentary, then most channels
  audio[2].isDefault = true;
  CHECK(resolveAudio(audio, "ja") == 3);  // the default flag before channels
  CHECK(resolveAudio(audio, "fra") == -1 && resolveAudio(audio, "") == -1 && resolveAudio(audio, "#2") == 2);
  std::vector<TrackInfo> subs = {{1, "eng", "Signs & Songs", true, false, false, 0},
                                 {2, "eng", "Full Subtitles", false, false, false, 0}};
  CHECK(resolveSubtitle(subs, "en", false) == 2 && resolveSubtitle(subs, "eng", true) == 1);
  // Flags that contradict the titles: the titles win.
  subs = {{1, "eng", "English Translation", true, true, false, 0}, {2, "eng", "English Forced", false, false, false, 0}};
  CHECK(resolveSubtitle(subs, "eng", false) == 1 && resolveSubtitle(subs, "eng", true) == 2);

  // A file with English (default) and Japanese audio, English signs and
  // full subtitles; the server says English, Default mode.
  Playable base;
  MediaSource src;
  auto stream = [](int i, const char* type, const char* lang, const char* title, bool def) {
    MediaStream m;
    m.index = i;
    m.type = type;
    m.language = lang;
    m.title = title;
    m.isDefault = def;
    return m;
  };
  src.streams = {stream(0, "Video", "", "", true), stream(1, "Audio", "eng", "", true),
                 stream(2, "Audio", "jpn", "", false), stream(3, "Subtitle", "eng", "Signs & Songs", false),
                 stream(4, "Subtitle", "eng", "", false)};
  base.item.sources.push_back(src);
  SubtitlePrefs server{"eng", "Default"};
  auto plan = [&](TrackPrefs lib, TrackPrefs own, SubtitlePrefs sp) {
    Playable p = base;
    chooseTracks(p, sp, lib, own);
    return p;
  };
  Playable p = plan({}, {}, server);  // nothing set: as before
  CHECK(p.audioLanguage.empty() && p.subtitleTrack.empty() && !p.subtitlesOff);
  p = plan({"jpn", ""}, {}, server);  // library Japanese: full English subtitles
  CHECK(p.audioLanguage == "jpn" && p.subtitleTrack == "eng" && !p.subtitleSigns);
  p = plan({"jpn", ""}, {"eng", ""}, server);  // the show's own pick wins
  CHECK(p.audioLanguage == "eng" && p.subtitleTrack.empty());
  p = plan({"", "eng"}, {}, server);  // subtitles in the audio's language: signs only
  CHECK(p.subtitleTrack == "eng" && p.subtitleSigns);
  p = plan({"jpn", "eng"}, {"", "off"}, server);
  CHECK(p.audioLanguage == "jpn" && p.subtitlesOff && p.subtitleTrack.empty());
  p = plan({"fra", ""}, {}, server);  // no French track: as before
  CHECK(p.audioLanguage.empty() && p.subtitleTrack.empty());
  p = plan({"jpn", ""}, {}, {"eng", "None"});  // the server's "no subtitles" stands
  CHECK(p.audioLanguage == "jpn" && p.subtitlesOff && p.subtitleTrack.empty());
  p = plan({}, {"", "eng"}, server);  // a full track picked by hand stays full
  CHECK(p.subtitleTrack == "eng" && !p.subtitleSigns);

  // What a pick by hand remembers.
  TrackInfo signs{3, "en", "Signs", false, false, false, 0}, none{5, "", "", false, false, false, 0};
  CHECK(audioPickValue(audio[3]) == "jpn" && audioPickValue(none) == "#5");
  CHECK(subtitlePickValue(&signs) == "eng/signs" && subtitlePickValue(nullptr) == "off");
  Item ep;
  ep.kind = ItemKind::Episode;
  ep.id = "e";
  ep.seriesId = "s";
  CHECK(ownScope(ep) == "show/s" && libraryScope("l") == "lib/l" && libraryScope("").empty());
}

// 3D and 180/360 marks in file names, and the titles that only look like it.
static void testLayoutNames() {
  // What a name alone resolves to, for a 16:9 frame.
  auto id = [](const std::string& name) { return layoutId(resolveLayout("", "", name, 16.f / 9.f).layout); };
  auto is = [&](const std::string& name, const std::string& want) {
    std::string got = id(name);
    if (got != want) std::printf("layout of '%s': %s, not %s\n", name.c_str(), got.c_str(), want.c_str());
    return got == want;
  };
  // Spheres.
  CHECK(is("/v/Beach_180_LR.mp4", "180-sbs") && is("Beach_LR_180.mp4", "180-sbs") && is("beach.180.lr.mkv", "180-sbs"));
  CHECK(is("Beach_180x180_3dh.mp4", "180-sbs") && is("Beach_180x180_3dh_LR.mp4", "180-sbs"));
  CHECK(is("Beach_180_3dv.mp4", "180-tb") && is("Beach_180_TB.mp4", "180-tb") && is("Beach_180_sbs.mp4", "180-sbs"));
  CHECK(is("Beach_360_TB.mp4", "360-tb") && is("Beach_360_3dh.mp4", "360-sbs") && is("Beach_360_OU.mkv", "360-tb"));
  CHECK(is("Beach_360_mono.mp4", "360") && is("Beach_mono_360.mp4", "360") && is("Beach 360 VR 4K.mp4", "360"));
  CHECK(is("Beach_360TB.mp4", "360-tb") && is("Beach_180LR.mp4", "180-sbs"));
  CHECK(is("Beach_360_BT.mp4", "360-tb-swap") && is("Beach_180_RL.mp4", "180-sbs-swap"));
  CHECK(is("Beach_VR360_mono.mp4", "360") && is("Beach 3D VR 180.mp4", "180-sbs") && is("Beach_equirectangular.mp4", "360"));
  // VR180 is side by side unless the name or the frame says otherwise.
  CHECK(is("Beach VR180.mp4", "180-sbs") && is("Beach_VR180_TB.mp4", "180-tb") && is("Beach_180_3D_LR.mp4", "180-sbs"));
  CHECK(layoutId(resolveLayout("", "", "Beach VR180.mp4", 1.f).layout) == "180");
  CHECK(layoutId(resolveLayout("", "", "Beach VR180.mp4", 0.5f).layout) == "180-tb");
  CHECK(layoutId(resolveLayout("", "", "Beach VR 360.mp4", 1.f).layout) == "360-tb");
  CHECK(layoutId(resolveLayout("", "", "Beach VR 360.mp4", 2.f).layout) == "360");
  // The player's switches: one press on 180 or 360 in a file with no marks.
  {
    using P = Projection;
    using S = StereoPacking;
    const VideoLayout flat;
    VideoLayout l = withProjection(flat, P::Sphere180, flat, 2.f);
    CHECK(layoutId(l) == "180-sbs");
    CHECK(layoutId(withProjection(l, P::Sphere360, flat, 2.f)) == "360");
    CHECK(layoutId(withProjection(l, P::Flat, flat, 2.f)) == "flat");
    CHECK(layoutId(withProjection(flat, P::Sphere180, flat, 1.f)) == "180");
    CHECK(layoutId(withProjection(flat, P::Sphere360, flat, 1.f)) == "360-tb");
    CHECK(layoutId(withProjection(flat, P::Sphere180, flat, 0)) == "180");
    VideoLayout tb;
    tb.packing = S::TopBottom;
    tb.swapEyes = true;
    CHECK(layoutId(withProjection(tb, P::Sphere180, flat, 1.f)) == "180-tb-swap");
    VideoLayout found;
    CHECK(layoutFromId("360-tb-swap", found));
    CHECK(withProjection(flat, P::Sphere360, found, 2.f) == found);
    CHECK(layoutId(withPacking(l, S::Mono, 2.f)) == "180");
    CHECK(layoutId(withPacking(l, S::TopBottom, 2.f)) == "180-tb");
    CHECK(layoutId(withPacking(flat, S::SideBySide, 16.f / 9.f)) == "sbs-half");
    CHECK(layoutId(withPacking(flat, S::SideBySide, 32.f / 9.f)) == "sbs-full");
  }
  // Only a VR studio's or headset's name, and no degrees: the shape decides.
  const char* headset = "330-studiovr-3d-5400x2700-60fps-oculusrift_h265.mp4";
  CHECK(layoutFromName(headset).vr && !layoutFromName(headset).any());
  CHECK(layoutId(resolveLayout("", "mono", headset, 2.f).layout) == "180-sbs");
  CHECK(layoutId(resolveLayout("", "", headset, 0.5f).layout) == "180-tb");
  CHECK(layoutId(resolveLayout("", "", headset, 1.f).layout) == "360-tb");
  CHECK(layoutId(resolveLayout("", "", headset, 16.f / 9.f).layout) == "flat");
  CHECK(layoutId(resolveLayout("", "", headset, 0).layout) == "flat");
  CHECK(layoutId(resolveLayout("", "", "Beach_VR_LR.mp4", 2.f).layout) == "180-sbs");
  CHECK(layoutId(resolveLayout("", "", "Film.DVR.mkv", 2.f).layout) == "flat");
  CHECK(layoutId(resolveLayout("", "", "Film.mkv", 2.f).layout) == "flat");
  CHECK(layoutId(resolveLayout("", "", "beach-oculus-fisheye190.mp4", 2.f).layout) == "flat");
  // Flat 3D.
  CHECK(is("Film.2010.3D.HSBS.1080p.mkv", "sbs-half") && is("Film.2010.3D.H-SBS.mkv", "sbs-half"));
  CHECK(is("Film (2010) 3D Half-SBS.mkv", "sbs-half") && is("Film.3D.SBS.mkv", "sbs-half"));
  CHECK(is("Film.3D.FSBS.mkv", "sbs-full") && is("Film 3D Full-SBS.mkv", "sbs-full"));
  CHECK(is("Film.3D.HOU.mkv", "tb-half") && is("Film.3D.Half-OU.mkv", "tb-half") && is("Film.3D.HTAB.mkv", "tb-half"));
  CHECK(is("Film.3D.ou.mkv", "tb-half") && is("Film_SBS.mkv", "sbs-half") && is("Film_TB.mkv", "tb-half"));
  CHECK(is("Film.3D.SBS.Full.HD.mkv", "sbs-half"));
  CHECK(layoutId(resolveLayout("", "", "Film.3D.SBS.mkv", 32.f / 9.f).layout) == "sbs-full");
  CHECK(layoutId(resolveLayout("", "", "Film.3D.OU.mkv", 8.f / 9.f).layout) == "tb-full");
  // Flat, whatever it looks like.
  for (const char* name :
       {"180.mkv", "180 (2011).mkv", "Film.360p.mp4", "Film 360 mono1.mkv", "Xbox 360 Story.mkv", "Turn 180 degrees.mkv",
        "The 360.1080p.mkv", "Show.S01E80.mkv", "Film.1080p.x264-TBS.mkv", "Film 3D.mkv", "Size 2 TB.mkv", "Disk 360p TB2.mkv",
        "Texas vs OU.mp4", "HOU vs DAL.mkv", "Show.E500.SBS.WEB-DL.mkv", "SBS News.mp4", "Un film 3D ou pas.mkv",
        "lr.mkv", "The LR Story.mkv", "VR Troopers 01.mkv", "Beach_180_LR_FISHEYE190.mp4", "Beach_LR_180_MKX200.mp4", "",
        ".mkv", "___"})
    CHECK(is(name, "flat"));
  // A film called 180 in 3D is no sphere.
  CHECK(is("180.2011.3D.HSBS.mkv", "sbs-half") && is("180 HSBS.mkv", "sbs-half") && is("360.2016.3D.SBS.mkv", "sbs-half"));
  // Folders say nothing.
  CHECK(is("/videos/VR_180_LR/holiday.mp4", "flat"));
}

// Which source wins: the viewer, the file, its name.
static void testLayoutResolve() {
  const float wide = 16.f / 9.f;
  ResolvedLayout r = resolveLayout("", "", "Film.mkv", wide);
  CHECK(r.layout.plain() && r.source == LayoutSource::Default);
  r = resolveLayout("", "mono", "Film.mkv", wide);  // what mpv says of any unmarked file
  CHECK(r.layout.plain() && r.source == LayoutSource::Default);
  r = resolveLayout("", "sbs2l", "Film.mkv", wide);
  CHECK(layoutId(r.layout) == "sbs-half" && r.source == LayoutSource::File);
  CHECK(layoutId(resolveLayout("", "sbs2l", "Film.mkv", 2 * wide).layout) == "sbs-full");
  CHECK(layoutId(resolveLayout("", "ab2r", "Film.mkv", wide).layout) == "tb-half-swap");
  // The file's packing wins over the name's; the name adds the sphere.
  r = resolveLayout("", "ab2l", "Beach_180_LR.mkv", 0.5f);
  CHECK(layoutId(r.layout) == "180-tb" && r.source == LayoutSource::File);
  CHECK(layoutId(resolveLayout("", "mono", "Beach_180_LR.mkv", 2).layout) == "180-sbs");
  CHECK(layoutId(resolveLayout("", "sbs2l", "Film.FSBS.mkv", wide).layout) == "sbs-full");
  CHECK(layoutId(resolveLayout("", "ab2l", "Film.FSBS.mkv", wide).layout) == "tb-half");
  // A pick wins over both; one that no longer means anything is ignored.
  r = resolveLayout("flat", "sbs2l", "Beach_180_LR.mkv", 2);
  CHECK(r.layout.plain() && r.source == LayoutSource::Choice);
  CHECK(resolveLayout("360-tb-swap", "", "", wide).layout.swapEyes);
  CHECK(layoutId(resolveLayout("cube", "", "Beach_180_LR.mkv", 2).layout) == "180-sbs");
  // Names go both ways.
  CHECK(allLayouts().size() == 11);
  for (VideoLayout l : allLayouts())
    for (bool swap : {false, true}) {
      if (swap && !l.stereo()) continue;
      l.swapEyes = swap;
      VideoLayout back;
      CHECK(layoutFromId(layoutId(l), back) && back == l && !layoutTitle(l).empty());
    }
  VideoLayout x;
  CHECK(!layoutFromId("flat-swap", x) && !layoutFromId("", x) && !layoutFromId("180-swap", x));
}

// Each eye's part of the frame, and the shape of its picture.
static void testLayoutRects() {
  auto of = [](const char* id) {
    VideoLayout l;
    CHECK(layoutFromId(id, l));
    return l;
  };
  FrameRect a = eyeRect(of("180-sbs"), 0), b = eyeRect(of("180-sbs"), 1);
  CHECK(a.x == 0 && a.w == 0.5f && a.h == 1 && b.x == 0.5f && b.w == 0.5f && b.y == 0);
  a = eyeRect(of("360-tb"), 0), b = eyeRect(of("360-tb"), 1);
  CHECK(a.y == 0 && a.h == 0.5f && a.w == 1 && b.y == 0.5f);
  CHECK(eyeRect(of("sbs-half-swap"), 0).x == 0.5f && eyeRect(of("sbs-half-swap"), 1).x == 0);
  CHECK(eyeRect(of("360"), 1).w == 1 && eyeRect(of("flat"), 0).h == 1);

  // In pixels, from the bottom; the same size for both, clear of the split.
  for (const char* id : {"sbs-full", "tb-full", "180-sbs", "360-tb", "sbs-half-swap", "360-tb-swap"})
    for (int w : {3840, 3841})
      for (int h : {2160, 2161}) {
        VideoLayout l = of(id);
        PixelRect p = eyePixels(l, 0, w, h), q = eyePixels(l, 1, w, h);
        CHECK(p.w == q.w && p.h == q.h && p.x >= 0 && p.y >= 0 && p.x + p.w <= w && p.y + p.h <= h);
        if (l.packing == StereoPacking::SideBySide) {
          const PixelRect &left = p.x < q.x ? p : q, &right = p.x < q.x ? q : p;
          CHECK((p.x < q.x) != l.swapEyes);
          CHECK(left.x + left.w <= w / 2 - kEyeInset && right.x >= w / 2 + kEyeInset);
          CHECK(left.x == kEyeInset && right.x + right.w == w - kEyeInset && p.h == h);
        } else {
          const PixelRect &low = p.y < q.y ? p : q, &high = p.y < q.y ? q : p;
          CHECK((p.y > q.y) != l.swapEyes);  // the top half is the upper rows
          CHECK(low.y + low.h <= h / 2 - kEyeInset && high.y >= h / 2 + kEyeInset && p.w == w);
        }
      }
  PixelRect whole = eyePixels(of("360"), 1, 100, 50);
  CHECK(whole.x == 0 && whole.y == 0 && whole.w == 100 && whole.h == 50);

  const float wide = 16.f / 9.f;
  CHECK(near(eyeAspect(of("flat"), wide), wide) && near(eyeAspect(of("sbs-half"), wide), wide));
  CHECK(near(eyeAspect(of("sbs-full"), 2 * wide), wide) && near(eyeAspect(of("tb-full"), wide / 2), wide));
  CHECK(near(eyeAspect(of("tb-half"), wide), wide) && near(eyeAspect(of("sbs-half"), 2.39f), 2.39f));
  CHECK(near(eyeAspect(of("180-sbs"), 2), 1) && near(eyeAspect(of("360-tb"), 1), 2));
  // A frame that gives one eye's size as its own.
  CHECK(near(eyeAspect(of("sbs-full"), wide), wide) && near(eyeAspect(of("sbs-half"), wide / 2), wide));
  CHECK(near(eyeAspect(of("tb-half"), wide * 2), wide) && near(eyeAspect(of("sbs-full"), 2), 1));
}

// The layout picked for one file, beside the tracks picked for its show.
static void testLayoutStore() {
  using namespace media;
  std::string dir = tempDir("manatee-test-layout");
  Item ep;
  ep.kind = ItemKind::Episode;
  ep.id = "e";
  ep.seriesId = "s";
  CHECK(fileScope(ep) == "file/e" && fileScope({}).empty());
  {
    // A store from before layouts keeps what it has.
    sqlite3* db = nullptr;
    sqlite3_open((dir + "/meta.db").c_str(), &db);
    sqlite3_exec(db,
                 "CREATE TABLE entries(key TEXT PRIMARY KEY, value TEXT NOT NULL, updated INTEGER NOT NULL);"
                 "CREATE TABLE track_prefs(scope TEXT PRIMARY KEY, audio TEXT NOT NULL DEFAULT '',"
                 "  subtitles TEXT NOT NULL DEFAULT '', updated INTEGER NOT NULL);"
                 "INSERT INTO track_prefs VALUES('show/s', 'jpn', 'eng', 1); PRAGMA user_version=4;",
                 nullptr, nullptr, nullptr);
    sqlite3_close(db);
  }
  CacheStore store;
  CHECK(store.open(dir + "/meta.db"));
  TrackPrefs p = offline_store::loadTrackPrefs(store, "show/s");
  CHECK(p.audio == "jpn" && p.subtitles == "eng" && p.layout.empty());
  TrackPrefs l;
  l.layout = "180-sbs";
  offline_store::saveTrackPrefs(store, "file/e", l);
  store.close();
  CHECK(store.open(dir + "/meta.db"));
  l = offline_store::loadTrackPrefs(store, "file/e");
  CHECK(l.layout == "180-sbs" && l.audio.empty());
  CHECK(offline_store::loadTrackPrefs(store, "file/other").layout.empty());
  l.layout.clear();  // back to Auto: the row goes
  offline_store::saveTrackPrefs(store, "file/e", l);
  int rows = -1;
  store.with([&](sqlite3* d) {
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(d, "SELECT count(*) FROM track_prefs", -1, &st, nullptr);
    if (sqlite3_step(st) == SQLITE_ROW) rows = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
  });
  CHECK(rows == 1);
  store.close();
  std::filesystem::remove_all(dir);
}

// A video all around: it turns only when started or recentered; the panels
// come round to the viewer.
static void testSphereView() {
  auto head = [](float yawDeg, float pitchDeg = 0, Vec3 at = {}) {
    return Pose{at, Quat::axisAngle({0, 1, 0}, radians(yawDeg)) * Quat::axisAngle({1, 0, 0}, radians(pitchDeg))};
  };
  auto run = [&](SphereView& v, const Pose& h, float seconds, bool controls, bool sub) {
    bool moving = false;
    for (float t = 0; t < seconds; t += 1 / 72.f) moving = v.update(h, 1 / 72.f, controls, sub);
    return moving;
  };
  SphereView v;
  v.start(head(10), {-1, 0.4f, 0});  // facing left, whatever the height
  CHECK(near(degrees(v.yaw()), 90) && near(degrees(v.panelYaw()), 90));
  Vec3 f = v.turn().rotate({0, 0, -1});
  CHECK(near(f.x, -1) && near(f.y, 0));
  v.recenter(head(30, 40));
  CHECK(near(degrees(v.yaw()), 30) && near(degrees(v.panelYaw()), 30));
  // Nothing shown: the panels keep to the head, the video stays.
  run(v, head(120), 0.1f, false, false);
  CHECK(near(degrees(v.yaw()), 30) && near(degrees(v.panelYaw()), 120));
  // Straight up says nothing about the way ahead.
  run(v, head(-60, 89), 0.1f, false, false);
  CHECK(near(degrees(v.panelYaw()), 120));
  // A subtitle stays put for a glance and comes along for more.
  run(v, head(0), 0.1f, false, false);
  run(v, head(20), 1, false, true);
  CHECK(near(degrees(v.panelYaw()), 0));
  run(v, head(60), 0.1f, false, true);
  CHECK(degrees(v.panelYaw()) > 5 && degrees(v.panelYaw()) < 40);
  CHECK(!run(v, head(60), 3, false, true) && std::fabs(degrees(v.panelYaw()) - 60) < 1.5f);
  // Opened controls come in front, then hold still to be pointed at.
  CHECK(!run(v, head(75), 3, true, true) && std::fabs(degrees(v.panelYaw()) - 75) < 1.5f);
  float was = v.panelYaw();
  run(v, head(-170), 3, true, true);
  CHECK(v.panelYaw() == was);
  // The short way round the back.
  run(v, head(170), 0.1f, false, false);
  run(v, head(-150), 0.1f, false, true);
  CHECK(std::fabs(degrees(wrapAngle(v.panelYaw() - radians(170)))) < 41);
  // Walking brings them along.
  run(v, head(-150), 3, false, true);
  run(v, head(-150, 0, {1, 0, 0}), 3, false, true);
  CHECK(length(v.anchor().position - Vec3{1, 0, 0}) < 0.05f);
}

// The page stack: an episode page replaced by another keeps the depth, and
// going back to a page below drops everything above it.
static void testBrowserStack() {
  struct Host : browse::BrowserHost {
    net::BlockedTransport t;
    MainQueue q;
    std::string id = "d";
    media::Repository* repo() override { return nullptr; }
    net::Transport& transport() override { return t; }
    MainQueue& mainQueue() override { return q; }
    const std::string& deviceId() override { return id; }
    void play(const media::Item&, bool) override {}
    void signedIn(const media::Session&) override {}
    void signOut() override {}
    void signIn() override {}
    double now() const override { return 0; }
  } host;
  struct Page : browse::Screen {
    using Screen::Screen;
    void build() override {}
    ui::Node* initialFocus() override { return nullptr; }
  };
  ui::FocusManager focus;
  browse::Browser b(&host, &focus);
  b.reset(std::make_unique<Page>(b));
  b.push(std::make_unique<Page>(b));
  browse::Screen* show = b.top();
  b.push(std::make_unique<Page>(b));
  b.replaceTop(std::make_unique<Page>(b));
  b.replaceTop(std::make_unique<Page>(b));
  CHECK(b.depth() == 3);
  b.push(std::make_unique<Page>(b));
  CHECK(b.backTo(show) && b.depth() == 2 && b.top() == show);
  CHECK(!b.backTo(show) && b.back() && b.depth() == 1 && !b.back());
}

// Main and local addresses: the same-server rule, the keeper's moves, and
// store names that do not depend on the address in use.
static void testServerAddresses() {
  using namespace mt::media;
  CHECK(sameServer("abc", {true, "abc"}));
  CHECK(!sameServer("abc", {true, "xyz"}));   // another server answers
  CHECK(!sameServer("abc", {false, ""}));     // nothing answers
  CHECK(!sameServer("", {true, ""}));
  CHECK(seerrFingerprint(R"({"applicationTitle":"Seerr","vapidPublic":"K1"})") == "vapid:K1");
  CHECK(seerrFingerprint(R"({"applicationTitle":"Seerr","vapidPublic":""})") !=
        seerrFingerprint(R"({"applicationTitle":"Other","vapidPublic":""})"));
  CHECK(seerrFingerprint(R"({"version":"1"})").empty());
  CHECK(rebase("http://lan:8096/Videos/1/stream?x=1", "http://lan:8096", "https://pub") ==
        "https://pub/Videos/1/stream?x=1");
  CHECK(rebase("http://lan:80961/a", "http://lan:8096", "https://pub") == "http://lan:80961/a");
  FoundServer f;
  CHECK(parseDiscoveryReply(R"({"Address":"http://10.0.0.5:8096/","Id":"abc","Name":"Home"})", f) &&
        f.address == "http://10.0.0.5:8096" && f.id == "abc");
  CHECK(!parseDiscoveryReply("who is JellyfinServer?", f));

  // The keeper with answers made up per address.
  std::map<std::string, ServerIdentity> answers = {{"https://pub", {true, "abc"}}, {"http://lan", {true, "abc"}}};
  std::mutex mu;
  auto identify = [&](const std::string& base, int) {
    std::lock_guard<std::mutex> lock(mu);
    auto it = answers.find(base);
    return it == answers.end() ? ServerIdentity{} : it->second;
  };
  auto base = std::make_shared<ServerBase>("https://pub", "http://lan");
  int changes = 0;
  AddressKeeper k(base, "abc", identify, [&] { ++changes; });
  k.networkSignature = nullptr;
  CHECK(base->url() == "https://pub");  // nothing proved yet
  CHECK(k.proveLocal() && base->url() == "http://lan" && changes == 1);
  k.failed("http://lan/Users/u");  // the local address stops answering
  CHECK(base->url() == "https://pub" && changes == 2);
  {
    std::lock_guard<std::mutex> lock(mu);
    answers["http://lan"] = {true, "other"};  // another server took the address
  }
  CHECK(!k.proveLocal() && base->url() == "https://pub");
  {
    std::lock_guard<std::mutex> lock(mu);
    answers.erase("http://lan");  // refused or blackholed
  }
  CHECK(!k.proveLocal() && base->url() == "https://pub" && changes == 2);
  // No Id known yet (development session): learnt from the main address.
  answers["http://lan"] = {true, "abc"};
  auto base2 = std::make_shared<ServerBase>("https://pub", "http://lan");
  AddressKeeper k2(base2, "", identify, nullptr);
  k2.networkSignature = nullptr;
  CHECK(k2.proveLocal() && k2.expectedId() == "abc");

  // Store names: fixed at sign-in, kept when the address changes.
  Session s;
  s.serverUrl = "https://pub";
  s.serverId = "abc";
  s.userId = "u1";
  std::string legacy = s.addressKey();
  CHECK(s.cacheKey() == legacy);  // sessions saved before the change
  s.storeKey = s.idKey();
  std::string key = s.cacheKey();
  s.serverUrl = "https://other-name";
  CHECK(s.cacheKey() == key && key != legacy);
  std::string root = "/tmp/mt-test-keys-" + std::to_string(::getpid());
  std::filesystem::create_directories(root + "/" + legacy);
  Session again;
  again.serverUrl = "https://pub";
  again.serverId = "abc";
  again.userId = "u1";
  CHECK(chooseStoreKey(again, root) == legacy);  // signing in again keeps old downloads
  std::filesystem::remove_all(root);
  CHECK(chooseStoreKey(again, root) == again.idKey());
}

// ---------------------------------------------------------------- web media

#if MANATEE_YOUTUBE
// A one-file zip, deflated, for the Deno unpacker.
static std::string makeZip(const std::string& name, const std::string& data) {
  std::string comp(compressBound(uLong(data.size())) + 64, '\0');
  z_stream zs{};
  deflateInit2(&zs, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
  zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
  zs.avail_in = uInt(data.size());
  zs.next_out = reinterpret_cast<Bytef*>(comp.data());
  zs.avail_out = uInt(comp.size());
  deflate(&zs, Z_FINISH);
  comp.resize(zs.total_out);
  deflateEnd(&zs);
  uint32_t crc = uint32_t(crc32(0, reinterpret_cast<const Bytef*>(data.data()), uInt(data.size())));
  auto u16 = [](std::string& o, uint32_t v) { o += char(v & 255), o += char((v >> 8) & 255); };
  auto u32 = [&](std::string& o, uint32_t v) { u16(o, v & 0xFFFF), u16(o, v >> 16); };
  std::string z;
  u32(z, 0x04034b50), u16(z, 20), u16(z, 0), u16(z, 8), u16(z, 0), u16(z, 0);
  u32(z, crc), u32(z, uint32_t(comp.size())), u32(z, uint32_t(data.size())), u16(z, uint16_t(name.size())), u16(z, 0);
  z += name + comp;
  uint32_t cd = uint32_t(z.size());
  u32(z, 0x02014b50), u16(z, 20), u16(z, 20), u16(z, 0), u16(z, 8), u16(z, 0), u16(z, 0);
  u32(z, crc), u32(z, uint32_t(comp.size())), u32(z, uint32_t(data.size())), u16(z, uint16_t(name.size()));
  u16(z, 0), u16(z, 0), u16(z, 0), u16(z, 0), u32(z, 0), u32(z, 0);
  z += name;
  uint32_t cdSize = uint32_t(z.size()) - cd;
  u32(z, 0x06054b50), u16(z, 0), u16(z, 0), u16(z, 1), u16(z, 1), u32(z, cdSize), u32(z, cd), u16(z, 0);
  return z;
}
#endif

static void testWebMedia() {
  using namespace media;
  // Addresses.
  MediaUrl u = classifyUrl("  https://www.youtube.com/watch?v=jNQXAC9IVRw&t=10s ");
#if MANATEE_YOUTUBE
  CHECK(u.kind == UrlKind::Page && u.youtubeId == "jNQXAC9IVRw" && u.url.find(' ') == std::string::npos);
  CHECK(classifyUrl("youtu.be/jNQXAC9IVRw?si=abc").youtubeId == "jNQXAC9IVRw");
  CHECK(classifyUrl("youtu.be/jNQXAC9IVRw").url == "https://youtu.be/jNQXAC9IVRw");
  CHECK(classifyUrl("https://m.youtube.com/shorts/aaaaaaaaaaa").youtubeId == "aaaaaaaaaaa");
  CHECK(classifyUrl("https://music.youtube.com/watch?list=x&v=bbbbbbbbbbb").youtubeId == "bbbbbbbbbbb");
  CHECK(classifyUrl("https://www.youtube.com/@somechannel").youtubeId.empty());
  CHECK(classifyUrl("https://www.youtube.com/watch?v=short").youtubeId.empty());
#else
  // Without YouTube a YouTube address is just a page, which this build
  // does not open.
  CHECK(u.kind == UrlKind::Page && u.youtubeId.empty() && u.url.find(' ') == std::string::npos);
#endif
  MediaUrl f = classifyUrl("http://192.168.1.5:8000/films/Clip.MKV?token=1");
  CHECK(f.kind == UrlKind::File && f.ext == "mkv");
  CHECK(classifyUrl("https://cdn.example.com/live/index.m3u8").kind == UrlKind::Manifest);
  CHECK(classifyUrl("https://vimeo.com/76979871").kind == UrlKind::Page);
  CHECK(!classifyUrl("").valid() && !classifyUrl("hello").valid() && !classifyUrl("ftp://x.org/a.mp4").valid());
  CHECK(!classifyUrl("https://exa mple.com/a").valid() && !classifyUrl("file:///etc/passwd").valid());
  // Ids.
#if MANATEE_YOUTUBE
  CHECK(webItemId("Youtube", "jNQXAC9IVRw") == "yt:jNQXAC9IVRw" && webItemId("Vimeo", "7") == "web:vimeo:7");
#endif
  std::string d1 = directItemId("https://a.example/x.mp4");
  CHECK(d1 == directItemId("https://a.example/x.mp4") && d1 != directItemId("https://a.example/y.mp4"));
  CHECK(d1.rfind("web:url:", 0) == 0 && d1.size() == 24);
  CHECK(isWebId("yt:x") && isWebId(d1) && !isWebId("0a1b2c") && !isWebId("tmdb:movie:1"));

#if MANATEE_YOUTUBE
  // Versions and sums.
  CHECK(tools::parseYtdlpVersion("2026.12.06\n") == "2026.12.06");
  CHECK(tools::parseYtdlpVersion("Traceback (most recent call last):").empty());
  CHECK(tools::parseDenoVersion("deno 2.9.8 (stable, release, aarch64-unknown-linux-gnu)\nv8 15.0\n") == "2.9.8");
  CHECK(tools::parseDenoVersion("bash: deno: not found").empty());
  CHECK(tools::versionAtLeast("2.10.0", "2.3.0") && tools::versionAtLeast("2.3", "2.3.0"));
  CHECK(!tools::versionAtLeast("2.2.12", "2.3.0") && !tools::versionAtLeast("1.46.3", "2.3.0"));
  CHECK(tools::ytdlpAsset("aarch64") == "yt-dlp_linux_aarch64" && tools::ytdlpAsset("x86_64") == "yt-dlp_linux");
  CHECK(tools::denoAsset("aarch64") == "deno-aarch64-unknown-linux-gnu.zip");
  std::string h(64, 'a');
  std::string sums = "1111111111111111111111111111111111111111111111111111111111111111  yt-dlp\n" + h +
                     "  yt-dlp_linux_aarch64\n" + std::string(64, 'B') + " *deno\n";
  CHECK(tools::sumFor(sums, "yt-dlp_linux_aarch64") == h && tools::sumFor(sums, "yt-dlp_linux").empty());
  CHECK(tools::sumFor(sums, "deno") == std::string(64, 'b'));
  CHECK(tools::sha256("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(tools::sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  std::string big(1000003, 'x');
  tools::Sha256 inPieces;
  inPieces.add(big.data(), 70);
  inPieces.add(big.data() + 70, big.size() - 70);
  CHECK(inPieces.hex() == tools::sha256(big));
  std::string payload;
  for (int i = 0; i < 200000; ++i) payload += char('a' + i % 23);
  std::string zip = makeZip("deno", payload), out;
  CHECK(tools::unzipFile(zip, "deno", out) && out == payload);
  CHECK(!tools::unzipFile(zip, "other", out) && !tools::unzipFile("not a zip", "deno", out));
#endif
  {
    std::string dir = tempDir("manatee-test-path");
    std::string bin = dir + "/b/yt-dlp";
    std::filesystem::create_directories(dir + "/b");
    std::ofstream(bin) << "#!/bin/sh\n";
    ::chmod(bin.c_str(), 0755);
    std::ofstream(dir + "/yt-dlp") << "not executable";
    CHECK(findOnPath("yt-dlp", dir + ":" + dir + "/b") == bin);
    CHECK(findOnPath("yt-dlp", dir).empty());
    std::filesystem::remove_all(dir);
  }

#if MANATEE_YOUTUBE
  // yt-dlp command lines: argument vectors, the address after "--".
  std::vector<std::string> base = {"/data/tools/yt-dlp", "--ignore-config"};
  auto args = ytdlp::resolveArgs(base, "https://youtu.be/jNQXAC9IVRw", 720);
  CHECK(args.size() >= 5 && args[0] == "/data/tools/yt-dlp" && args[args.size() - 2] == "--" &&
        args.back() == "https://youtu.be/jNQXAC9IVRw");
  CHECK(std::find(args.begin(), args.end(), "-J") != args.end() &&
        std::find(args.begin(), args.end(), "--no-playlist") != args.end());
  std::string spec = ytdlp::formatSpec(720);
  CHECK(spec.rfind("bv[height<=720][vcodec^=avc1]", 0) == 0 && spec.find("+ba[acodec^=mp4a]") != std::string::npos);
  CHECK(spec.size() > 2 && spec.substr(spec.size() - 2) == "/b");
  auto dl = ytdlp::downloadArgs(base, "/v/x/info.json", "137", "/v/x/media.mp4");
  auto after = [&](const char* opt) {
    auto it = std::find(dl.begin(), dl.end(), opt);
    return it != dl.end() && it + 1 != dl.end() ? *(it + 1) : std::string();
  };
  CHECK(after("--load-info-json") == "/v/x/info.json" && after("-f") == "137" && after("-o") == "/v/x/media.mp4");
  CHECK(after("--progress-template").rfind("download:MTP ", 0) == 0);

  // yt-dlp's JSON.
  std::string info = R"({"_type":"video","id":"jNQXAC9IVRw","extractor_key":"Youtube","title":"Me at the zoo",
    "channel":"jawed","channel_id":"UC4QobU6STFB0P71PMvOGN5A","duration":19,"upload_date":"20050424",
    "webpage_url":"https://www.youtube.com/watch?v=jNQXAC9IVRw","description":"elephants",
    "thumbnail":"https://i.ytimg.com/vi/jNQXAC9IVRw/hqdefault.jpg?sqp=x",
    "requested_formats":[
      {"format_id":"133","vcodec":"avc1.4D400C","acodec":"none","ext":"mp4","url":"https://v/1","filesize":433081,
       "http_headers":{"User-Agent":"UA","Accept":"*/*"}},
      {"format_id":"140","vcodec":"none","acodec":"mp4a.40.2","ext":"m4a","url":"https://a/1","filesize_approx":309288}]})";
  WebVideo v;
  CHECK(ytdlp::parseInfo(info, v));
  CHECK(v.item.id == "yt:jNQXAC9IVRw" && v.item.kind == ItemKind::Video && v.item.name == "Me at the zoo");
  CHECK(v.item.channel == "jawed" && v.item.runtime == 19 && v.item.year == 2005 && v.item.premiereDate == "2005-04-24");
  CHECK(v.item.thumb.itemId == "web" && v.item.thumb.tag == "https://i.ytimg.com/vi/jNQXAC9IVRw/hqdefault.jpg");
  CHECK(v.videoUrl == "https://v/1" && v.audioUrl == "https://a/1" && v.videoFormat == "133" && v.audioExt == "m4a");
  CHECK(v.size == 433081 + 309288 && v.headers.size() == 2 && isPlayable(v.item));
  WebVideo one;
  CHECK(ytdlp::parseInfo(R"({"id":"7","extractor_key":"Vimeo","title":"T","url":"https://cdn/7.mp4",
    "format_id":"hls-1080","ext":"mp4"})", one));
  CHECK(one.item.id == "web:vimeo:7" && one.videoUrl == "https://cdn/7.mp4" && one.audioUrl.empty());
  CHECK(!ytdlp::parseInfo(R"({"_type":"playlist","id":"PL1","entries":[]})", one));
  CHECK(!ytdlp::parseInfo("not json", one));
  int64_t done = 0, total = 0;
  double rate = 0;
  CHECK(ytdlp::parseProgress("MTP 1024 4096 NA 512.5", done, total, rate) && done == 1024 && total == 4096 &&
        rate == 512.5);
  CHECK(ytdlp::parseProgress("MTP 10 NA 900.0 NA", done, total, rate) && total == 900 && rate == 0);
  CHECK(!ytdlp::parseProgress("[download] 50%", done, total, rate));
  std::string msg;
  CHECK(!ytdlp::retryable("ERROR: [youtube] x: Private video. Sign in if you've been granted access", msg));
  CHECK(!ytdlp::retryable("ERROR: [youtube] x: Sign in to confirm your age.", msg));
  CHECK(ytdlp::retryable("ERROR: [youtube] x: Sign in to confirm you're not a bot.", msg));
  CHECK(ytdlp::retryable("ERROR: unable to download video data: <urlopen error timed out>", msg));
#endif

  // The subprocess runner: arguments are not run through a shell.
  ProcessResult pr = runProcess({"/bin/sh", "-c", "echo \"$0\"; echo oops >&2; exit 3", "a b;$(x)"});
  CHECK(pr.started && pr.exitCode == 3 && pr.out == "a b;$(x)\n" && pr.err == "oops\n" && !pr.ok());
  std::vector<std::string> lines;
  ProcessOptions po;
  po.onLine = [&](const std::string& l) { lines.push_back(l); };
  CHECK(runProcess({"/bin/sh", "-c", "printf 'one\\ntwo\\rthree'"}, po).ok() && lines.size() == 3 &&
        lines[2] == "three");
  ProcessOptions slow;
  slow.timeoutMs = 200;
  auto t0 = std::chrono::steady_clock::now();
  ProcessResult tr = runProcess({"/bin/sh", "-c", "sleep 5 & wait"}, slow);
  CHECK(tr.timedOut && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3));
  CHECK(!runProcess({"/nonexistent/yt-dlp", "--version"}).started);
}

// Version 3 stores gain the source columns; web rows keep theirs.
static void testWebStore() {
  using namespace media;
  std::string dir = tempDir("manatee-test-webstore");
  std::string path = dir + "/meta.db";
  sqlite3* db = nullptr;
  sqlite3_open(path.c_str(), &db);
  sqlite3_exec(db,
               "CREATE TABLE entries(key TEXT PRIMARY KEY, value TEXT NOT NULL, updated INTEGER NOT NULL);"
               "CREATE TABLE downloads(item_id TEXT PRIMARY KEY, kind INTEGER NOT NULL, series_id TEXT NOT NULL "
               "DEFAULT '', season_id TEXT NOT NULL DEFAULT '', state INTEGER NOT NULL, error TEXT NOT NULL DEFAULT '',"
               " volume TEXT NOT NULL, folder TEXT NOT NULL DEFAULT '', file TEXT NOT NULL DEFAULT '',"
               " bytes_total INTEGER NOT NULL DEFAULT 0, bytes_done INTEGER NOT NULL DEFAULT 0,"
               " bytes_synced INTEGER NOT NULL DEFAULT 0, extra_bytes INTEGER NOT NULL DEFAULT 0,"
               " added INTEGER NOT NULL, completed INTEGER NOT NULL DEFAULT 0, item TEXT NOT NULL DEFAULT '',"
               " files TEXT NOT NULL DEFAULT '');"
               "CREATE TABLE offline_items(id TEXT PRIMARY KEY, item TEXT NOT NULL);"
               "CREATE TABLE user_state(item_id TEXT PRIMARY KEY, position REAL NOT NULL, played INTEGER NOT NULL,"
               " updated INTEGER NOT NULL, dirty INTEGER NOT NULL);"
               "CREATE TABLE track_prefs(scope TEXT PRIMARY KEY, audio TEXT NOT NULL DEFAULT '',"
               " subtitles TEXT NOT NULL DEFAULT '', updated INTEGER NOT NULL);"
               "INSERT INTO downloads(item_id, kind, state, volume, added) VALUES('m1', 1, 4, 'internal', 5);"
               "PRAGMA user_version=3;",
               nullptr, nullptr, nullptr);
  sqlite3_close(db);
  CacheStore store;
  CHECK(store.open(path));
  auto rows = offline_store::loadDownloads(store);
  CHECK(rows.size() == 1 && rows[0].itemId == "m1" && rows[0].source.empty() && rows[0].state == DownloadState::Done);
  DownloadRow r;
  r.itemId = "yt:jNQXAC9IVRw";
  r.kind = ItemKind::Video;
  r.volume = "internal";
  r.source = "ytdlp";
  r.sourceUrl = "https://youtu.be/jNQXAC9IVRw";
  r.item.channel = "jawed";
  r.item.webUrl = r.sourceUrl;
  r.files.audioFile = "audio.m4a";
  offline_store::saveDownload(store, r);
  rows = offline_store::loadDownloads(store);
  CHECK(rows.size() == 2 && rows[1].source == "ytdlp" && rows[1].sourceUrl == r.sourceUrl);
  CHECK(rows.size() == 2 && rows[1].item.channel == "jawed" && rows[1].files.audioFile == "audio.m4a");
  // Progress on web videos stays on the device: never dirty.
  LocalStates states(&store);
  states.save("yt:jNQXAC9IVRw", 30, false);
  states.save("m1", 30, false);
  auto dirty = states.dirty();
  CHECK(dirty.size() == 1 && dirty[0].itemId == "m1");
  store.close();
  std::filesystem::remove_all(dir);
}

// The resume rule (Jellyfin's 5% and 90%): a stop from PlaybackSession
// through the offline repository, and what Continue Watching shows.
static void testResumeRule() {
  using namespace media;
  CHECK(stopResult(950, 1000) == StopResult::Played && stopResult(900, 1000) == StopResult::Played);
  CHECK(stopResult(30, 1000) == StopResult::NoResume && stopResult(500, 1000) == StopResult::Resume);
  CHECK(stopResult(30, 0) == StopResult::Resume);  // runtime unknown
  CHECK(resumePoint(500, 1000) && !resumePoint(920, 1000) && !resumePoint(30, 1000));
  CHECK(resumePoint(20, 0) && !resumePoint(5, 0));

  std::string dir = tempDir("manatee-test-resume");
  CacheStore store;
  CHECK(store.open(dir + "/meta.db"));
  for (int i = 1; i <= 4; ++i) {
    DownloadRow r;
    r.itemId = "m" + std::to_string(i);
    r.kind = ItemKind::Movie;
    r.state = DownloadState::Done;
    r.volume = "internal";
    r.order = i;
    r.item.id = r.itemId;
    r.item.kind = ItemKind::Movie;
    r.item.name = "Film " + std::to_string(i);
    r.item.runtime = 1000;
    offline_store::saveDownload(store, r);
  }
  FakeVolumes src;
  VolumeList vols(&src, dir + "/internal");
  MainQueue main;
  net::BlockedTransport t;
  {
    DownloadManager dm(&store, &t, &main, &vols, dir + "/art", "k", 1);
    LocalStates states(&store);
    OfflineRepository repo(&dm, &states, &main);
    auto play = [&](const std::string& id, double runtime) {
      Playable p;
      p.item.id = id;
      p.item.runtime = runtime;
      return PlaybackSession(&repo, p);
    };
    auto state = [&](const std::string& id) {
      LocalState l;
      CHECK(states.get(id, l));
      return l;
    };
    // Stopped at 95% (credits, Up Next, Back): played, no resume point.
    PlaybackSession a = play("m1", 1000);
    a.update(0, true, 900, 1000, false, false);
    a.stop(950);
    CHECK(state("m1").played && state("m1").position == 0 && a.reportsSent() == 3);
    // Under 5%: no resume point, not played.
    PlaybackSession b = play("m2", 1000);
    b.update(0, true, 0, 1000, false, false);
    b.stop(30);
    CHECK(!state("m2").played && state("m2").position == 0 && b.reportsSent() == 2);
    // Halfway: kept.
    PlaybackSession c = play("m3", 1000);
    c.update(0, true, 400, 1000, false, false);
    c.stop(500);
    CHECK(!state("m3").played && near(float(state("m3").position), 500));
    // The natural end: played, one stop and one played report, and the
    // stop that follows sends nothing more.
    PlaybackSession d = play("m4", 0);  // the player's duration stands in
    d.update(0, true, 990, 1000, false, false);
    d.update(0.1, true, 1000, 1000, false, true);
    d.stop(1000);
    CHECK(d.endReached() && d.reportsSent() == 3 && state("m4").played && state("m4").position == 0);
    // An unknown runtime keeps the position as before.
    PlaybackSession e = play("m5", 0);
    e.update(0, true, 990, 0, false, false);
    e.stop(995);
    CHECK(!state("m5").played && near(float(state("m5").position), 995));

    // Continue Watching: 50% shows; 92% (an old save) and 3% do not.
    states.save("m1", 920, false);
    states.save("m2", 30, false);
    Home h;
    bool answered = false;
    repo.home([&](const Result<Home>& r) {
      h = r.value;
      answered = true;
    });
    for (int i = 0; i < 500 && !answered; ++i) {
      main.drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(answered);
    const Row* resume = nullptr;
    for (auto& row : h.rows)
      if (row.kind == RowKind::ContinueWatching) resume = &row;
    CHECK(resume && resume->items.size() == 1 && resume->items[0].id == "m3");
    Item it;
    it.id = "m1";
    it.runtime = 1000;
    states.apply(it, false);
    CHECK(!resumable(it));  // no Resume button either
  }
  store.close();
  std::filesystem::remove_all(dir);
}

// A media file by its address downloads with no Jellyfin server.
// Paste media URL: a media file or a playlist becomes an item at once.
// Without YouTube (the Steam build) a page address is refused with a
// plain reason, since nothing could read it.
static void testLookupUrl() {
  using namespace media;
  std::string dir = tempDir("manatee-test-lookup");
  CacheStore store;
  CHECK(store.open(dir + "/meta.db"));
  FakeVolumes src;
  VolumeList vols(&src, dir + "/internal");
  MainQueue main;
  net::BlockedTransport t;
  {
    LibraryRepository::Options o;
    o.artDir = dir + "/art";
    o.folderPrefix = "k";
    LibraryRepository repo(o, &store, &t, &main, &vols);
    auto look = [&](const std::string& url) {
      Result<Item> got;
      bool answered = false;
      repo.lookupUrl(url, [&](const Result<Item>& r) {
        got = r;
        answered = true;
      });
      for (int i = 0; i < 500 && !answered; ++i) {
        main.drain();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      CHECK(answered);
      return got;
    };
    Result<Item> file = look("files.example/films/Clip.mkv");
    CHECK(file.ok && file.value.id == directItemId("https://files.example/films/Clip.mkv") &&
          file.value.name == "Clip.mkv" && file.value.kind == ItemKind::Video);
    Result<Item> hls = look("https://cdn.example/live/index.m3u8?t=1");
    CHECK(hls.ok && hls.value.webUrl == "https://cdn.example/live/index.m3u8?t=1");
    CHECK(!look("not an address").ok);
#if !MANATEE_YOUTUBE
    Result<Item> page = look("https://www.youtube.com/watch?v=jNQXAC9IVRw");
    CHECK(!page.ok && page.error.find("media file") != std::string::npos);
#endif
  }
  store.close();
  std::filesystem::remove_all(dir);
}

static void testDirectDownload() {
  using namespace media;
  std::string dir = tempDir("manatee-test-direct");
  CacheStore store;
  CHECK(store.open(dir + "/meta.db"));
  FakeVolumes src;
  VolumeList vols(&src, dir + "/internal");
  MainQueue main;
  FakeMedia t;
  t.blob.assign(300000, 'v');
  Item it;
  it.webUrl = "http://files.example/stream/clip.mp4";
  it.id = directItemId(it.webUrl);
  it.kind = ItemKind::Video;
  it.name = "clip.mp4";
  {
    DownloadManager dm(&store, &t, &main, &vols, dir + "/art", "k", 2);
    dm.add(it);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(dm.info(it).state == DownloadState::Queued);  // web not allowed yet
    dm.setWebAllowed(true);
    for (int i = 0; i < 1500 && dm.info(it).state != DownloadState::Done; ++i) {
      main.drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    Playable p;
    CHECK(dm.info(it).state == DownloadState::Done && dm.localPlayable(it.id, p));
    CHECK(readFile(p.url) == t.blob && p.url.size() > 9 && p.url.substr(p.url.size() - 9) == "media.mp4");
    CHECK(p.audioUrl.empty());
  }
  auto rows = offline_store::loadDownloads(store);
  CHECK(rows.size() == 1 && rows[0].source == "direct" && rows[0].sourceUrl == it.webUrl);
  store.close();
  std::filesystem::remove_all(dir);
}

// Pinned placement: the screen keeps its spot in view, following yaw,
// pitch and position smoothly, still under jitter, never trailing by more
// than the cap; it needs no position, and the modes switch without moving
// the screen out of view.
static void testPinned() {
  constexpr float dt = 1.0f / 90;
  auto yawHead = [](float deg, Vec3 at = {0, 1.6f, 0}) { return Pose{at, Quat::axisAngle({0, 1, 0}, radians(deg))}; };
  auto yawDeg = [](const Pose& p) { return degrees(yawOf(p.forward())); };
  auto angle = [](const Quat& a, const Quat& b) {
    float d = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
    return degrees(2.0f * std::acos(clampf(d, 0, 1)));
  };
  auto same = [&](const Pose& a, const Pose& b) {
    return near(a.position, b.position, 1e-6f) && angle(a.orientation, b.orientation) < 1e-3f;
  };
  {
    // A screen off to one side stays level when the pinned anchor pitches,
    // and keeps its own roll.
    for (float rollDeg : {0.f, 10.f}) {
      ScreenPlacement sp;
      sp.center = {1.2f, -0.3f, -2.2f};
      sp.roll = radians(rollDeg);
      sp.face();
      for (float pitchDeg : {-45.f, -20.f, 30.f, 60.f}) {
        Pose anchor{{0, 1.6f, 0}, Quat::yawPitch(radians(25), radians(pitchDeg))};
        ScreenGeometry g = ScreenGeometry::make(sp, anchor, 16.f / 9, 0);
        Vec3 right = g.pose.orientation.rotate({1, 0, 0});
        Vec3 d = g.pose.orientation.rotate({0, 0, -1});
        Vec3 level = normalize(cross(d, Vec3{0, 1, 0}));  // right of the line of sight, level
        float roll = degrees(std::atan2(dot(cross(level, right), d), dot(level, right)));
        CHECK(std::fabs(roll + rollDeg) < 0.01f || std::fabs(roll - rollDeg) < 0.01f);
        // The facing still points from the anchor's view at the screen.
        Pose raw = anchor * Pose{sp.center, sp.orientation};
        CHECK(near(d, raw.orientation.rotate({0, 0, -1}), 1e-5f));
        CHECK(near(g.pose.position, anchor.transform(sp.center), 1e-5f));
      }
    }
  }
  // A follower pinned with the anchor right at the head, facing ahead.
  auto pinned = [&](PinFollow& f, Pose& anchor, const Pose& head) {
    anchor = anchorFromHead(head);
    f.pin(head, anchor);
  };

  // Names and the quick bar's steps.
  CHECK(placementFromName("pinned") == Placement::Pinned && placementFromName("lock") == Placement::Lock);
  CHECK(placementFromName("nonsense") == Placement::Follow);
  CHECK(std::string(placementName(Placement::Pinned)) == "pinned");
  CHECK(nextPlacement(Placement::Follow, true) == Placement::Lock);
  CHECK(nextPlacement(Placement::Lock, true) == Placement::Pinned);
  CHECK(nextPlacement(Placement::Pinned, true) == Placement::Follow);
  CHECK(nextPlacement(Placement::Lock, false) == Placement::Pinned);
  CHECK(nextPlacement(Placement::Pinned, false) == Placement::Lock);

  auto exact = [](const Pose& a, const Pose& b) {
    return a.position.x == b.position.x && a.position.y == b.position.y && a.position.z == b.position.z &&
           a.orientation.x == b.orientation.x && a.orientation.y == b.orientation.y &&
           a.orientation.z == b.orientation.z && a.orientation.w == b.orientation.w;
  };
  auto pitchDeg = [](const Pose& p) { return degrees(std::asin(clampf(p.forward().y, -1, 1))); };
  auto upright = [](const Pose& p) { return std::fabs(p.orientation.rotate({1, 0, 0}).y) < 1e-5f; };
  auto head2 = [](float yaw, float pitch, Vec3 at = {0, 1.6f, 0}) {
    return Pose{at, Quat::yawPitch(radians(yaw), radians(pitch))};
  };
  uint32_t seed = 7;
  auto noise = [&](float amp) {  // -amp..amp
    seed = seed * 1664525u + 1013904223u;
    return (float(seed >> 8) / float(1 << 24) * 2 - 1) * amp;
  };

  // Jitter and breathing leave it still: +-0.5 degrees of yaw and pitch
  // and +-3 mm each frame, a 5 mm sway at breathing pace, and a head
  // tilted 30 degrees, for 10 s.
  {
    PinFollow f;
    Pose head = yawHead(0), anchor;
    pinned(f, anchor, head);
    Pose start = anchor;
    bool still = true;
    for (int i = 0; i < 900; ++i) {
      float sway = 0.005f * std::sin(2 * kPi * 0.25f * i * dt);
      Vec3 at{noise(0.003f), 1.6f + sway + noise(0.003f), noise(0.003f)};
      head = Pose{at, Quat::yawPitch(radians(noise(0.5f)), radians(noise(0.5f))) *
                          Quat::axisAngle({0, 0, 1}, radians(i < 450 ? 0 : 30))};
      still &= !f.update(head, anchor, dt, false) && exact(anchor, start);
    }
    CHECK(still && f.moves() == 0);
  }

  // A turn of the head: yaw, pitch, or both. The screen follows during the
  // turn, starts without a jump in speed, never overshoots or backs up,
  // never trails by more than the cap, ends at home, upright, and stays.
  struct Turn {
    float yaw, pitch, seconds;
  };
  auto turn = [&](Turn t, float step, std::vector<float>* trace = nullptr) {
    PinFollow f;
    Pose head = yawHead(0), anchor;
    pinned(f, anchor, head);
    float total = std::hypot(t.yaw, t.pitch);
    std::vector<float> along;  // degrees of the way, per frame
    float maxLag = 0;
    bool uprightAll = true;
    int frames = int(3.0f / step), headStill = -1;
    for (int i = 1; i <= frames; ++i) {
      float u = std::min(1.0f, i * step / t.seconds);
      u = u * u * (3 - 2 * u);  // the head eases in and out, as heads do
      if (headStill < 0 && u >= 1) headStill = i;
      head = head2(t.yaw * u, t.pitch * u);
      f.update(head, anchor, step, false);
      float y = yawDeg(anchor), p = pitchDeg(anchor);
      along.push_back((y * t.yaw + p * t.pitch) / total);
      if (trace) trace->push_back(along.back());
      maxLag = std::max(maxLag, angle(anchor.orientation, head.orientation));
      uprightAll &= upright(anchor);
    }
    CHECK(uprightAll);
    CHECK(maxLag <= degrees(PinFollow::kMaxLag) + 0.05f);
    CHECK(*std::max_element(along.begin(), along.end()) <= total + 0.01f);  // no overshoot
    float backs = 0, harshest = 0, first = -1, peak = 0;
    for (size_t i = 1; i < along.size(); ++i) {
      float v = (along[i] - along[i - 1]) / step;
      float v0 = i >= 2 ? (along[i - 1] - along[i - 2]) / step : 0;
      backs = std::min(backs, v);
      harshest = std::max(harshest, std::fabs(v - v0) / step);
      peak = std::max(peak, v);
      if (first < 0 && v > 0) first = v;
    }
    CHECK(backs > -1e-3f);  // never backs up
    CHECK(first < 0.02f * peak);  // a soft start
    // No step in speed: never pushed much harder than the head itself
    // turns (an eased turn peaks at 6 times its angle over its time
    // squared). The squeeze near the cap adds a little.
    CHECK(harshest < 1.3f * 6 * total / (t.seconds * t.seconds));
    CHECK(!f.moving() && f.moves() == 1);
    CHECK(std::fabs(yawDeg(anchor) - t.yaw) < 0.15f && std::fabs(pitchDeg(anchor) - t.pitch) < 0.15f);
    // At home within a second of the head stopping (98% of the way).
    size_t k = size_t(headStill) - 1;
    while (k < along.size() && along[k] < 0.98f * total) ++k;
    CHECK((float(k) - float(headStill - 1)) * step < 1.0f);
    // Still from then on.
    Pose rest = anchor;
    for (int i = 0; i < int(1 / step); ++i) f.update(head, anchor, step, false);
    CHECK(exact(anchor, rest));
    return peak;
  };
  turn({40, 0, 0.45f}, dt);
  turn({0, 30, 0.4f}, dt);
  turn({-35, -25, 0.5f}, dt);
  // Frame-rate independent: the same turn at 90 and 45 Hz takes the same path.
  {
    std::vector<float> a90, a45;
    turn({40, 0, 0.45f}, dt, &a90);
    turn({40, 0, 0.45f}, 2 * dt, &a45);
    float worst = 0;
    for (size_t i = 0; i < a45.size() && 2 * i + 1 < a90.size(); ++i)
      worst = std::max(worst, std::fabs(a45[i] - a90[2 * i + 1]));
    CHECK(worst < 0.5f);
  }

  // A fast turn: 180 degrees at 600 degrees/s. The screen never trails by
  // more than the cap, and ends at home without overshoot.
  {
    PinFollow f;
    Pose head = yawHead(0), anchor;
    pinned(f, anchor, head);
    float worst = 0, most = 0;
    for (int i = 1; i <= 360; ++i) {
      head = yawHead(std::min(180.0f, 600.0f * i * dt));
      f.update(head, anchor, dt, false);
      worst = std::max(worst, angle(anchor.orientation, head.orientation));
      most = std::max(most, yawDeg(anchor) < -90 ? yawDeg(anchor) + 360 : yawDeg(anchor));
    }
    CHECK(worst <= degrees(PinFollow::kMaxLag) + 0.05f && worst > degrees(PinFollow::kSoftLag));
    CHECK(most <= 180.01f && std::fabs(std::fabs(yawDeg(anchor)) - 180) < 0.15f && !f.moving());
  }

  // Walking 1 m to the side and stopping, then sitting down 0.4 m: the
  // screen comes along.
  {
    PinFollow f;
    Pose head = yawHead(0), anchor;
    pinned(f, anchor, head);
    for (int i = 1; i <= 90; ++i) f.update(head = yawHead(0, {i / 90.0f, 1.6f, 0}), anchor, dt, false);
    for (int i = 0; i < 270; ++i) f.update(head, anchor, dt, false);
    CHECK(near(anchor.position, head.position, 0.003f) && near(yawDeg(anchor), 0, 1e-3f) && !f.moving());
    for (int i = 1; i <= 90; ++i) f.update(head = yawHead(0, {1, 1.6f - 0.4f * i / 90, 0}), anchor, dt, false);
    for (int i = 0; i < 270; ++i) f.update(head, anchor, dt, false);
    CHECK(near(anchor.position, head.position, 0.003f) && f.moves() == 2);
  }

  // The screen keeps its direction and distance in view wherever the head
  // turns, however the anchor sat when it was pinned: looking up, the
  // anchor turned away, above or beside the head, the screen off center.
  // Also with the head tilted, and looking steeply up and down.
  for (float roll : {0.f, 8.f})
    for (Pose anchor0 : {yawHead(0), yawHead(-40, {0.3f, 1.4f, 0.2f}), Pose{{0, 1.7f, -0.5f}, head2(-20, 10).orientation}})
      for (Vec3 center : {Vec3{0, 1.2f, -2.2f}, Vec3{0.8f, -0.3f, -2}}) {
        PinFollow f;
        Pose anchor = anchor0, head = head2(5, 35);
        ScreenPlacement sp;
        sp.center = center;
        sp.face();
        Vec3 world = anchor.transform(center);
        Vec3 seen = head.inverseTransform(world);
        f.pin(head, anchor);
        CHECK(near(anchor.transform(center), world, 1e-5f));  // pinning moves nothing
        float worst = 0, tilt = 0;
        for (Vec2 to : {Vec2{5, -30}, Vec2{-60, -55}, Vec2{-60, -70}, Vec2{100, 60}, Vec2{5, 35}}) {
          Pose level = head2(to.x, to.y, {0.1f, 1.5f, 0});
          head = level;
          head.orientation = head.orientation * Quat::axisAngle({0, 0, 1}, radians(roll));
          for (int i = 0; i < 300; ++i) f.update(head, anchor, dt, false);
          worst = std::max(worst, length(level.inverseTransform(anchor.transform(center)) - seen));
          Pose shown = ScreenGeometry::make(sp, anchor, 16.f / 9, 0).pose;
          tilt = std::max(tilt, std::fabs(shown.right().y));
        }
        CHECK(worst < 0.02f && tilt < 1e-4f);
      }

  // So does the anchor: 20 degrees right, 10 up and half a metre ahead.
  {
    PinFollow f;
    Pose head = yawHead(0);
    Pose anchor{{0, 1.6f, -0.5f}, Quat::yawPitch(radians(-20), radians(10))};
    f.pin(head, anchor);
    for (int i = 1; i <= 90; ++i) f.update(head = head2(-90.0f * i / 90, 20.0f * i / 90), anchor, dt, false);
    for (int i = 0; i < 300; ++i) f.update(head, anchor, dt, false);
    CHECK(near(head.inverseTransform(anchor.position), {0, 0, -0.5f}, 0.005f));
    CHECK(angle(head.orientation.conjugate() * anchor.orientation, Quat::yawPitch(radians(-20), radians(10))) < 0.2f);
  }

  // A grab holds it and pins anew where the screen was left: turn 30
  // degrees while holding, let go, and nothing moves; turn 20 more and it
  // keeps the new 30 degree offset.
  {
    PinFollow f;
    Pose head = yawHead(0), anchor;
    pinned(f, anchor, head);
    Pose left = anchor;
    bool quiet = true;
    for (int i = 1; i <= 30; ++i) quiet &= !f.update(head = yawHead(30.0f * i / 30), anchor, dt, true);
    CHECK(quiet && same(anchor, left));
    for (int i = 0; i < 180; ++i) quiet &= !f.update(head, anchor, dt, false);
    CHECK(quiet && f.moves() == 0 && same(anchor, left));
    for (int i = 1; i <= 30; ++i) f.update(head = yawHead(30.0f + 20.0f * i / 30), anchor, dt, false);
    for (int i = 0; i < 300; ++i) f.update(head, anchor, dt, false);
    CHECK(std::fabs(yawDeg(anchor) - 20) < 0.15f);
  }

  // Lying back to look straight up: the screen goes up too, stays
  // defined, upright, and comes back down.
  {
    PinFollow f;
    Pose head = yawHead(0), anchor;
    pinned(f, anchor, head);
    bool fine = true;
    for (int i = 1; i <= 360; ++i) {
      f.update(head = head2(0, std::min(90.0f, 90.0f * i / 90)), anchor, dt, false);
      fine &= finite(anchor) && upright(anchor);
    }
    CHECK(fine && pitchDeg(anchor) > 88 && std::fabs(wrapAngle(yawOf(anchorFromHead(anchor).forward()))) < 1e-3f);
    for (int i = 1; i <= 360; ++i) f.update(head = head2(0, std::max(0.0f, 90.0f - 90.0f * i / 90)), anchor, dt, false);
    CHECK(std::fabs(pitchDeg(anchor)) < 0.15f && std::fabs(yawDeg(anchor)) < 0.15f);
  }

  // Position lost: the stabiliser holds the head's position, and turning
  // alone brings the screen round, at the same distance.
  {
    HeadStabilizer stab;
    ScreenAnchor anchors;
    TrackedPose tp;
    tp.pose = yawHead(0);
    stab.update(tp, dt);
    anchors.start(stab.head());
    anchors.setMode(Placement::Pinned, stab.head());
    for (int i = 1; i <= 500; ++i) {
      tp.pose = yawHead(-60.0f * std::min(1.0f, i / 90.0f));
      tp.pose.position = {std::sin(i * 0.7f) * 40, 1e6f, -9e5f};  // garbage
      tp.positionValid = tp.positionTracked = false;
      stab.update(tp, dt);
      anchors.update(stab.head(), dt, false);
    }
    CHECK(anchors.pinFollow().moves() >= 1 && near(yawDeg(anchors.anchor()), -60, 0.15f));
    CHECK(near(anchors.anchor().position, stab.head().position, 1e-3f));
    CHECK(stab.orientationOnly());
  }

  // Mode switches.
  {
    ScreenAnchor a;
    Pose head = yawHead(0);
    a.start(head);
    Pose room0 = a.room();
    a.setMode(Placement::Pinned, head);
    CHECK(a.pinned());
    // Turn away: the screen comes along; the room stays.
    for (int i = 1; i <= 90; ++i) a.update(head = yawHead(-i), dt, true);
    for (int i = 0; i < 300; ++i) a.update(head, dt, true);
    CHECK(near(yawDeg(a.anchor()), -90, 0.15f));
    CHECK(near(a.room().position, room0.position) && angle(a.room().orientation, room0.orientation) < 0.01f);
    // Unpinned: world-placed right where it was, in view.
    Pose before = a.anchor();
    a.setMode(Placement::Lock, head);
    CHECK(!a.pinned());
    for (int i = 0; i < 30; ++i) a.update(head, dt, true);
    CHECK(near(a.anchor().position, before.position) && angle(a.anchor().orientation, before.orientation) < 0.01f);
    // ... and it stays there when the head turns back.
    for (int i = 0; i < 90; ++i) a.update(head = yawHead(-90.0f + i), dt, true);
    CHECK(angle(a.anchor().orientation, before.orientation) < 0.01f);
    // The room catches up with the screen.
    for (int i = 0; i < 300; ++i) a.update(head, dt, true);
    CHECK(angle(a.room().orientation, anchorFromHead(before).orientation) < 0.05f);

    // Recenter while pinned: still pinned, and the screen comes in front,
    // even from inside the zone; home is now straight ahead.
    a.setMode(Placement::Pinned, head);
    int moves = a.pinFollow().moves();
    head = yawHead(15);
    for (int i = 1; i <= 30; ++i) a.update(head2(-90.0f + 105.0f * i / 30, 0), dt, true, true);  // held
    for (int i = 0; i < 30; ++i) a.update(head, dt, true);
    a.recenter(head);
    CHECK(a.pinned());
    for (int i = 0; i < 300; ++i) a.update(head, dt, true);
    CHECK(near(yawDeg(a.anchor()), 15, 0.15f) && a.pinFollow().moves() == moves + 1);
    // From a small offset inside the zone too.
    a.setMode(Placement::Lock, head);
    a.setMode(Placement::Pinned, yawHead(16));
    a.recenter(yawHead(16));
    for (int i = 0; i < 300; ++i) a.update(yawHead(16), dt, true);
    CHECK(near(yawDeg(a.anchor()), 16, 0.15f) && !a.pinFollow().moving());
    // Unpinned, a recenter brings the screen in front, world-placed.
    a.setMode(Placement::Follow, head);
    head = yawHead(40);
    a.recenter(head);
    for (int i = 0; i < 200; ++i) a.update(head, dt, true);
    CHECK(near(yawDeg(a.anchor()), 40, 0.01f));
    // A runtime recenter while pinned moves only the room.
    a.setMode(Placement::Pinned, head);
    Pose kept = a.anchor();
    a.recenter(yawHead(80), true);
    CHECK(a.pinned() && same(a.anchor(), kept) && near(yawDeg(a.room()), 80, 0.01f));
  }

  // Undoing a reset: a recenter, then back to the copy from before it.
  // Locked, the anchor and room glide back; pinned, the anchor is back at
  // once and stays pinned.
  for (Placement m : {Placement::Lock, Placement::Pinned}) {
    ScreenAnchor a;
    Pose head = yawHead(0);
    a.start(head);
    a.setMode(m, head);
    for (int i = 0; i < 60; ++i) a.update(head, dt, true);
    ScreenAnchor saved = a;
    Pose before = a.anchor(), roomBefore = a.room();
    head = yawHead(70);
    a.recenter(head);
    for (int i = 0; i < 300; ++i) a.update(head, dt, true);
    CHECK(near(yawDeg(a.anchor()), 70, 0.15f));
    a.restore(saved);
    CHECK(a.mode() == m);
    if (m == Placement::Pinned) {
      // Back where it was; from there it comes after the head as before.
      CHECK(a.pinned() && angle(a.anchor().orientation, before.orientation) < 0.01f);
      continue;
    }
    CHECK(near(yawDeg(a.anchor()), 70, 0.01f));  // starts where it is
    for (int i = 0; i < 300; ++i) a.update(head, dt, true);
    CHECK(angle(a.anchor().orientation, before.orientation) < 0.01f);
    CHECK(angle(a.room().orientation, roomBefore.orientation) < 0.05f);
  }

  // Plane mode follow runs only in Follow; Pinned has its own.
  for (Placement m : {Placement::Follow, Placement::Lock, Placement::Pinned}) {
    ScreenAnchor a;
    Pose head = yawHead(0);
    a.start(head);
    a.setMode(m, head);
    // A slow 40 degree vehicle turn, then sitting still.
    for (int i = 1; i <= 400; ++i) a.update(head = yawHead(40.0f * std::min(1.0f, i / 360.0f)), dt, true);
    for (int i = 0; i < 900; ++i) a.update(head, dt, true);
    float off = std::fabs(degrees(wrapAngle(yawOf(head.forward()) - yawOf(a.anchor().forward()))));
    if (m == Placement::Lock) CHECK(a.follows() == 0 && off > 35);
    if (m == Placement::Follow) CHECK(a.follows() == 1 && off < 1);
    if (m == Placement::Pinned) CHECK(a.follows() == 0 && a.pinFollow().moves() >= 1 && off < 0.5f);
  }
}

// A test JPEG of `w` x `h`, a gradient.
static std::string testJpeg(int w, int h) {
  std::vector<unsigned char> px(size_t(w) * h * 3);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      unsigned char* p = &px[(size_t(y) * w + x) * 3];
      p[0] = (unsigned char)(x * 255 / std::max(1, w - 1));
      p[1] = (unsigned char)(y * 255 / std::max(1, h - 1));
      p[2] = 90;
    }
  tjhandle e = tjInitCompress();
  unsigned char* jpeg = nullptr;
  unsigned long size = 0;
  tjCompress2(e, px.data(), w, 0, h, TJPF_RGB, &jpeg, &size, TJSAMP_420, 90, 0);
  std::string out(reinterpret_cast<char*>(jpeg), size);
  tjFree(jpeg);
  tjDestroy(e);
  return out;
}

// Environments: info.json read with limits, the folders listed in order
// (a user folder replacing a bundled one, broken ones left out), panoramas
// decoded as JPEGs only and only at 2:1, mipmaps, and thumbnails.
static void testEnvironments() {
  namespace fs = std::filesystem;
  // info.json: kept in range, wrong types ignored, control characters out.
  EnvironmentInfo e;
  e.name = "folder";
  parseEnvironmentInfo(R"({"name":"Lake\u0007 at dusk","dim":3,"yaw":90,"order":2,"author":"A. N. Other"})", e);
  CHECK(e.name == "Lake at dusk" && e.dim == 1.0f && near(e.yaw, radians(90)) && e.order == 2 && e.author == "A. N. Other");
  EnvironmentInfo f;
  parseEnvironmentInfo(R"({"name":42,"dim":"bright","yaw":null})", f);
  CHECK(f.name.empty() && f.dim == 0.7f && f.yaw == 0);
  parseEnvironmentInfo("not json", f);
  parseEnvironmentInfo(R"({"name":")" + std::string(500, 'x') + R"(","dim":0.01})", f);
  CHECK(f.name.size() <= 120 && f.dim == 0.2f);

  std::string root = tempDir("manatee-test-envs");
  std::string bundled = root + "/assets", user = root + "/user";
  std::string jpeg = testJpeg(512, 256);
  auto put = [](const std::string& path, const std::string& bytes) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
  };
  put(bundled + "/lake/panorama.jpg", jpeg);
  put(bundled + "/lake/info.json", R"({"name":"Lake","order":2})");
  put(bundled + "/lake/thumb.jpg", testJpeg(64, 32));
  put(bundled + "/hills/panorama.jpg", jpeg);
  put(bundled + "/hills/info.json", R"({"name":"Hills","order":1})");
  put(bundled + "/empty/info.json", R"({"name":"Nothing"})");  // no panorama
  put(user + "/lake/panorama.jpg", jpeg);                       // replaces the bundled lake
  put(user + "/lake/info.json", R"({"name":"My lake"})");
  put(user + "/attic/panorama.jpg", jpeg);                      // no info: named by its folder
  put(user + "/junk/panorama.jpg", "GIF89a this is not a jpeg");
  put(user + "/void/panorama.jpg", jpeg);                       // may not take Void's place
  std::vector<EnvironmentInfo> list = listEnvironments(bundled, user);
  std::vector<std::string> ids;
  for (auto& x : list) ids.push_back(x.id);
  CHECK((ids == std::vector<std::string>{"void", "hills", "attic", "lake"}));
  CHECK(list[0].isVoid() && list[1].bundled && !list[3].bundled && list[3].name == "My lake");
  CHECK(list[2].name == "attic" && list[2].thumb.empty() && list[1].thumb.empty());
  CHECK(findEnvironment(list, "hills").name == "Hills" && findEnvironment(list, "gone").isVoid());
  CHECK(listEnvironments(root + "/none", "").size() == 1);

  // Decoding: only JPEGs, only about 2:1; mipmaps down to a pixel high.
  PanoramaImage img;
  std::string err;
  CHECK(panorama::decode(jpeg, 8192, img, err) && img.width == 512 && img.height == 256);
  CHECK(img.levels.size() == 9 && img.levels.back().size() == 2 * 1 * 4);
  CHECK(img.levels[1].size() == size_t(256 * 128 * 4));
  CHECK(!panorama::decode(testJpeg(300, 300), 8192, img, err) && !err.empty());
  CHECK(!panorama::decode("GIF89a", 8192, img, err) && !panorama::decode("", 8192, img, err));
  CHECK(panorama::decode(jpeg, 256, img, err) && img.width == 256 && img.height == 128);  // scaled down
  CHECK(panorama::downscaleFor(16384, 8192) == 2 && panorama::downscaleFor(8192, 8192) == 1);
  CHECK(panorama::downscaleFor(100000, 8192) == 0);

  // A thumbnail for a folder without one.
  std::string thumb = root + "/thumbs/attic.jpg";
  CHECK(makeEnvironmentThumb(list[2].panorama, thumb));
  std::string tb = readFile(thumb);
  tjhandle h = tjInitDecompress();
  int tw = 0, th = 0, sub = 0, cs = 0;
  CHECK(tjDecompressHeader3(h, reinterpret_cast<const unsigned char*>(tb.data()), (unsigned long)tb.size(), &tw, &th,
                            &sub, &cs) == 0 &&
        tw == 384 && th == 192);
  tjDestroy(h);
  CHECK(!makeEnvironmentThumb(user + "/junk/panorama.jpg", root + "/thumbs/junk.jpg"));
  fs::remove_all(root);
}

// Every accent carries readable text and has its own shades.
static void testAccents() {
  CHECK(ui::accentOptions().size() >= 8 && ui::accentOptions().size() <= 10);
  CHECK(std::any_of(ui::accentOptions().begin(), ui::accentOptions().end(),
                    [](const ui::AccentOption& o) { return std::string(o.id) == ui::kDefaultAccent; }));
  Color bg = Color::hex(0x0D0F13FF);
  for (auto& o : ui::accentOptions()) {
    ui::Theme t;
    ui::deriveAccent(t, Color::hex(o.rgba));
    CHECK(ui::contrast(t.accent, t.textOnAccent) >= 4.5f);
    CHECK(ui::contrast(t.accentPressed, t.textOnAccent) >= 4.5f);
    CHECK(ui::contrast(t.accent, bg) >= 4.5f);  // accent text on the page
    CHECK(ui::contrast(t.accentDim, bg) < ui::contrast(t.accent, bg));
    // Not a pure primary: no channel pinned at 0 or 255 with the others far off.
    float hi = std::max({t.accent.r, t.accent.g, t.accent.b}), lo = std::min({t.accent.r, t.accent.g, t.accent.b});
    CHECK(hi - lo < 0.75f);
  }
  ui::setAccent("lagoon");
  CHECK(ui::accentId() == "lagoon");
  CHECK(near(ui::theme().accent.g, ((0x4FC7B6FF >> 16) & 255) / 255.f));
  ui::setAccent("no-such-accent");
  CHECK(ui::accentId() == ui::kDefaultAccent);
}

// Body text stays readable on the page and panels, and headings keep
// their size or grow.
static void testStyles() {
  const ui::Theme& th = ui::theme();
  Color page = th.page, panel = th.panel;
  page.a = panel.a = 1;
  CHECK(ui::contrast(th.text, page) >= 7);
  CHECK(ui::contrast(th.text, panel) >= 7);
  CHECK(ui::contrast(th.textDim, panel) >= 4.5f);
  CHECK(ui::typeFor(ui::TextRole::Section, ui::type::kSection, FontWeight::SemiBold, th.text).px >= ui::type::kPageSmall);
  CHECK(ui::typeFor(ui::TextRole::Title, 52, FontWeight::SemiBold, th.text).px >= 52);
  CHECK(ui::typeFor(ui::TextRole::GroupHeading, 24, FontWeight::SemiBold, th.text).px >= ui::type::kPageSmall);
  ShapedText t;
  t.glyphs = {{1, 0, 0, 0}, {2, 10, 0, 1}, {3, 20, 0, 2}};
  t.width = 30;
  ui::applyTracking(t, 2);
  CHECK(near(t.glyphs[2].x, 24) && near(t.width, 34));
  CHECK(ui::upperAscii("Next up é") == "NEXT UP é");
}

// ---------------------------------------------------------------- YouTube

static std::string fixture(const char* name) {
  return readFile(std::string(MANATEE_TEST_DATA) + "/innertube/" + name);
}

#if MANATEE_YOUTUBE
// InnerTube answers, trimmed from real ones (December 2026): search with a
// channel card and a shorts shelf, a video page, a channel's videos with
// its sorts, and continuations.
static void testInnertube() {
  using namespace media;
  YtFeed feed;
  CHECK(innertube::parseSearch(fixture("search.json"), feed));
  CHECK(feed.items.size() == 3 && feed.more == "SEARCH_MORE");  // the shorts shelf is left out
  if (feed.items.size() == 3) {
    const Item& ch = feed.items[0];
    CHECK(ch.kind == ItemKind::Channel && ch.id == "ytc:UCHnyfMqiRRG1u-2MsSQLbXA" && ch.name == "Veritasium");
    CHECK(ch.views == "21.5M subscribers" && ch.published == "557 videos" && ch.tagline == "@veritasium");
    CHECK(ch.primary.valid() && ch.primary.tag.rfind("https://yt3.", 0) == 0);  // "//yt3..." made absolute
    const Item& v = feed.items[1];
    CHECK(v.id == "yt:vS0TuIPoeBs" && v.kind == ItemKind::Video && isPlayable(v));
    CHECK(v.name == "The Stickiest *Non-Sticky* Substance" && v.runtime == 799);
    CHECK(v.channel == "Veritasium" && v.channelId == "UCHnyfMqiRRG1u-2MsSQLbXA" && v.channelThumb.valid());
    CHECK(v.views == "7.9M views" && v.published == "3 years ago");
    CHECK(v.thumb.itemId == "web" && v.thumb.tag.find("i.ytimg.com/vi/vS0TuIPoeBs/") != std::string::npos);
    CHECK(v.webUrl == "https://www.youtube.com/watch?v=vS0TuIPoeBs");
  }
  CHECK(innertube::visitorData(fixture("search.json")) == "CgtWSVNJVE9SX0lE");
  CHECK(!innertube::parseSearch("not json", feed) && !innertube::parseSearch("{}", feed));

  YtVideoPage page;
  CHECK(innertube::parseNext(fixture("next.json"), page));
  CHECK(page.video.id == "yt:jNQXAC9IVRw" && page.video.name == "Me at the zoo");
  CHECK(page.video.views == "450,435,682 views" && page.video.published == "Apr 23, 2005");
  CHECK(!page.video.overview.empty() && page.video.thumb.valid());
  CHECK(page.channel.id == "ytc:UC4QobU6STFB0P71PMvOGN5A" && page.channel.name == "jawed");
  CHECK(page.channel.views == "6.75M subscribers" && page.channel.primary.valid());
  CHECK(page.video.channel == "jawed" && page.video.channelThumb.valid());
  CHECK(page.related.size() == 2 && page.more == "RELATED_MORE");
  if (page.related.size() == 2) {
    const Item& r = page.related[0];
    CHECK(r.id == "yt:crH2pS_CZto" && r.runtime == 1162 && r.channel == "ScreenPuff");
    CHECK(r.channelId == "UC6qAABOkwaI1ImYY6oDbi-A" && r.views == "15M views" && r.published == "3mo ago");
  }

  YtChannelPage chan;
  CHECK(innertube::parseChannel(fixture("channel.json"), chan));
  CHECK(chan.channel.id == "ytc:UCBJycsmduvYEL83R_U4JriQ" && chan.channel.name == "Marques Brownlee");
  CHECK(chan.channel.tagline == "@mkbhd" && chan.channel.views == "21.5M subscribers");
  CHECK(chan.channel.published == "1.8K videos" && chan.channel.overview == "Tech reviews.");
  CHECK(chan.channel.backdrop.valid() && chan.channel.primary.valid());
  CHECK(chan.sorts.size() == 3 && chan.more == "CHANNEL_MORE" && chan.videos.size() == 2);
  if (chan.sorts.size() == 3) {
    CHECK(chan.sorts[0].label == "Latest" && chan.sorts[0].selected && chan.sorts[0].token == "SORT_LATEST");
    CHECK(chan.sorts[1].label == "Popular" && !chan.sorts[1].selected && chan.sorts[1].token == "SORT_POPULAR");
  }
  if (!chan.videos.empty()) {
    const Item& v = chan.videos[0];
    CHECK(v.id == "yt:m4sSThxGQL4" && v.runtime == 917 && v.views == "563K views" && v.published == "3 hours ago");
    CHECK(v.channel == "Marques Brownlee" && v.channelId == "UCBJycsmduvYEL83R_U4JriQ");  // from the page
  }

  YtFeed more;
  CHECK(innertube::parseMore(fixture("channel_sorted.json"), more));
  CHECK(more.items.size() == 1 && more.more == "NEXT_MORE");
  CHECK(!more.items.empty() && more.items[0].id == "yt:Oy8zSYKkczI" && more.items[0].runtime == 1429);
  CHECK(innertube::parseMore(fixture("related_more.json"), more));
  CHECK(more.items.size() == 1 && !more.items.empty() && more.items[0].channel == "hxsain");

  // Kept in the store and read back.
  YtChannelPage back;
  CHECK(deserialize(serialize(chan), back) && back.channel.name == chan.channel.name &&
        back.videos.size() == chan.videos.size() && back.sorts.size() == 3 && back.more == "CHANNEL_MORE");
  YtVideoPage pageBack;
  CHECK(deserialize(serialize(page), pageBack) && pageBack.related.size() == 2 && pageBack.video.views == page.video.views);

  // Requests: the client in one place, the visitor id when known.
  nlohmann::json b = nlohmann::json::parse(innertube::searchBody("me at the zoo", "VIS"));
  CHECK(b["query"] == "me at the zoo" && b["context"]["client"]["clientName"] == innertube::kWebClient.name);
  CHECK(b["context"]["client"]["clientVersion"] == innertube::kWebClient.version);
  CHECK(b["context"]["client"]["visitorData"] == "VIS");
  CHECK(nlohmann::json::parse(innertube::browseBody("UC1", innertube::kVideosTab, ""))["params"] == innertube::kVideosTab);
  CHECK(nlohmann::json::parse(innertube::continuationBody("TOK", ""))["continuation"] == "TOK");
  auto h = innertube::headers("VIS");
  CHECK(std::find(h.begin(), h.end(), "X-Goog-Visitor-Id: VIS") != h.end());
  CHECK(std::find(h.begin(), h.end(), "X-YouTube-Client-Name: 1") != h.end());
  CHECK(innertube::endpointUrl("next") == "https://www.youtube.com/youtubei/v1/next?prettyPrint=false");

  CHECK(innertube::parseClock("0:19") == 19 && innertube::parseClock("1:02:03") == 3723);
  CHECK(innertube::parseClock("LIVE") == 0 && innertube::parseClock("12") == 0 && innertube::parseClock("") == 0);
  CHECK(innertube::viewsText(1234567) == "1.2M views" && innertube::viewsText(15000) == "15K views");
  CHECK(innertube::viewsText(999) == "999 views" && innertube::viewsText(1) == "1 view");
  CHECK(innertube::viewsText(1.05e9) == "1B views" && innertube::viewsText(0).empty());
  CHECK(innertube::dateText("20050423") == "Apr 23, 2005" && innertube::dateText("2005").empty());

  // Ids and stream lifetimes.
  CHECK(youtubeIdOf("yt:abc") == "abc" && youtubeIdOf("web:x:1").empty());
  CHECK(isYoutubeChannelId("ytc:UC1") && !isWebId("ytc:UC1") && youtubeChannelItemId("UC1") == "ytc:UC1");
  CHECK(streamExpiry("https://rr1.googlevideo.com/videoplayback?expire=1796600000&ei=x", 5) == 1796600000);
  CHECK(streamExpiry("https://m.googlevideo.com/videoplayback/expire/1796600001/ei/x", 5) == 1796600001);
  CHECK(streamExpiry("https://cdn.example/v.mp4?noexpire=1796600000", 100) == 100 + 6 * 3600);
}
#endif

#if MANATEE_YOUTUBE
// Comments: where they start in a video's answer, a page of threads with
// its entities, a page of replies, the older commentRenderer shape, and
// the stored copy.
static void testComments() {
  using namespace media;
  YtVideoPage page;
  CHECK(innertube::parseNext(fixture("next.json"), page));
  CHECK(page.comments.token == "COMMENTS_TOP" && page.comments.count == "10M" && page.comments.message.empty());
  CHECK(page.comments.sorts.size() == 2);
  if (page.comments.sorts.size() == 2) {
    CHECK(page.comments.sorts[0].label == "Top" && page.comments.sorts[0].selected);
    CHECK(page.comments.sorts[1].label == "Newest" && page.comments.sorts[1].token == "COMMENTS_NEWEST");
  }
  CHECK(page.related.size() == 2 && page.more == "RELATED_MORE");  // the comments token is not taken for related
  YtVideoPage off;
  CHECK(innertube::parseNext(fixture("comments_off.json"), off));
  CHECK(off.comments.token.empty() && off.comments.message == "Comments are turned off.");

  YtComments c;
  CHECK(innertube::parseComments(fixture("comments.json"), c));
  CHECK(c.items.size() == 4 && c.more == "COMMENTS_MORE");
  if (c.items.size() == 4) {
    const YtComment& a = c.items[0];
    CHECK(a.id == "UgzuC3zzpRZkjc5Qzsd4AaABAg" && a.author == "@SanDiegoZoo" && a.verified && !a.byCreator);
    CHECK(a.authorId == "UCC5NfQ6Mf0dq_eEwv4P_hWA" && a.avatar.valid() && a.avatar.tag.rfind("https://yt3.", 0) == 0);
    CHECK(a.published == "6 years ago" && a.likes == "4.8M" && a.replies == "985" && a.repliesToken == "REPLIES_1");
    CHECK(a.pinned == "Pinned by @jawed" && a.heart == "@jawed");
    CHECK(a.text.find("first ever YouTube video") != std::string::npos);
    CHECK(c.items[1].text.find('\n') != std::string::npos && c.items[1].heart.empty() && c.items[1].pinned.empty());
    CHECK(c.items[2].author == "@jawed" && c.items[2].byCreator);
    CHECK(c.items[3].replies.empty() && c.items[3].repliesToken.empty() && c.items[3].likes == "7");
  }
  YtComments r;
  CHECK(innertube::parseComments(fixture("replies.json"), r));
  CHECK(r.items.size() == 2 && r.more == "REPLIES_MORE");
  if (r.items.size() == 2) {
    CHECK(r.items[0].author == "@TheGreekPianist" && r.items[0].published == "6 years ago (edited)");
    CHECK(r.items[1].text == "Very cool!" && r.items[1].likes == "71K" && r.items[1].repliesToken.empty());
  }
  // Older answers: the comment in one commentRenderer.
  std::string old = R"({"responseContext":{},"onResponseReceivedEndpoints":[{"appendContinuationItemsAction":{"continuationItems":[
    {"commentThreadRenderer":{"comment":{"commentRenderer":{"commentId":"Ug1","authorText":{"simpleText":"@old"},
      "authorThumbnail":{"thumbnails":[{"url":"https://yt3.ggpht.com/a=s88","width":88}]},
      "authorEndpoint":{"browseEndpoint":{"browseId":"UCold"}},"contentText":{"runs":[{"text":"line one\n"},{"text":"line two"}]},
      "publishedTimeText":{"runs":[{"text":"2 years ago"}]},"voteCount":{"simpleText":"12"},"replyCount":3,
      "authorIsChannelOwner":true,"pinnedCommentBadge":{"pinnedCommentBadgeRenderer":{"label":{"runs":[{"text":"Pinned by @old"}]}}},
      "actionButtons":{"commentActionButtonsRenderer":{"creatorHeart":{"creatorHeartRenderer":{"isHearted":true}}}}}},
      "replies":{"commentRepliesRenderer":{"contents":[{"continuationItemRenderer":{"continuationEndpoint":{"continuationCommand":{"token":"OLD_REPLIES"}}}}]}}}},
    {"continuationItemRenderer":{"continuationEndpoint":{"continuationCommand":{"token":"OLD_MORE"}}}}]}}]})";
  YtComments o;
  CHECK(innertube::parseComments(old, o) && o.items.size() == 1 && o.more == "OLD_MORE");
  if (o.items.size() == 1) {
    const YtComment& x = o.items[0];
    CHECK(x.author == "@old" && x.authorId == "UCold" && x.text == "line one\nline two" && x.likes == "12");
    CHECK(x.replies == "3" && x.repliesToken == "OLD_REPLIES" && x.byCreator && x.pinned == "Pinned by @old");
    CHECK(!x.heart.empty() && x.avatar.valid() && x.published == "2 years ago");
  }
  CHECK(!innertube::parseComments("nope", o) && !innertube::parseComments("{}", o));

  // Stored: a page of comments, and where a video's comments start.
  c.saved = true;
  c.items[0].avatarFile = "comments/0.img";
  YtComments back;
  CHECK(deserialize(serialize(c), back) && back.items.size() == 4 && back.saved && back.more == "COMMENTS_MORE");
  CHECK(!back.items.empty() && back.items[0].avatarFile == "comments/0.img" && back.items[0].heart == "@jawed" &&
        back.items[0].avatar.tag == c.items[0].avatar.tag && back.items[0].verified);
  YtVideoPage pageBack;
  CHECK(deserialize(serialize(page), pageBack) && pageBack.comments.token == "COMMENTS_TOP" &&
        pageBack.comments.sorts.size() == 2 && pageBack.comments.count == "10M");
}
#endif

#if MANATEE_YOUTUBE
// yt-dlp's format list to the sizes offered, and the height a download
// row asks for.
static void testVideoQualities() {
  using namespace media;
  std::string info = R"({"id":"q","extractor_key":"Youtube","title":"Q","duration":100,
    "requested_formats":[{"format_id":"137","vcodec":"avc1","acodec":"none","url":"https://v","ext":"mp4"},
                         {"format_id":"140","vcodec":"none","acodec":"mp4a.40.2","url":"https://a","ext":"m4a"}],
    "formats":[
      {"format_id":"140","vcodec":"none","acodec":"mp4a.40.2","abr":128,"protocol":"https","filesize":100000},
      {"format_id":"251","vcodec":"none","acodec":"opus","abr":160,"protocol":"https","filesize":120000},
      {"format_id":"137","vcodec":"avc1.640028","acodec":"none","height":1080,"protocol":"https","filesize":1000000},
      {"format_id":"248","vcodec":"vp9","acodec":"none","height":1080,"protocol":"https","filesize":900000},
      {"format_id":"136","vcodec":"avc1.4d401f","acodec":"none","height":720,"protocol":"https","filesize":500000},
      {"format_id":"135","vcodec":"avc1.4d401e","acodec":"none","height":480,"protocol":"https","tbr":1000},
      {"format_id":"hls","vcodec":"avc1","acodec":"mp4a","height":360,"protocol":"m3u8_native","tbr":700}]})";
  WebVideo v;
  CHECK(ytdlp::parseInfo(info, v));
  CHECK(v.qualities.size() == 3);
  if (v.qualities.size() == 3) {
    CHECK(v.qualities[0].height == 1080 && v.qualities[0].bytes == 1100000);
    CHECK(v.qualities[1].height == 720 && v.qualities[1].bytes == 600000);
    CHECK(v.qualities[2].height == 480 && v.qualities[2].bytes == 12500000 + 100000);  // from the bitrate
  }
  CHECK(v.size == 0);  // the chosen formats carry no size
  // The chosen formats' sizes summed: filesize, filesize_approx, else the
  // bitrate over the length.
  std::string sized = R"({"id":"s","extractor_key":"Youtube","title":"S","duration":100,
    "requested_formats":[{"format_id":"137","vcodec":"avc1","acodec":"none","url":"https://v","ext":"mp4","filesize_approx":800000},
                         {"format_id":"140","vcodec":"none","acodec":"mp4a.40.2","url":"https://a","ext":"m4a","tbr":128}]})";
  WebVideo s;
  CHECK(ytdlp::parseInfo(sized, s) && s.size == 800000 + 1600000);
  CHECK(!s.item.sources.empty() && s.item.sources[0].size == s.size);
  // One count across the picture and the sound file.
  CHECK(ytdlp::overallTotal(1000, 0, 100, 900, false) == 1000);
  CHECK(ytdlp::overallTotal(1000, 900, 50, 100, true) == 1000);
  CHECK(ytdlp::overallTotal(1000, 900, 300, 300, true) == 1200);  // more came than expected
  CHECK(ytdlp::overallTotal(0, 0, 100, 900, false) == 0);         // unknown until the last file
  CHECK(ytdlp::overallTotal(0, 900, 50, 100, true) == 1000);
  CHECK(ytdlp::rowHeight("ytdlp:720", 1080) == 720 && ytdlp::rowHeight("ytdlp", 1080) == 1080);
  CHECK(ytdlp::rowHeight("direct", 480) == 480);
}
#endif

// Stands in for yt-dlp: writes a small file after a short wait and notes
// how many ran at once and when each started and ended.
class FakeWebSource : public media::WebSource {
 public:
  std::mutex mu;
  int running = 0, most = 0;
  std::vector<std::pair<double, double>> spans;  // start, end (steady seconds)
  std::vector<std::string> sources;
  static double now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
  }
  Result fetch(Job& job, std::string& error) override {
    double t0 = now();
    {
      std::lock_guard<std::mutex> lock(mu);
      most = std::max(most, ++running);
      sources.push_back(job.row->source);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    std::ofstream(job.dir + "/media.mp4") << "video";
    job.row->file = "media.mp4";
    job.row->total = 5;
    std::lock_guard<std::mutex> lock(mu);
    --running;
    spans.push_back({t0, now()});
    return Result::Done;
  }
};

#if MANATEE_YOUTUBE
// YouTube downloads run one at a time with a pause between them; library
// rules (two at once) do not apply to them.
static void testYoutubeQueue() {
  using namespace media;
  std::string dir = tempDir("manatee-test-ytqueue");
  CacheStore store;
  CHECK(store.open(dir + "/meta.db"));
  FakeVolumes src;
  VolumeList vols(&src, dir + "/internal");
  MainQueue main;
  FakeTransport t;
  FakeWebSource web;
  std::vector<Item> items;
  for (const char* id : {"aaaaaaaaaaa", "bbbbbbbbbbb", "ccccccccccc"}) {
    Item it;
    it.id = std::string("yt:") + id;
    it.kind = ItemKind::Video;
    it.webUrl = youtubeWatchUrl(id);
    it.name = id;
    items.push_back(it);
  }
  {
    DownloadManager dm(&store, &t, &main, &vols, dir + "/art", "k", 2);
    dm.ytdlpGap = 0.25;
    dm.setWebSource(&web);
    dm.setWebAllowed(true);
    dm.add(items[0], 720);
    dm.add(items[1]);
    dm.add(items[2]);
    for (int i = 0; i < 1500; ++i) {
      bool all = true;
      for (auto& it : items) all &= dm.info(it).state == DownloadState::Done;
      if (all) break;
      main.drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    for (auto& it : items) CHECK(dm.info(it).state == DownloadState::Done);
    dm.setWebSource(nullptr);
  }
  CHECK(web.most == 1 && web.spans.size() == 3);
  for (size_t i = 1; i < web.spans.size(); ++i) CHECK(web.spans[i].first - web.spans[i - 1].second >= 0.24);
  CHECK(web.sources.size() == 3 && web.sources[0] == "ytdlp:720" && web.sources[1] == "ytdlp");
  store.close();
  std::filesystem::remove_all(dir);
}
#endif

// Stands in for yt-dlp and holds the download open until released: with
// `total` it reports the size at once, as YtdlpSource does after its
// resolve; without, only bytes.
class HeldWebSource : public media::WebSource {
 public:
  int64_t total = 0;
  std::atomic<bool> started{false}, release{false};
  Result fetch(Job& job, std::string&) override {
    if (total > 0) job.row->total = total;
    if (job.progress) job.progress(300, total, 0);
    started = true;
    for (int i = 0; i < 2000 && !release; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::ofstream(job.dir + "/media.mp4") << "video";
    job.row->file = "media.mp4";
    job.row->total = 5;
    return Result::Done;
  }
};

// A yt-dlp download shows its size while it runs (the views read the
// manager's copy, not the worker's), and an unknown size reads as no
// progress rather than done.
static void testWebDownloadSize() {
  using namespace media;
  std::string dir = tempDir("manatee-test-websize");
  CacheStore store;
  CHECK(store.open(dir + "/meta.db"));
  FakeVolumes src;
  VolumeList vols(&src, dir + "/internal");
  MainQueue main;
  FakeTransport t;
  for (int64_t total : {int64_t(9090245), int64_t(0)}) {
    HeldWebSource web;
    web.total = total;
    Item it;
    it.id = total > 0 ? "web:site:a" : "web:site:b";
    it.kind = ItemKind::Video;
    it.webUrl = "https://video.example/" + it.id.substr(9);
    DownloadManager dm(&store, &t, &main, &vols, dir + "/art", "k", 2);
    dm.setWebSource(&web);
    dm.setWebAllowed(true);
    dm.add(it, 720);
    for (int i = 0; i < 2000 && !web.started; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::vector<DownloadEntry> e = dm.entries();
    auto row = std::find_if(e.begin(), e.end(), [&](const DownloadEntry& x) { return x.item.id == it.id; });
    CHECK(web.started && row != e.end());
    if (row != e.end()) CHECK(row->done == 300 && row->total == total);
    DownloadInfo info = dm.info(it);
    CHECK(info.state == DownloadState::Downloading);
    CHECK(total > 0 ? std::fabs(info.progress - 300.f / float(total)) < 1e-4f : info.progress == 0.f);
    web.release = true;
    for (int i = 0; i < 2000 && dm.info(it).state != DownloadState::Done; ++i) {
      main.drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(dm.info(it).state == DownloadState::Done);
    dm.setWebSource(nullptr);
  }
  store.close();
  std::filesystem::remove_all(dir);
}

// Answers InnerTube requests from the fixtures and counts them.
class FakeYoutube : public net::Transport {
 public:
  std::atomic<int> calls{0};
  std::string lastUrl, lastBody;
  std::mutex mu;
  net::Response send(const net::Request& r) override {
    ++calls;
    {
      std::lock_guard<std::mutex> lock(mu);
      lastUrl = r.url;
      lastBody = r.body;
    }
    net::Response res;
    res.status = 200;
    if (r.url.find("/search") != std::string::npos) res.body = fixture("search.json");
    else if (r.url.find("/next") != std::string::npos)
      res.body = fixture(r.body.find("\"continuation\"") != std::string::npos ? "comments.json" : "next.json");
    else if (r.url.rfind("https://yt3.ggpht.com/", 0) == 0) res.body = "avatar";
    else if (r.url.find("/browse") != std::string::npos) res.body = fixture("channel.json");
    else res.status = 404;
    return res;
  }
};

#if MANATEE_YOUTUBE
// The YouTube pages' data: store first then InnerTube online; offline only
// downloads, grouped by channel, and no request at all.
static void testYoutubeRepository() {
  using namespace media;
  CacheStore store;
  CHECK(store.open(":memory:"));
  MainQueue main;
  FakeYoutube t;
  auto entry = [](const char* id, const char* name, const char* channel, int64_t added) {
    DownloadEntry e;
    e.item.id = std::string("yt:") + id;
    e.item.kind = ItemKind::Video;
    e.item.name = name;
    e.item.channel = channel;
    e.item.channelId = std::string("UC") + channel;
    e.item.runtime = 100;
    e.state = DownloadState::Done;
    e.added = added;
    return e;
  };
  std::vector<DownloadEntry> downloads = {entry("a", "Zoo trip", "jawed", 10), entry("b", "Magnets", "Veritasium", 30),
                                          entry("c", "Zoo again", "jawed", 20)};
  DownloadEntry queued = entry("d", "Not yet", "jawed", 40);
  queued.state = DownloadState::Queued;
  downloads.push_back(queued);
  bool online = false;
  YoutubeRepository::Hooks hooks;
  hooks.downloads = [&] { return downloads; };
  hooks.offlineByChoice = [&] { return !online; };
  hooks.route = [] { return true; };
  YoutubeRepository yt(&store, &t, &main, true, hooks);
  auto drain = [&](const std::function<bool()>& done) {
    for (int i = 0; i < 2000 && !done(); ++i) {
      main.drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };

  // Offline.
  CHECK(!yt.online());
  std::vector<Row> rows;
  bool got = false;
  yt.home([&](const Result<std::vector<Row>>& r) {
    rows = r.value;
    got = true;
  });
  drain([&] { return got; });
  CHECK(rows.size() == 3);  // Recently added, Veritasium, jawed
  if (rows.size() == 3) {
    CHECK(rows[0].id == "added" && rows[0].items.size() == 3 && rows[0].items[0].id == "yt:b");
    CHECK(rows[1].title == "Veritasium" && rows[2].title == "jawed" && rows[2].items.size() == 2);
    CHECK(!rows[2].items.empty() && rows[2].items[0].id == "yt:c");  // newest first
  }
  YtFeed found;
  got = false;
  yt.search("zoo", [&](const Result<YtFeed>& r) {
    found = r.value;
    got = r.final;
  });
  drain([&] { return got; });
  CHECK(found.items.size() == 2);
  YtVideoPage page;
  got = false;
  yt.video("a", [&](const Result<YtVideoPage>& r) {
    page = r.value;
    got = r.final && r.ok;
  });
  drain([&] { return got; });
  CHECK(got && page.video.name == "Zoo trip" && page.related.size() == 1 && page.channel.name == "jawed");
  CHECK(t.calls == 0);

  // Online: InnerTube, then the stored answer first next time.
  online = true;
  CHECK(yt.online());
  int answers = 0;
  bool cachedFirst = false;
  yt.search("veritasium", [&](const Result<YtFeed>& r) {
    found = r.value;
    ++answers;
  });
  drain([&] { return answers >= 1; });
  CHECK(answers == 1 && found.items.size() == 3 && t.calls == 1);
  {
    std::lock_guard<std::mutex> lock(t.mu);
    CHECK(t.lastUrl.find("/youtubei/v1/search") != std::string::npos &&
          t.lastBody.find("\"query\":\"veritasium\"") != std::string::npos);
  }
  answers = 0;
  yt.search("Veritasium", [&](const Result<YtFeed>& r) {
    if (answers++ == 0) cachedFirst = r.cached && !r.final && r.value.items.size() == 3;
  });
  drain([&] { return answers >= 2; });
  CHECK(cachedFirst && t.calls == 2);
  // The visitor id from the first answer goes with later requests.
  {
    std::lock_guard<std::mutex> lock(t.mu);
    CHECK(t.lastBody.find("CgtWSVNJVE9SX0lE") != std::string::npos);
  }
  YtChannelPage chan;
  got = false;
  yt.channel("UCBJycsmduvYEL83R_U4JriQ", [&](const Result<YtChannelPage>& r) {
    chan = r.value;
    got = r.final;
  });
  drain([&] { return got; });
  CHECK(chan.channel.name == "Marques Brownlee" && chan.sorts.size() == 3);
  // Played and opened here: the tab's rows.
  yt.remember(page.video);
  yt.rememberChannel(chan.channel);
  drain([&] { return !yt.busy(); });
  got = false;
  yt.home([&](const Result<std::vector<Row>>& r) {
    rows = r.value;
    got = true;
  });
  drain([&] { return got; });
  std::vector<std::string> ids;
  for (auto& r : rows) ids.push_back(r.id);
  CHECK((ids == std::vector<std::string>{"downloaded", "watched", "channels"}));
  CHECK(yt.used());

  // Comments: a page by its token (one request), or the first page asked
  // by video (the video's answer, then the page).
  YtComments got2;
  int before = t.calls;
  bool done = false;
  yt.comments("jNQXAC9IVRw", "COMMENTS_TOP", true, [&](const Result<YtComments>& r) {
    got2 = r.value;
    done = r.ok;
  });
  drain([&] { return done; });
  CHECK(done && got2.items.size() == 4 && !got2.saved && t.calls == before + 1);
  done = false;
  yt.comments("jNQXAC9IVRw", "", true, [&](const Result<YtComments>& r) {
    got2 = r.value;
    done = r.ok;
  });
  drain([&] { return done; });
  CHECK(done && got2.items.size() == 4 && got2.sorts.size() == 2 && got2.count == "10M" && t.calls == before + 3);
}
#endif

#if MANATEE_YOUTUBE
// The first page of comments kept with a download, with its pictures,
// and read back offline with no request.
static void testSavedComments() {
  using namespace media;
  std::string dir = tempDir("manatee-test-comments");
  CacheStore store;
  CHECK(store.open(":memory:"));
  MainQueue main;
  FakeYoutube t;
  bool online = true;
  YoutubeRepository::Hooks hooks;
  hooks.offlineByChoice = [&] { return !online; };
  hooks.route = [] { return true; };
  hooks.downloadDir = [&](const std::string& id) { return id == "yt:jNQXAC9IVRw" ? dir : std::string(); };
  YoutubeRepository yt(&store, &t, &main, true, hooks);
  CHECK(yt.online() && !yt.hasSavedComments("jNQXAC9IVRw"));
  auto cancel = std::make_shared<std::atomic<bool>>(false);
  CHECK(yt.saveComments("jNQXAC9IVRw", dir, cancel));
  CHECK(t.calls == 2 + 4);  // the video, the page, four pictures
  CHECK(yt.hasSavedComments("jNQXAC9IVRw"));
  CHECK(yt.saveComments("jNQXAC9IVRw", dir, cancel) && t.calls == 6);  // already there
  online = false;
  CHECK(!yt.online());
  YtComments c;
  bool done = false;
  std::string error;
  yt.comments("jNQXAC9IVRw", "", true, [&](const Result<YtComments>& r) {
    c = r.value;
    done = r.ok;
  });
  for (int i = 0; i < 2000 && !done; ++i) {
    main.drain();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(done && c.saved && c.items.size() == 4 && c.more.empty() && t.calls == 6);
  if (!c.items.empty()) {
    CHECK(c.items[0].avatarFile == dir + "/comments/0.img" && c.items[0].repliesToken.empty());
    CHECK(c.items[0].replies == "985");  // the count stays, the thread needs YouTube
  }
  // A video without saved comments, offline.
  done = false;
  yt.comments("aaaaaaaaaaa", "", true, [&](const Result<YtComments>& r) {
    error = r.error;
    done = !r.ok;
  });
  for (int i = 0; i < 2000 && !done; ++i) {
    main.drain();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(done && !error.empty());
  std::filesystem::remove_all(dir);
}
#endif


// A process that holds the queue lock like a download service: it writes
// its id, tells the parent, then waits for SIGTERM (or, `stubborn`,
// ignores it). Raw system calls only: the parent has threads.
static pid_t lockHolder(const std::string& path, bool stubborn) {
  int ready[2];
  if (::pipe(ready) != 0) return -1;
  pid_t pid = ::fork();
  if (pid != 0) {
    ::close(ready[1]);
    char c;
    [[maybe_unused]] ssize_t n = ::read(ready[0], &c, 1);
    ::close(ready[0]);
    return pid;
  }
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGTERM);
  sigprocmask(SIG_BLOCK, &set, nullptr);
  int fd = ::open(path.c_str(), O_RDWR | O_CREAT, 0644);
  if (fd < 0 || ::flock(fd, LOCK_EX | LOCK_NB) != 0) ::_exit(3);
  char buf[16];
  int len = 0;
  for (int v = ::getpid(); v; v /= 10) buf[len++] = char('0' + v % 10);
  for (int i = 0; i < len / 2; ++i) std::swap(buf[i], buf[len - 1 - i]);
  buf[len++] = '\n';
  [[maybe_unused]] int r = ::ftruncate(fd, 0);
  [[maybe_unused]] ssize_t w = ::write(fd, buf, size_t(len));
  [[maybe_unused]] ssize_t w2 = ::write(ready[1], "x", 1);
  if (stubborn) {
    while (true) ::pause();
  }
  int sig = 0;
  sigwait(&set, &sig);
  ::_exit(0);
}

static void testBackground() {
  namespace bg = media::background;
  namespace fs = std::filesystem;
  using media::DownloadState;
  std::string dir = (fs::temp_directory_path() / "manatee-test-bg").string();
  fs::remove_all(dir);
  fs::create_directories(dir);

  // Settings: on by default, the charger off; both round trip.
  {
    Config c;
    bg::Settings s = bg::loadSettings(c);
    CHECK(s.enabled && !s.charger);
    s.enabled = false;
    s.charger = true;
    bg::saveSettings(c, s);
    CHECK(c.save(dir + "/settings.conf"));
    Config d;
    CHECK(d.load(dir + "/settings.conf"));
    bg::Settings t = bg::loadSettings(d);
    CHECK(!t.enabled && t.charger);
  }

  // Folders and the store as the app picks them.
  {
    bg::Dirs d = bg::dirsFor(dir + "/cfg", "");
    CHECK(d.config == dir + "/cfg" && d.cache == dir + "/cfg/cache" && d.data == dir + "/cfg/data" &&
          d.logs == dir + "/cfg/logs");
    CHECK(bg::dirsFor(dir + "/cfg", dir + "/c").cache == dir + "/c");
    fs::create_directories(d.config);
    CHECK(bg::storeDir(d, "") == d.cache + "/local");
    Config c;
    c.set("library.key", "abc");
    c.save(d.config + "/settings.conf");
    CHECK(bg::storeDir(d, "") == d.cache + "/abc");
    // Queued and downloading rows count; paused, failed and done do not.
    fs::create_directories(d.cache + "/abc");
    CHECK(bg::pendingInStore(d.cache + "/abc") == 0);
    {
      media::CacheStore store;
      CHECK(store.open(d.cache + "/abc/meta.db"));
      DownloadState states[] = {DownloadState::Queued, DownloadState::Downloading, DownloadState::Paused,
                                DownloadState::Failed, DownloadState::Done};
      int i = 0;
      for (DownloadState st : states) {
        media::DownloadRow r;
        r.itemId = "item" + std::to_string(i);
        r.order = ++i;
        r.state = st;
        r.item.id = r.itemId;
        media::offline_store::saveDownload(store, r);
      }
      store.close();
    }
    CHECK(bg::pendingInStore(d.cache + "/abc") == 2);
    std::vector<media::DownloadEntry> es(3);
    es[0].state = DownloadState::Queued;
    es[1].state = DownloadState::Done;
    es[2].state = DownloadState::Paused;
    CHECK(bg::pendingCount(es) == 1);
  }

  // Charger detection from a fake /sys/class/power_supply.
  {
    std::string ps = dir + "/power_supply";
    auto put = [&](const std::string& name, const std::string& file, const std::string& value) {
      fs::create_directories(ps + "/" + name);
      std::ofstream(ps + "/" + name + "/" + file) << value << "\n";
    };
    CHECK(!bg::onCharger(dir + "/missing"));
    fs::create_directories(ps);
    CHECK(!bg::onCharger(ps));
    put("BAT0", "type", "Battery");
    put("BAT0", "status", "Discharging");
    put("ADP1", "type", "Mains");
    put("ADP1", "online", "0");
    CHECK(!bg::onCharger(ps));
    // A controller charging on its own does not count.
    put("hid-ctrl-battery", "type", "Battery");
    put("hid-ctrl-battery", "scope", "Device");
    put("hid-ctrl-battery", "status", "Charging");
    CHECK(!bg::onCharger(ps));
    put("ADP1", "online", "1");
    CHECK(bg::onCharger(ps));
    put("ADP1", "online", "0");
    put("usb-c", "type", "USB");
    put("usb-c", "online", "1");
    CHECK(bg::onCharger(ps));
    put("usb-c", "online", "0");
    put("BAT0", "status", "Charging");
    CHECK(bg::onCharger(ps));
    put("BAT0", "status", "Full");
    CHECK(bg::onCharger(ps));
    put("BAT0", "status", "Discharging");
    CHECK(!bg::onCharger(ps));
  }

  // The lock: one holder at a time, the holder's id in the file, and a
  // file left behind by a crash is no lock.
  std::string lockPath = dir + "/data/downloads.lock";
  {
    bg::QueueLock a(lockPath), b(lockPath);
    CHECK(a.tryLock() && a.held());
    CHECK(!b.tryLock());
    CHECK(b.holderPid() == int(::getpid()));
    a.release();
    CHECK(b.tryLock());
    b.release();
    std::ofstream(lockPath) << "999999\n";
    bg::QueueLock c(lockPath);
    CHECK(c.tryLock());
  }
  CHECK(!bg::isServiceProcess(int(::getpid())));
  CHECK(!bg::isServiceProcess(0));

  // Hand over: the service stops on SIGTERM and the app gets the lock.
  {
    pid_t child = lockHolder(lockPath, false);
    CHECK(child > 0);
    bg::QueueLock app(lockPath);
    CHECK(!app.tryLock());
    CHECK(app.holderPid() == int(child));
    auto take = app.takeOver(3000, 1000, [child](int pid) { return pid == int(child); });
    CHECK(take == bg::QueueLock::Take::Taken);
    int status = 0;
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  }
  // A service that does not stop is killed.
  {
    pid_t child = lockHolder(lockPath, true);
    bg::QueueLock app(lockPath);
    auto take = app.takeOver(300, 2000, [child](int pid) { return pid == int(child); });
    CHECK(take == bg::QueueLock::Take::Taken);
    int status = 0;
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
  }
  // Another app holding it is left alone.
  {
    pid_t child = lockHolder(lockPath, false);
    bg::QueueLock app(lockPath);
    auto take = app.takeOver(300, 300, [](int) { return false; });
    CHECK(take == bg::QueueLock::Take::OtherApp);
    CHECK(!app.held());
    ::kill(child, SIGTERM);
    int status = 0;
    ::waitpid(child, &status, 0);
    // The service waits for the lock while the app closes.
    CHECK(app.waitFor(2000));
  }

  // The sleep inhibitor's helper lives until released.
  {
    std::string mark = dir + "/released";
    bg::SleepInhibitor inh;
    inh.command = {"/bin/sh", "-c", "cat >/dev/null; touch \"$0\"", mark};
    CHECK(inh.hold("test"));
    CHECK(inh.held());
    CHECK(!fs::exists(mark));
    inh.release();
    CHECK(!inh.held());
    CHECK(fs::exists(mark));
    bg::SleepInhibitor missing;
    missing.command = {"/nonexistent/systemd-inhibit"};
    CHECK(!missing.hold("test") && !missing.held());
  }

  std::string unit = bg::unitText("/home/u/manatee/app/manatee.sh");
  CHECK(unit.find("ExecStart=\"/home/u/manatee/app/manatee.sh\" --download-service\n") != std::string::npos);
  fs::remove_all(dir);
}

// The comments panel beside the screen, or over it when beside is too far
// out (scene/side_panel.h).
static void testSidePanel() {
  const Vec2 px{640, 1040};  // the comments panel
#if MANATEE_YOUTUBE
  CHECK(px.x == browse::yt::CommentsPanel::kWidth && px.y == browse::yt::CommentsPanel::kHeight);
#endif
  auto mppAt = [](float d) { return d * std::tan(radians(1.0f)) / 26.0f; };
  auto geom = [](float width, float dist, float aspect, float curve, Pose anchor = {}) {
    ScreenPlacement p;
    p.center = {0, 0, -dist};
    p.width = width;
    p.orientation = faceViewer(p.center, {});
    return ScreenGeometry::make(p, anchor, aspect, curve);
  };
  const Vec3 eye{0, 0, 0};

  // The default screen: beside, right of its edge with a gap, as tall as
  // the screen, at its height, turned toward the viewer.
  {
    ScreenGeometry g = geom(2.8f, 2.4f, 16.f / 9.f, 0);
    float mpp = mppAt(2.4f);
    SidePanelFit f = fitSidePanel(g, eye, px, mpp, false, -g.height * 0.5f);
    CHECK(!f.over);
    CHECK(f.besideAngle < kSideBesideLimit);
    Vec3 left = g.pose.inverseTransform(f.pose.transform({-f.width * 0.5f, 0, 0}));
    CHECK(near(left.x, 1.4f + kSideGapPx * mpp, 0.01f));
    CHECK(near(f.height, g.height, 0.01f));
    CHECK(near(f.pose.position.y, 0, 1e-3f));
    Vec3 n = f.pose.orientation.rotate({0, 0, 1});
    CHECK(near(n, normalize(eye - f.pose.position), 1e-3f));
    CHECK(near(f.metersPerPx * px.y, f.height, 1e-4f));
  }
  // Attached to the screen: the same place in the screen's own space
  // wherever the anchor puts it (recenter, follow, pinned glides).
  {
    Pose moved{{0.4f, -0.2f, 0.3f}, Quat::axisAngle({0, 1, 0}, radians(35))};
    ScreenGeometry a = geom(2.8f, 2.4f, 16.f / 9.f, 0), b = geom(2.8f, 2.4f, 16.f / 9.f, 0, moved);
    float mpp = mppAt(2.4f);
    SidePanelFit fa = fitSidePanel(a, eye, px, mpp, false, -a.height * 0.5f);
    SidePanelFit fb = fitSidePanel(b, moved.position, px, mpp, false, -b.height * 0.5f);
    CHECK(near(a.pose.inverseTransform(fa.pose.position), b.pose.inverseTransform(fb.pose.position), 1e-3f));
    CHECK(near(fa.width, fb.width, 1e-4f));
  }
  // A small far screen: the panel keeps the least readable size, taller
  // than the screen.
  {
    ScreenGeometry g = geom(0.5f, 2.4f, 16.f / 9.f, 0);
    float mpp = mppAt(2.4f);
    SidePanelFit f = fitSidePanel(g, eye, px, mpp, false, -g.height * 0.5f);
    CHECK(!f.over);
    CHECK(near(f.metersPerPx, mpp * kSideMinScale, 1e-6f));
    CHECK(f.height > g.height);
  }
  // A curved screen: the panel starts past the bent edge.
  {
    ScreenGeometry g = geom(2.8f, 2.4f, 16.f / 9.f, 1);
    SidePanelFit f = fitSidePanel(g, eye, px, mppAt(2.4f), false, -g.height * 0.5f);
    CHECK(!f.over);
    Vec3 edge = g.pose.inverseTransform(g.point(g.width * 0.5f, 0));
    Vec3 left = g.pose.inverseTransform(f.pose.transform({-f.width * 0.5f, 0, 0}));
    float th = g.width * 0.5f / g.radius;
    CHECK(dot(left - edge, Vec3{std::cos(th), 0, std::sin(th)}) > 0.01f);
  }
  // Overhead (lying back): beside the screen, facing down at the viewer.
  {
    ScreenPlacement bed;
    bed.center = {0, 2.0f, 0};
    bed.width = 2.6f;
    bed.face();
    ScreenGeometry g = ScreenGeometry::make(bed, {}, 16.f / 9.f, 0);
    SidePanelFit f = fitSidePanel(g, eye, px, mppAt(2.0f), false, -g.height * 0.5f);
    CHECK(!f.over);
    CHECK(near(g.pose.inverseTransform(f.pose.position).y, 0, 1e-3f));
    CHECK(f.pose.position.y > 1.5f);
    CHECK(near(f.pose.orientation.rotate({0, 0, 1}), normalize(eye - f.pose.position), 1e-3f));
  }
  // A screen too wide and near: over its right part, inside it, in front
  // of it, within the angle, above the controls, and partly see-through
  // (the app's part).
  {
    ScreenGeometry g = geom(6.0f, 2.0f, 16.f / 9.f, 0);
    float mpp = mppAt(2.0f), controlsTop = -g.height * 0.5f + 0.3f;
    SidePanelFit f = fitSidePanel(g, eye, px, mpp, false, controlsTop);
    CHECK(f.over);
    CHECK(f.besideAngle > kSideBesideLimit);
    Vec3 c = g.pose.inverseTransform(f.pose.position);
    CHECK(c.x > 0 && c.x + f.width * 0.5f < g.width * 0.5f);
    CHECK(c.z > 0);
    CHECK(c.y - f.height * 0.5f >= controlsTop - 1e-3f);
    CHECK(c.y + f.height * 0.5f <= g.height * 0.5f + 1e-3f);
    float a = degrees(std::acos(dot(normalize(f.pose.position), normalize(g.pose.position))));
    CHECK(a <= kSideOverMaxAngle + 0.5f);
    // Its near edge stays in front of the screen after the turn.
    Vec3 nearEdge = g.pose.inverseTransform(f.pose.transform({-f.width * 0.5f, 0, 0}));
    Vec3 farEdge = g.pose.inverseTransform(f.pose.transform({f.width * 0.5f, 0, 0}));
    CHECK(nearEdge.z > 0 && farEdge.z > 0);
  }
  // Hysteresis: some width sits beside coming from beside and over coming
  // from over; wider ones are over either way. Near the limit the panel
  // shrinks to stay beside.
  {
    float mpp = mppAt(2.4f);
    bool sticky = false, shrank = false, monotonic = true, seenOver = false;
    for (float w = 2.8f; w < 7.0f; w += 0.01f) {
      ScreenGeometry g = geom(w, 2.4f, 16.f / 9.f, 0);
      SidePanelFit fromBeside = fitSidePanel(g, eye, px, mpp, false, -g.height * 0.5f);
      SidePanelFit fromOver = fitSidePanel(g, eye, px, mpp, true, -g.height * 0.5f);
      if (!fromBeside.over && fromOver.over) sticky = true;
      if (!fromBeside.over && fromBeside.metersPerPx < std::min(g.height / px.y, mpp * kSideMaxScale) - 1e-6f)
        shrank = true;
      if (seenOver && !fromBeside.over) monotonic = false;
      seenOver |= fromBeside.over;
      if (!fromBeside.over) {
        float a = degrees(std::acos(dot(normalize(fromBeside.pose.position), normalize(g.pose.position))));
        CHECK(a <= kSideBesideLimit + 0.05f);
      }
    }
    CHECK(sticky);
    CHECK(shrank);
    CHECK(seenOver);
    CHECK(monotonic);
  }
#if MANATEE_YOUTUBE
  // Comment text: emoji go, the words and their spacing stay.
  CHECK(browse::yt::withoutEmoji("Great video \xF0\x9F\x98\x82\xF0\x9F\x91\x8D so good") == "Great video so good");
  CHECK(browse::yt::withoutEmoji("caf\xC3\xA9 \xE2\x9D\xA4\xEF\xB8\x8F") == "caf\xC3\xA9");
  CHECK(browse::yt::withoutEmoji("\xE6\x97\xA5\xE6\x9C\xAC") == "\xE6\x97\xA5\xE6\x9C\xAC");
#endif
}

#if MANATEE_YOUTUBE
// The TV client's layouts: tiles in shelves, grids and playlists; ads and
// Shorts left out; the list's own continuation, not a shelf's.
static void testTvLayouts() {
  using namespace media;
  YtFeed f;
  CHECK(innertube::parseTvFeed(fixture("tv_topic.json"), f));
  // The large playlist tile has no title and is left out.
  CHECK(f.items.size() == 4 && f.more == "TV_SECTION_MORE");
  if (f.items.size() == 4) {
    const Item& hero = f.items[0];
    CHECK(hero.id == "yt:aAkMkVFwAoo" && hero.kind == ItemKind::Video && hero.channel == "Mariah Carey");
    CHECK(hero.views == "1B views" && hero.published == "6 years ago" && hero.runtime == 243);
    const Item& pl = f.items[1];
    CHECK(pl.id == "ytp:PL4fGSI1pDJn4yCNzulPkUbxgr4pl0gmI-" && pl.kind == ItemKind::Playlist);
    CHECK(pl.name == "Top 100 Live Performances - United States" && pl.channel == "YouTube Music Global Charts");
    CHECK(pl.channelId == "UCrKZcyOJVWnJ60zM1XWllNw" && pl.views == "Chart \xE2\x80\xA2 100 songs" && pl.thumb.valid());
    CHECK(f.items[2].id == "yt:DJ4v8fUcTvA" && f.items[2].channel == "LISA" && f.items[2].views == "6.3M views");
    CHECK(f.items[2].published == "3 days ago" && f.items[2].runtime == 176 && f.items[2].thumb.valid());
  }
  CHECK(!innertube::parseTvFeed("nope", f) && !innertube::parseTvFeed("{}", f));

  // Signed-in home: the ad and the Shorts go, a resume point comes along,
  // the top channels come as channels.
  CHECK(innertube::parseTvFeed(fixture("tv_home.json"), f));
  std::vector<std::string> ids;
  for (auto& it : f.items) ids.push_back(it.id);
  CHECK((ids == std::vector<std::string>{"yt:DJ4v8fUcTvA", "yt:aAkMkVFwAoo", "yt:TtIBLF0K6gM", "yt:s-j9HRYP1fU",
                                         "ytc:UCHnyfMqiRRG1u-2MsSQLbXA"}));
  CHECK(f.more == "TV_HOME_MORE");
  if (f.items.size() == 5) {
    CHECK(f.items[2].user.inProgress() && std::abs(f.items[2].user.position - 272 * 0.4) < 0.01);
    CHECK(f.items[4].kind == ItemKind::Channel && f.items[4].name == "Veritasium");
    CHECK(f.items[4].views == "18M subscribers" && f.items[4].tagline == "@veritasium" && f.items[4].primary.valid());
  }

  // Subscriptions: the All tab's videos, a channel per tab.
  YtSubscriptions subs;
  CHECK(innertube::parseTvSubscriptions(fixture("tv_subscriptions.json"), subs));
  CHECK(subs.videos.items.size() == 4 && subs.videos.more == "TV_SUBS_MORE");
  if (subs.videos.items.size() == 4) {
    CHECK(subs.videos.items[0].id == "yt:LIVEVIDEO01" && subs.videos.items[0].published == "Live");
    CHECK(subs.videos.items[0].views == "31 watching" && subs.videos.items[0].runtime == 0);
    CHECK(subs.videos.items[1].user.inProgress());
  }
  CHECK(subs.channels.size() == 2);
  if (subs.channels.size() == 2) {
    CHECK(subs.channels[0].id == "ytc:UCHnyfMqiRRG1u-2MsSQLbXA" && subs.channels[0].name == "Veritasium");
    CHECK(subs.channels[0].kind == ItemKind::Channel && subs.channels[0].primary.valid());
    CHECK(subs.channels[1].channelId == "UCsXVk37bltHxD1rDPwtNM8Q");
  }
  CHECK(innertube::channelIdInParams("igMaChhVQ1lyeElJbFVzSDJ4cldpUW93T0ZxSHc%3D") == "UCYrxIIlUsH2xrWiQowOFqHw");
  CHECK(innertube::channelIdInParams("cAc%3D").empty() && innertube::channelIdInParams("").empty());

  // A playlist page, and its next part in the compact tile style.
  YtPlaylistPage pl;
  CHECK(innertube::parseTvPlaylist(fixture("tv_playlist.json"), pl));
  CHECK(pl.playlist.id == "ytp:PLFs4vir_WsTwEd-nJgVJCZPNL3HALHHpF" && pl.playlist.kind == ItemKind::Playlist);
  CHECK(pl.playlist.name == "The Universe and Space stuff");
  CHECK(pl.playlist.channel == "Kurzgesagt \xE2\x80\x93 In a Nutshell");
  CHECK(pl.playlist.views == "55 videos  \xC2\xB7  13M views");
  CHECK(pl.videos.size() == 3 && pl.more == "TV_PLAYLIST_MORE" && pl.playlist.thumb.valid());
  if (pl.videos.size() == 3) CHECK(pl.videos[0].id == "yt:4_aOIA-vyBo" && pl.videos[0].runtime == 377);
  CHECK(innertube::parseTvFeed(fixture("tv_playlist_more.json"), f));
  CHECK(f.items.size() == 2 && f.more == "TV_PLAYLIST_MORE2");
  if (f.items.size() == 2) CHECK(f.items[0].views == "26M views" && f.items[0].published == "8y ago");

  // The library of playlists (Watch Later among them), and history in the
  // older grid of gridVideoRenderer.
  CHECK(innertube::parseTvFeed(fixture("tv_playlists.json"), f));
  CHECK(f.items.size() == 2);
  if (f.items.size() == 2) CHECK(f.items[0].id == "ytp:WL" && f.items[0].views == "12 videos");
  CHECK(innertube::parseTvFeed(fixture("tv_history_old.json"), f));
  CHECK(f.items.size() == 1 && f.more == "TV_HISTORY_MORE");
  if (f.items.size() == 1) CHECK(f.items[0].id == "yt:jNQXAC9IVRw" && f.items[0].runtime == 19);

  // The account.
  std::string name, handle, photo;
  CHECK(innertube::parseAccount(fixture("tv_accounts.json"), name, handle, photo));
  CHECK(name == "Test Viewer" && handle == "@testviewer" && photo == "https://yt3.ggpht.com/test-photo=s176");
  CHECK(!innertube::parseAccount("{}", name, handle, photo));

  // Request shapes.
  nlohmann::json b = nlohmann::json::parse(innertube::tvBrowseBody(innertube::kTvHome));
  CHECK(b["browseId"] == "default" && b["context"]["client"]["clientName"] == "TVHTML5");
  CHECK(b["context"]["client"]["clientVersion"] == innertube::kTvClient.version && !b.contains("params"));
  CHECK(nlohmann::json::parse(innertube::tvContinuationBody("T"))["continuation"] == "T");
  CHECK(nlohmann::json::parse(innertube::accountsListBody())["accountReadMask"]["returnOwner"] == true);
  auto h = innertube::tvHeaders("AT");
  CHECK(std::find(h.begin(), h.end(), "Authorization: Bearer AT") != h.end());
  CHECK(std::find(h.begin(), h.end(), "X-YouTube-Client-Name: 7") != h.end());
  CHECK(innertube::tvHeaders("").size() == h.size() - 1);

  // Stored answers.
  YtPlaylistPage back;
  CHECK(deserialize(serialize(pl), back) && back.videos.size() == 3 && back.playlist.name == pl.playlist.name);
  YtSubscriptions subsBack;
  CHECK(deserialize(serialize(subs), subsBack) && subsBack.channels.size() == 2 && subsBack.videos.more == "TV_SUBS_MORE");
  CHECK(isYoutubePlaylistId("ytp:WL") && !isYoutubePlaylistId("yt:x") && youtubePlaylistItemId("WL") == "ytp:WL");
}
#endif

// A fake Google: the TV page and script, the device code, the token
// endpoint (pending, then the answer `verdict` gives), refreshes, revoke,
// and the TV client's InnerTube pages from the fixtures.
class FakeGoogle : public net::Transport {
 public:
  std::mutex mu;
  std::vector<std::string> urls, bodies, auths;
  std::string verdict = "approve";  // approve, deny, expire
  int pendingPolls = 2, polls = 0, refreshes = 0, revokes = 0, browses = 0, refusals = 0;
  std::string refreshAnswer;  // empty: a new access token
  bool tvPageDown = false;
  net::Response send(const net::Request& r) override {
    std::lock_guard<std::mutex> lock(mu);
    urls.push_back(r.url);
    bodies.push_back(r.body);
    std::string auth;
    for (auto& h : r.headers)
      if (h.rfind("Authorization: ", 0) == 0) auth = h.substr(15);
    auths.push_back(auth);
    net::Response res;
    res.status = 200;
    auto has = [&](const char* s) { return r.url.find(s) != std::string::npos; };
    if (has("youtube.com/tv")) {
      if (tvPageDown) res.status = 503;
      else res.body = "<html><script id=\"base-js\" src=\"/s/_/kabuki/base.js\" nonce=\"x\"></script></html>";
    } else if (has("/s/_/kabuki/base.js")) {
      res.body = "var a={x:1},b={clientId:\"111-test.apps.googleusercontent.com\",Zq:\"TESTSECRET\"};";
    } else if (has("/o/oauth2/device/code")) {
      res.body = R"({"device_code":"DEV1","user_code":"ABC-DEF-GHI","expires_in":1800,"interval":5,"verification_url":"https://yt.be/activate"})";
    } else if (has("/o/oauth2/token")) {
      nlohmann::json b = nlohmann::json::parse(r.body, nullptr, false);
      if (b.value("grant_type", "") == "refresh_token") {
        ++refreshes;
        res.body = refreshAnswer.empty()
                       ? R"({"access_token":"AT)" + std::to_string(refreshes + 1) + R"(","expires_in":3600})"
                       : refreshAnswer;
        if (!refreshAnswer.empty()) res.status = 400;
      } else if (++polls <= pendingPolls) {
        res.status = 428;
        res.body = R"({"error":"authorization_pending"})";
      } else if (verdict == "deny") {
        res.status = 403;
        res.body = R"({"error":"access_denied"})";
      } else if (verdict == "expire") {
        res.status = 400;
        res.body = R"({"error":"expired_token"})";
      } else {
        res.body = R"({"access_token":"AT1","expires_in":3600,"refresh_token":"RT1","scope":"x","token_type":"Bearer"})";
      }
    } else if (has("/o/oauth2/revoke")) {
      ++revokes;
    } else if (has("/account/accounts_list")) {
      res.body = fixture("tv_accounts.json");
    } else if (has("/youtubei/v1/browse")) {
      ++browses;
      if (refusals > 0) {
        --refusals;
        res.status = 401;
        return res;
      }
      if (r.body.find("\"continuation\"") != std::string::npos) res.body = fixture("tv_playlist_more.json");
      else if (r.body.find("\"default\"") != std::string::npos) res.body = fixture("tv_home.json");
      else if (r.body.find("FEsubscriptions") != std::string::npos) res.body = fixture("tv_subscriptions.json");
      else if (r.body.find("\"VLWL\"") != std::string::npos || r.body.find("\"VLPL") != std::string::npos)
        res.body = fixture("tv_playlist.json");
      else if (r.body.find("FEplaylist_aggregation") != std::string::npos) res.body = fixture("tv_playlists.json");
      else if (r.body.find("FEhistory") != std::string::npos) res.body = fixture("tv_history_old.json");
      else res.status = 404;
    } else {
      res.status = 404;
    }
    return res;
  }
  int count(const char* part) {
    std::lock_guard<std::mutex> lock(mu);
    int n = 0;
    for (auto& u : urls) n += u.find(part) != std::string::npos;
    return n;
  }
};

#if MANATEE_YOUTUBE
// OAuth helpers, and the whole sign-in against the fake: the client id
// from the TV page, polling until approved, the account's name, the file
// kept private, refresh before expiry and after a refused token, a revoked
// grant, sign-out with revoke, and denied or expired codes.
static void testYoutubeAuth() {
  using namespace media;
  CHECK(oauth::tvScriptUrl("<script nonce=\"a\" id=\"base-js\" src=\"/s/x/base.js\" async></script>") == "/s/x/base.js");
  CHECK(oauth::tvScriptUrl("<html></html>").empty());
  TvClientId c;
  CHECK(oauth::clientFromScript("x={clientId:\"9-a.apps.googleusercontent.com\",Sq:\"SEC\"}", c));
  CHECK(c.id == "9-a.apps.googleusercontent.com" && c.secret == "SEC");
  CHECK(!oauth::clientFromScript("clientId:\"not-a-google-id\",x:\"y\"", c));
  CHECK(oauth::kKnownClient.valid());
  nlohmann::json body = nlohmann::json::parse(oauth::deviceCodeBody("CID", "DEV"));
  CHECK(body["client_id"] == "CID" && body["scope"] == oauth::kScope && body["device_model"] == "ytlr::");
  body = nlohmann::json::parse(oauth::pollBody({"CID", "SEC"}, "DC"));
  CHECK(body["code"] == "DC" && body["grant_type"] == "http://oauth.net/grant_type/device/1.0");
  body = nlohmann::json::parse(oauth::refreshBody({"CID", "SEC"}, "RT"));
  CHECK(body["refresh_token"] == "RT" && body["grant_type"] == "refresh_token" && body["client_secret"] == "SEC");
  DeviceCode dc;
  std::string error;
  CHECK(oauth::parseDeviceCode(R"({"device_code":"D","user_code":"U","interval":7,"expires_in":"900"})", dc, error));
  CHECK(dc.userCode == "U" && dc.interval == 7 && dc.expiresIn == 900 && dc.verificationUrl == "https://yt.be/activate");
  CHECK(!oauth::parseDeviceCode(R"({"error_code":"invalid_client"})", dc, error) && !error.empty());
  YoutubeAccount a;
  CHECK(oauth::parseToken(R"({"error":"authorization_pending"})", a, 0, error) == oauth::State::Pending);
  CHECK(oauth::parseToken(R"({"error":"slow_down"})", a, 0, error) == oauth::State::SlowDown);
  CHECK(oauth::parseToken(R"({"error":"access_denied"})", a, 0, error) == oauth::State::Denied);
  CHECK(oauth::parseToken(R"({"error":"expired_token"})", a, 0, error) == oauth::State::Expired);
  CHECK(oauth::parseToken(R"({"error":"invalid_grant"})", a, 0, error) == oauth::State::Revoked);
  CHECK(oauth::parseToken("<html>", a, 0, error) == oauth::State::Failed);
  CHECK(oauth::parseToken(R"({"access_token":"A","expires_in":100,"refresh_token":"R"})", a, 50, error) ==
        oauth::State::Approved);
  CHECK(a.accessToken == "A" && a.refreshToken == "R" && a.expiresAt == 150);
  CHECK(oauth::parseToken(R"({"access_token":"B","expires_in":10})", a, 0, error) == oauth::State::Approved);
  CHECK(a.refreshToken == "R" && a.accessToken == "B");
  a.name = "N";
  a.client = {"CID", "SEC"};
  YoutubeAccount back;
  CHECK(oauth::accountFrom(oauth::accountJson(a), back) && back.refreshToken == "R" && back.client.secret == "SEC");
  CHECK(back.name == "N" && !oauth::accountFrom("{}", back));

  std::string dir = "/tmp/manatee-test-ytauth";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  std::string path = dir + "/youtube.json";
  FakeGoogle g;
  int64_t clock = 1000000;
  {
    YoutubeAuth auth(path, &g, true);
    auth.clock = [&] { return clock; };
    CHECK(!auth.signedIn() && auth.storeKey().empty());
    std::string token;
    CHECK(auth.accessToken(token, error) == YoutubeAuth::Token::None);
    CHECK(auth.requestCode(dc, error));
    CHECK(dc.userCode == "ABC-DEF-GHI" && dc.deviceCode == "DEV1" && dc.interval == 5);
    CHECK(g.count("/o/oauth2/device/code") == 1);
    {
      std::lock_guard<std::mutex> lock(g.mu);
      nlohmann::json sent = nlohmann::json::parse(g.bodies.back());
      CHECK(sent["client_id"] == "111-test.apps.googleusercontent.com");  // read from the TV script
    }
    CHECK(auth.poll(dc, error) == oauth::State::Pending);
    CHECK(auth.poll(dc, error) == oauth::State::Pending);
    uint64_t v = auth.version();
    CHECK(auth.poll(dc, error) == oauth::State::Approved);
    CHECK(auth.signedIn() && auth.version() > v && !auth.storeKey().empty());
    CHECK(auth.account().name == "Test Viewer" && auth.account().handle == "@testviewer");
    CHECK(auth.account().refreshToken.empty());  // tokens stay inside
    struct stat st{};
    CHECK(::stat(path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    std::string saved = readFile(path);
    CHECK(saved.find("RT1") != std::string::npos && saved.find("TESTSECRET") != std::string::npos);
    // Good for an hour: no request.
    int before = g.count("/o/oauth2/token");
    CHECK(auth.accessToken(token, error) == YoutubeAuth::Token::Ok && token == "AT1");
    CHECK(g.count("/o/oauth2/token") == before);
    // Close to the end: refreshed with the same client pair.
    clock += 3600 - 30;
    CHECK(auth.accessToken(token, error) == YoutubeAuth::Token::Ok && token == "AT2" && g.refreshes == 1);
    {
      std::lock_guard<std::mutex> lock(g.mu);
      nlohmann::json sent = nlohmann::json::parse(g.bodies.back());
      CHECK(sent["refresh_token"] == "RT1" && sent["client_secret"] == "TESTSECRET");
    }
    CHECK(readFile(path).find("AT2") != std::string::npos);
    // InnerTube refused it: the next call refreshes.
    auth.refused("AT2");
    CHECK(auth.accessToken(token, error) == YoutubeAuth::Token::Ok && token == "AT3" && g.refreshes == 2);
  }
  {
    // A new start reads the file; the grant was revoked on Google's side.
    YoutubeAuth auth(path, &g, true);
    auth.clock = [&] { return clock + 7200; };
    CHECK(auth.signedIn() && auth.account().name == "Test Viewer");
    g.refreshAnswer = R"({"error":"invalid_grant","error_description":"Token has been expired or revoked."})";
    std::string token;
    CHECK(auth.accessToken(token, error) == YoutubeAuth::Token::Revoked);
    CHECK(!auth.signedIn() && !auth.notice().empty() && !std::filesystem::exists(path));
    auth.clearNotice();
    CHECK(auth.notice().empty());
    g.refreshAnswer.clear();
  }
  {
    // Sign out: gone at once, revoked in the background.
    g.polls = 0;
    YoutubeAuth auth(path, &g, true);
    CHECK(auth.requestCode(dc, error));
    while (auth.poll(dc, error) == oauth::State::Pending) {
    }
    CHECK(auth.signedIn() && std::filesystem::exists(path));
    auth.signOut();
    CHECK(!auth.signedIn() && !std::filesystem::exists(path) && auth.notice().empty());
    CHECK(auth.waitIdle(2000) && g.revokes == 1);
    {
      std::lock_guard<std::mutex> lock(g.mu);
      CHECK(g.urls.back().find("/o/oauth2/revoke?token=RT1") != std::string::npos);
    }
    // Denied, then expired.
    g.polls = 0;
    g.verdict = "deny";
    CHECK(auth.requestCode(dc, error));
    oauth::State st;
    while ((st = auth.poll(dc, error)) == oauth::State::Pending) {
    }
    CHECK(st == oauth::State::Denied && !auth.signedIn());
    g.polls = 0;
    g.verdict = "expire";
    while ((st = auth.poll(dc, error)) == oauth::State::Pending) {
    }
    CHECK(st == oauth::State::Expired && !auth.signedIn());
    g.verdict = "approve";
  }
  {
    // No client id on the TV page: the known pair.
    g.tvPageDown = true;
    g.polls = 0;
    YoutubeAuth auth(path, &g, true);
    CHECK(auth.requestCode(dc, error));
    std::lock_guard<std::mutex> lock(g.mu);
    CHECK(nlohmann::json::parse(g.bodies.back())["client_id"] == oauth::kKnownClient.id);
    g.tvPageDown = false;
  }
  {
    // Offline: nothing goes out.
    int n = g.count("");
    YoutubeAuth auth(path, &g, false);
    CHECK(!auth.requestCode(dc, error) && g.count("") == n);
  }
  std::filesystem::remove_all(dir);
}
#endif

#if MANATEE_YOUTUBE
// Signed in, the YouTube tab gains the account's rows from the TV client;
// a refused token is refreshed and the call made again; sign-out drops them.
static void testYoutubeSignedIn() {
  using namespace media;
  std::string dir = "/tmp/manatee-test-ytsigned";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  FakeGoogle g;
  YoutubeAuth auth(dir + "/youtube.json", &g, true);
  DeviceCode dc;
  std::string error;
  CHECK(auth.requestCode(dc, error));
  while (auth.poll(dc, error) == oauth::State::Pending) {
  }
  CHECK(auth.signedIn());
  CacheStore store;
  CHECK(store.open(":memory:"));
  MainQueue main;
  YoutubeRepository::Hooks hooks;
  hooks.route = [] { return true; };
  hooks.auth = &auth;
  YoutubeRepository yt(&store, &g, &main, true, hooks);
  auto drain = [&](const std::function<bool()>& done) {
    for (int i = 0; i < 3000 && !done(); ++i) {
      main.drain();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };
  CHECK(yt.signedIn() && yt.online());
  // First the rows without feeds (none stored), then with them.
  std::vector<std::vector<Row>> answers;
  yt.home([&](const Result<std::vector<Row>>& r) { answers.push_back(r.value); });
  drain([&] { return answers.size() >= 2; });
  CHECK(answers.size() == 2 && g.browses == 5);
  if (answers.size() == 2) {
    CHECK(answers[0].empty());
    std::vector<std::string> ids;
    for (auto& r : answers[1]) ids.push_back(r.id);
    CHECK((ids == std::vector<std::string>{"feed:home", "feed:subscriptions", "feed:wl", "feed:playlists",
                                           "feed:history", "channels"}));
    for (auto& r : answers[1]) {
      if (r.id == "feed:home") CHECK(r.items.size() == 4 && r.libraryId == "home");  // videos only
      if (r.id == "feed:playlists") CHECK(r.items.size() == 2 && r.items[0].kind == ItemKind::Playlist);
      if (r.id == "channels") CHECK(r.items.size() == 2 && r.items[0].name == "Veritasium");
    }
  }
  {
    std::lock_guard<std::mutex> lock(g.mu);
    CHECK(g.auths.back() == "Bearer AT1");
    CHECK(g.bodies.back().find("TVHTML5") != std::string::npos);
  }
  // Fresh for five minutes: the next load asks nothing.
  answers.clear();
  yt.home([&](const Result<std::vector<Row>>& r) { answers.push_back(r.value); });
  drain([&] { return !answers.empty() && !yt.busy(); });
  CHECK(answers.size() == 1 && g.browses == 5);
  // A feed page and its next part; a playlist page.
  YtFeed feed;
  bool done = false;
  yt.feed(YtFeedKind::History, [&](const Result<YtFeed>& r) {
    if (r.final) {
      feed = r.value;
      done = r.ok;
    }
  });
  drain([&] { return done; });
  CHECK(done && feed.items.size() == 1 && feed.more == "TV_HISTORY_MORE");
  done = false;
  yt.feedMore(feed.more, [&](const Result<YtFeed>& r) {
    feed = r.value;
    done = r.ok;
  });
  drain([&] { return done; });
  CHECK(done && feed.items.size() == 2);
  YtPlaylistPage pl;
  done = false;
  yt.playlist("WL", [&](const Result<YtPlaylistPage>& r) {
    if (r.final) {
      pl = r.value;
      done = r.ok;
    }
  });
  drain([&] { return done; });
  CHECK(done && pl.videos.size() == 3);
  {
    std::lock_guard<std::mutex> lock(g.mu);
    CHECK(g.bodies.back().find("\"VLWL\"") != std::string::npos);
  }
  // A refused token: refreshed, then the same call again.
  g.refusals = 1;
  int refreshes = g.refreshes;
  done = false;
  yt.feed(YtFeedKind::Home, [&](const Result<YtFeed>& r) {
    if (r.final) done = r.ok;
  });
  drain([&] { return done; });
  CHECK(done && g.refreshes == refreshes + 1);
  {
    std::lock_guard<std::mutex> lock(g.mu);
    CHECK(g.auths.back() == "Bearer AT" + std::to_string(g.refreshes + 1));
  }
  // Sign out: the rows go, and nothing of the account stays stored.
  auth.signOut();
  yt.forgetAccount();
  CHECK(!yt.signedIn());
  std::string v;
  CHECK(!store.get("yt/acct/x", v));
  answers.clear();
  int browses = g.browses;
  yt.home([&](const Result<std::vector<Row>>& r) { answers.push_back(r.value); });
  drain([&] { return !answers.empty() && !yt.busy(); });
  CHECK(answers.size() == 1 && answers[0].empty() && g.browses == browses);
  done = false;
  yt.feed(YtFeedKind::Home, [&](const Result<YtFeed>& r) { done = !r.ok && !r.error.empty(); });
  drain([&] { return done; });
  CHECK(done);
  auth.waitIdle(2000);
  std::filesystem::remove_all(dir);
}
#endif

// The QR code: right size, finders in three corners, format bits that
// read back, and text too long for version 6 refused.
static void testQr() {
  qr::Code c = qr::encode("https://yt.be/activate");
  CHECK(c.version == 2 && c.size == 25 && c.mask >= 0 && c.mask < 8);
  auto finderAt = [&](int x0, int y0) {
    bool ok = true;
    for (int y = 0; y < 7; ++y)
      for (int x = 0; x < 7; ++x) {
        int d = std::max(std::abs(x - 3), std::abs(y - 3));
        ok &= c.dark(x0 + x, y0 + y) == (d != 2);
      }
    return ok;
  };
  CHECK(finderAt(0, 0) && finderAt(c.size - 7, 0) && finderAt(0, c.size - 7));
  int bits = 0;
  for (int i = 0; i <= 5; ++i) bits |= c.dark(8, i) << i;
  bits |= c.dark(8, 7) << 6;
  bits |= c.dark(8, 8) << 7;
  bits |= c.dark(7, 8) << 8;
  for (int i = 9; i < 15; ++i) bits |= c.dark(14 - i, 8) << i;
  CHECK(bits == qr::formatBits(c.mask));
  CHECK(c.dark(8, c.size - 8));  // the dark module
  CHECK(qr::encode(std::string(100, 'x')).version == 6);
  CHECK(qr::encode(std::string(200, 'x')).size == 0);
  CHECK(qr::formatBits(0) == 0x5412);  // level M, mask 0: only the XOR pattern
}

#if MANATEE_YOUTUBE
// The cookies fallback: which errors try again, and the Firefox profile.
static void testCookiesFallback() {
  using namespace media;
  CHECK(ytdlp::needsAccount("ERROR: [youtube] x: Sign in to confirm your age. This video may be inappropriate"));
  CHECK(ytdlp::needsAccount("ERROR: [youtube] x: Join this channel to get access to members-only content"));
  CHECK(ytdlp::needsAccount("ERROR: [youtube] x: Private video. Sign in if you've been granted access"));
  CHECK(!ytdlp::needsAccount("ERROR: [youtube] x: Sign in to confirm you're not a bot"));
  CHECK(!ytdlp::needsAccount("ERROR: [youtube] x: Video unavailable"));
  std::string home = "/tmp/manatee-test-cookies";
  std::filesystem::remove_all(home);
  CHECK((ytdlp::cookiesArgs(home) == std::vector<std::string>{"--cookies-from-browser", "firefox"}));
  std::filesystem::create_directories(home + "/.var/app/org.mozilla.firefox/.mozilla/firefox");
  CHECK((ytdlp::cookiesArgs(home) ==
         std::vector<std::string>{"--cookies-from-browser",
                                  "firefox:" + home + "/.var/app/org.mozilla.firefox/.mozilla/firefox"}));
  std::filesystem::remove_all(home);
  MediaTools tools("/tmp/manatee-test-cookies-tools", nullptr, false);
  CHECK(!tools.cookiesFallback());
  tools.setCookiesFallback(true);
  CHECK(tools.cookiesFallback());
}
#endif

// ---------------------------------------------------------------- casting

#if MANATEE_YOUTUBE
static std::string loungeFixture(const char* name) {
  return readFile(std::string(MANATEE_TEST_DATA) + "/lounge/" + name);
}

static bool hasField(const media::lounge::Out& o, const std::string& k, const std::string& v) {
  for (auto& [a, b] : o.args)
    if (a == k && b == v) return true;
  return false;
}

static const media::lounge::Out* findOut(const std::vector<media::lounge::Out>& out, const char* name) {
  for (auto& o : out)
    if (o.name == name) return &o;
  return nullptr;
}

// The Lounge messages: the code's format, the bind chunks (recorded shapes
// in tests/lounge/, fed whole and a byte at a time), the pairing answers,
// the bodies and queries the screen sends, and the state machine: a phone
// joins, casts a list, pauses, seeks, sets the volume, skips, leaves.
static void testLoungeMessages() {
  using namespace media::lounge;
  CHECK(formatPairingCode("123456789012") == "123 456 789 012");
  CHECK(formatPairingCode("1234567890123") == "123 456 789 0123");
  CHECK(formatPairingCode(" 123-456 ") == "123 456");
  CHECK(formatPairingCode("12345678901") == "123 456 789 01");
  CHECK(formatPairingCode("").empty());

  std::string open = loungeFixture("bind_open.txt");
  ChunkParser p;
  p.feed(open);
  std::vector<Message> m = p.take();
  CHECK(m.size() == 6 && p.bad() == 0);
  CHECK(m.size() == 6 && m[0].name == "c" && m[0].list.size() == 3 && m[0].list[0] == "8E1F47A2B3C4D5E6" &&
        m[0].list[2] == "8");
  CHECK(m.size() == 6 && m[1].name == "S" && m[1].list.size() == 1 && m[1].list[0] == "HJ_kL2mNoPqRsT");
  CHECK(m.size() == 6 && m[2].name == "loungeStatus" && m[2].arg("devices").find("LOUNGE_SCREEN") != std::string::npos);
  CHECK(m.size() == 6 && m[5].index == 5 && m[5].arg("loopEnabled") == "false");

  // The poll's chunks a byte at a time: nothing until a chunk is whole.
  std::string polled = loungeFixture("bind_poll.txt");
  ChunkParser q;
  std::vector<Message> all;
  bool early = false;
  for (size_t i = 0; i < polled.size(); ++i) {
    q.feed(&polled[i], 1);
    auto got = q.take();
    if (!got.empty() && polled[i] != ']') early = true;
    for (auto& g : got) all.push_back(g);
  }
  CHECK(!early && q.bad() == 0);
  CHECK(all.size() == 11);
  if (all.size() == 11) {
    CHECK(all[0].name == "remoteConnected" && all[0].arg("name") == "iPhone" && all[0].index == 6);
    CHECK(all[3].name == "setPlaylist" && all[3].arg("listId") == "RQx9_ab-c[1]" &&
          all[3].arg("videoIds") == "jNQXAC9IVRw,dQw4w9WgXcQ");
    CHECK(all[4].name == "pause" && all[4].args.empty() && all[4].list.empty());
    CHECK(all[6].name == "setVolume" && all[7].name == "play" && all[7].index == 13);
    CHECK(all[10].name == "remoteDisconnected" && all[10].index == 16);
  }
  ChunkParser junk;
  junk.feed(")]}'\n12\n[[1,[\"noop\"]]]\n5\n[1,2,\n");
  auto j = junk.take();
  CHECK(j.size() == 1 && j[0].name == "noop");
  junk.feed("oops]\n");
  CHECK(junk.take().empty() && junk.bad() == 1);

  std::string s;
  CHECK(parseScreenId("abc123def\n", s) && s == "abc123def");
  CHECK(!parseScreenId("<html>", s) && !parseScreenId("", s));
  Token t;
  const int64_t day = 86400000;
  CHECK(parseTokenBatch(R"({"screens":[{"screenId":"S1","loungeToken":"LT","expiration":)" +
                            std::to_string(1000 + 14 * day) + R"(,"refreshIntervalInMillis":)" +
                            std::to_string(13 * day) + "}]}",
                        1000, t));
  CHECK(t.screenId == "S1" && t.token == "LT" && t.expiresMs == 1000 + 14 * day && t.refreshMs == 1000 + 13 * day);
  CHECK(parseTokenBatch(R"({"screens":[{"loungeToken":"LT","expiration":"500000000"}]})", 0, t) &&
        t.expiresMs == 500000000 && t.refreshMs > 0 && t.refreshMs < t.expiresMs);
  CHECK(!parseTokenBatch(R"({"screens":[]})", 0, t) && !parseTokenBatch("nope", 0, t));
  CHECK(parsePairingCode("123456789012\n", s) && s == "123456789012");
  CHECK(!parsePairingCode("<html>error</html>", s) && !parsePairingCode("123", s));

  std::string body = sendBody(4, {{"nowPlaying", {{"videoId", "a b"}, {"state", "1"}}}, {"onVolumeChanged", {}}});
  CHECK(body == "count=2&ofs=4&req0__sc=nowPlaying&req0_videoId=a%20b&req0_state=1&req1__sc=onVolumeChanged");
  ScreenInfo si;
  si.deviceId = "DEV";
  BindState b;
  b.rid = 41000;
  std::string oq = bindQuery(BindKind::Open, si, "TOK", b, "zx1");
  CHECK(oq.find("device=LOUNGE_SCREEN") != std::string::npos && oq.find("loungeIdToken=TOK") != std::string::npos);
  CHECK(oq.find("RID=41000") != std::string::npos && oq.find("CVER=1") != std::string::npos &&
        oq.find("deviceInfo=") != std::string::npos && oq.find("SID=") == std::string::npos);
  CHECK(oq.find("name=Manatee") != std::string::npos && oq.find("theme=cl") != std::string::npos);
  b.sid = "SID1";
  b.gsessionid = "GS1";
  b.aid = 9;
  std::string pq = bindQuery(BindKind::Poll, si, "TOK", b, "zx2");
  CHECK(pq.find("RID=rpc") != std::string::npos && pq.find("SID=SID1") != std::string::npos &&
        pq.find("AID=9") != std::string::npos && pq.find("gsessionid=GS1") != std::string::npos &&
        pq.find("TYPE=xmlhttp") != std::string::npos && pq.find("CI=0") != std::string::npos);
  std::string sq = bindQuery(BindKind::Send, si, "TOK", b, "zx3");
  CHECK(sq.find("RID=41000") != std::string::npos && sq.find("AID=9") != std::string::npos &&
        sq.find("TYPE=") == std::string::npos);

  // The state machine.
  PlayerView v;
  CHECK(stateCode(v) == kIdle);
  Cast c;
  std::vector<Action> act;
  std::vector<Out> out;
  // The screen alone: nothing owed.
  c.handle(m[2], v, act, out);
  CHECK(act.empty() && out.empty() && c.remotes().empty());
  c.tick(v, 0, out);
  CHECK(out.empty());
  // The phone joins: everything it expects.
  c.handle(all[0], v, act, out);
  CHECK(c.remotes().size() == 1 && c.remotes()[0].name == "iPhone");
  CHECK(findOut(out, "nowPlaying") && findOut(out, "onVolumeChanged") && findOut(out, "onAutoplayModeChanged") &&
        findOut(out, "onHasPreviousNextChanged") && findOut(out, "onAdStateChange"));
  CHECK(findOut(out, "nowPlaying") && findOut(out, "nowPlaying")->args.empty());  // nothing playing
  out.clear();
  // The same phone in loungeStatus: already told.
  c.handle(all[1], v, act, out);
  CHECK(out.empty() && c.remotes().size() == 1);
  c.handle(all[2], v, act, out);
  CHECK(out.size() == 1 && out[0].name == "nowPlaying");
  out.clear();
  // A list of two: open the first, say it loads.
  c.handle(all[3], v, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Load && act[0].videoId == "jNQXAC9IVRw" && act[0].time == 0);
  CHECK(c.queue().size() == 2 && c.index() == 0 && c.listId() == "RQx9_ab-c[1]");
  const Out* np = findOut(out, "nowPlaying");
  CHECK(np && hasField(*np, "videoId", "jNQXAC9IVRw") && hasField(*np, "state", "3") &&
        hasField(*np, "currentIndex", "0") && hasField(*np, "listId", "RQx9_ab-c[1]"));
  const Out* pn = findOut(out, "onHasPreviousNextChanged");
  CHECK(pn && hasField(*pn, "hasNext", "true") && hasField(*pn, "hasPrevious", "false"));
  act.clear();
  out.clear();
  // Playing: a state change, then a report every few seconds, not more.
  v.videoId = "jNQXAC9IVRw";
  v.duration = 19;
  v.position = 0.5;
  c.tick(v, 10, out);
  const Out* sc = findOut(out, "onStateChange");
  CHECK(sc && hasField(*sc, "state", "1") && hasField(*sc, "currentTime", "0.5") && hasField(*sc, "duration", "19"));
  CHECK(out.size() == 1);  // the video itself was already told
  out.clear();
  v.position = 2.5;
  c.tick(v, 12, out);
  CHECK(out.empty());
  v.position = 5.6;
  c.tick(v, 15.1, out);
  CHECK(out.size() == 1 && out[0].name == "onStateChange");
  out.clear();
  // pause, seekTo, setVolume, play
  c.handle(all[4], v, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Pause);
  v.paused = true;
  c.tick(v, 15.2, out);
  CHECK(out.size() == 1 && hasField(out[0], "state", "2"));
  out.clear();
  act.clear();
  c.handle(all[5], v, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Seek && act[0].time == 7.5);
  v.position = 7.5;  // a jump while paused
  c.tick(v, 15.4, out);
  CHECK(out.size() == 1 && hasField(out[0], "currentTime", "7.5"));
  out.clear();
  act.clear();
  c.handle(all[6], v, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Volume && act[0].volume == 40 && !act[0].muted);
  CHECK(out.size() == 1 && hasField(out[0], "volume", "40") && hasField(out[0], "muted", "false"));
  act.clear();
  out.clear();
  c.handle(all[7], v, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Play);
  act.clear();
  // next: the second video; the list has no next after it.
  c.handle(all[9], v, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Load && act[0].videoId == "dQw4w9WgXcQ" && c.index() == 1);
  pn = findOut(out, "onHasPreviousNextChanged");
  CHECK(pn && hasField(*pn, "hasNext", "false") && hasField(*pn, "hasPrevious", "true"));
  act.clear();
  out.clear();
  Action next;
  CHECK(!c.ended(next));
  // previous goes back; at the first, previous seeks to its start.
  Message prev;
  prev.name = "previous";
  c.handle(prev, v, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Load && act[0].videoId == "jNQXAC9IVRw" && c.index() == 0);
  act.clear();
  c.handle(prev, v, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Seek && act[0].time == 0);
  act.clear();
  out.clear();
  // At the end of the first, the queue goes on.
  CHECK(c.ended(next) && next.kind == Action::Load && next.videoId == "dQw4w9WgXcQ" && c.index() == 1);
  // A setPlaylist for the video already playing does not reload it.
  PlayerView v2;
  v2.videoId = "dQw4w9WgXcQ";
  v2.duration = 200;
  v2.position = 3;
  Message same = all[3];
  same.args["videoId"] = "dQw4w9WgXcQ";
  same.args["currentIndex"] = "1";
  c.handle(same, v2, act, out);
  CHECK(act.empty() && findOut(out, "nowPlaying") && hasField(*findOut(out, "nowPlaying"), "state", "1"));
  out.clear();
  // stopVideo, then a video played on the headset ends the phone's list.
  Message stop;
  stop.name = "stopVideo";
  c.handle(stop, v2, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Stop);
  act.clear();
  PlayerView local;
  local.videoId = "localVid123";
  local.duration = 50;
  c.tick(local, 30, out);
  CHECK(c.queue().size() == 1 && c.queue()[0] == "localVid123" && c.index() == 0 && c.listId().empty());
  np = findOut(out, "nowPlaying");
  CHECK(np && hasField(*np, "videoId", "localVid123"));
  out.clear();
  // Nothing playing: idle.
  c.tick(PlayerView{}, 31, out);
  CHECK(!out.empty() && findOut(out, "onStateChange") && hasField(*findOut(out, "onStateChange"), "state", "-1"));
  out.clear();
  // The phone leaves: no more reports.
  c.handle(all[10], local, act, out);
  CHECK(c.remotes().empty() && act.empty());
  c.tick(local, 60, out);
  CHECK(out.empty());
  // updatePlaylist with nothing left stops the video.
  Message upd;
  upd.name = "updatePlaylist";
  upd.args["videoIds"] = "";
  c.handle(upd, local, act, out);
  CHECK(act.size() == 1 && act[0].kind == Action::Stop && c.queue().empty());
  // A new session forgets the phones.
  c.handle(all[0], v, act, out);
  c.sessionStarted();
  CHECK(c.remotes().empty());
}
#endif

// A Lounge server in the test: the pairing answers, sessions that open
// with the recorded first answer, a poll that streams whatever the test
// queues, sends that it records, and an expired session (400).
class FakeLoungeServer : public net::Transport {
 public:
  std::mutex mu;
  std::condition_variable cv;
  std::vector<std::string> urls, sent;
  std::deque<std::string> chunks;
  int sessions = 0, polls = 0;
  bool gone = false, endPoll = false;
  std::string openAnswer;
  net::Response send(const net::Request& r) override {
    std::unique_lock<std::mutex> lk(mu);
    urls.push_back(r.method + " " + r.url);
    net::Response res;
    res.status = 200;
    auto has = [&](const char* s) { return r.url.find(s) != std::string::npos; };
    if (has("/pairing/generate_screen_id")) {
      res.body = "screen" + std::to_string(count("generate_screen_id"));
    } else if (has("/pairing/get_lounge_token_batch")) {
      res.body = R"({"screens":[{"screenId":"x","loungeToken":"LT)" + std::to_string(count("token_batch")) +
                 R"(","expiration":)" + std::to_string(int64_t(1700000000000) + 14 * 86400000LL) +
                 R"(,"refreshIntervalInMillis":1123200000}]})";
    } else if (has("/pairing/get_pairing_code")) {
      sent.push_back(r.body);
      res.body = "987654321098";
    } else if (has("/bc/bind") && r.method == "POST" && !has("SID=")) {
      ++sessions;
      gone = false;
      res.body = openAnswer;
    } else if (has("/bc/bind") && r.method == "POST") {
      if (gone) {
        res.status = 400;
        return res;
      }
      sent.push_back(r.body);
      cv.notify_all();
    } else if (has("/bc/bind") && has("RID=rpc")) {
      ++polls;
      endPoll = false;
      while (true) {
        if (gone) {
          res.status = 400;
          return res;
        }
        if (endPoll || (r.cancel && r.cancel->load())) return res;
        if (!chunks.empty()) {
          std::string c = chunks.front();
          chunks.pop_front();
          lk.unlock();
          r.onData(c.data(), c.size());
          lk.lock();
          continue;
        }
        cv.wait_for(lk, std::chrono::milliseconds(10));
      }
    } else {
      res.status = 404;
    }
    return res;
  }
  int count(const char* part) {  // under mu
    int n = 0;
    for (auto& u : urls) n += u.find(part) != std::string::npos;
    return n;
  }
  int counted(const char* part) {
    std::lock_guard<std::mutex> lock(mu);
    return count(part);
  }
  bool sentHas(const std::string& part) {
    std::lock_guard<std::mutex> lock(mu);
    for (auto& s : sent)
      if (s.find(part) != std::string::npos) return true;
    return false;
  }
  void push(const std::string& chunk) {
    std::lock_guard<std::mutex> lock(mu);
    chunks.push_back(chunk);
    cv.notify_all();
  }
};

static bool waitFor(const std::function<bool()>& f, int ms = 3000) {
  for (int i = 0; i < ms / 5; ++i) {
    if (f()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return f();
}

#if MANATEE_YOUTUBE
// The Lounge against the fake: a pairing code and the file it leaves, the
// token refreshed before it ends, the session and the phone's messages,
// the screen's messages in order, a session YouTube forgot, the hidden
// app closing the session and opening it again, Forget, and goodbye.
static void testLoungeSession() {
  using namespace media;
  std::string dir = "/tmp/manatee-test-lounge";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  std::string path = dir + "/lounge.json";
  FakeLoungeServer f;
  f.openAnswer = loungeFixture("bind_open.txt");
  std::atomic<int64_t> clock{1700000000000};
  {
    Lounge l(path, &f, true);
    l.clock = [&] { return clock.load(); };
    std::mutex gotMu;
    std::vector<lounge::Message> got;
    int sessions = 0;
    l.onMessages = [&](std::vector<lounge::Message> m) {
      std::lock_guard<std::mutex> lock(gotMu);
      for (auto& x : m) got.push_back(x);
    };
    l.onSession = [&] {
      std::lock_guard<std::mutex> lock(gotMu);
      ++sessions;
    };
    auto gotName = [&](const char* n) {
      std::lock_guard<std::mutex> lock(gotMu);
      return std::any_of(got.begin(), got.end(), [&](const lounge::Message& m) { return m.name == n; });
    };
    std::string code, error;
    CHECK(l.pairingCode(code, error) && code == "987654321098");
    CHECK(f.sentHas("screen_id=screen1") && f.sentHas("screen_name=Manatee") && f.sentHas("lounge_token=LT1") &&
          f.sentHas("access_type=permanent"));
    struct stat st{};
    CHECK(::stat(path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    CHECK(readFile(path).find("screen1") != std::string::npos && !l.linked());
    // The same token while it is good; a new one near its end.
    CHECK(l.pairingCode(code, error) && f.counted("token_batch") == 1);
    clock = clock.load() + 13 * 86400000LL + 1000;
    CHECK(l.pairingCode(code, error) && f.counted("token_batch") == 2 && f.counted("generate_screen_id") == 1);

    // The session: the first answer's messages (not "c" or "S"), then the poll's.
    l.setWanted(true);
    CHECK(waitFor([&] { return l.bound(); }));
    CHECK(waitFor([&] { return gotName("loungeStatus"); }) && !gotName("c") && !gotName("S"));
    CHECK(f.counted("loungeIdToken=LT2") >= 1);
    f.push("100\n[[6,[\"remoteConnected\",{\"id\":\"p1\",\"name\":\"iPhone\"}]]]\n");
    f.push("[[7,[\"setPlaylist\",{\"videoId\":\"jNQXAC9IVRw\",\"currentTime\":\"4\"}]]]\n");
    f.push("[[8,[\"noop\"]]]\n");
    CHECK(waitFor([&] { return gotName("setPlaylist"); }) && !gotName("noop"));
    // The screen's messages: in order, the offset counting up.
    l.send({{"nowPlaying", {{"videoId", "jNQXAC9IVRw"}, {"state", "3"}}}});
    l.send({{"onStateChange", {{"state", "1"}}}, {"onVolumeChanged", {{"volume", "100"}}}});
    CHECK(l.waitIdle(2000));
    CHECK(f.sentHas("count=1&ofs=0&req0__sc=nowPlaying&req0_videoId=jNQXAC9IVRw&req0_state=3"));
    CHECK(f.sentHas("count=2&ofs=1&req0__sc=onStateChange"));
    // The next poll carries the last message seen.
    {
      std::lock_guard<std::mutex> lock(f.mu);
      f.endPoll = true;
      f.cv.notify_all();
    }
    CHECK(waitFor([&] { return f.counted("AID=8") >= 1; }));
    l.markLinked();
    CHECK(l.linked() && readFile(path).find("\"linked\": true") != std::string::npos);

    // YouTube forgot the session: a new one, numbered from the start.
    {
      std::lock_guard<std::mutex> lock(f.mu);
      f.gone = true;
      f.cv.notify_all();
    }
    CHECK(waitFor([&] { return f.sessions == 2 && l.bound(); }));
    l.send({{"nowPlaying", {}}});
    CHECK(l.waitIdle(2000) && f.sentHas("count=1&ofs=0&req0__sc=nowPlaying"));

    // Hidden for long: the phone is told and the session ends; shown
    // again, it opens again.
    l.hiddenStop = 0.1;
    l.setHidden(true);
    CHECK(waitFor([&] { return !l.bound(); }));
    CHECK(waitFor([&] { return f.sentHas("loungeScreenDisconnected"); }));
    l.setHidden(false);
    CHECK(waitFor([&] { return f.sessions == 3 && l.bound(); }));
    CHECK(sessions == 3);

    // Forget: the file goes, a new screen comes for the next session.
    l.forget();
    CHECK(!l.linked() && !std::filesystem::exists(path));
    CHECK(waitFor([&] { return f.counted("generate_screen_id") == 2 && l.bound(); }));
    CHECK(f.sessions == 4 && readFile(path).find("screen2") != std::string::npos);

    // Off: the session ends.
    l.setWanted(false);
    CHECK(waitFor([&] { return !l.bound(); }));
    l.setWanted(true);
    CHECK(waitFor([&] { return l.bound(); }));
  }
  // Going away tells the phone.
  int byes = 0;
  {
    std::lock_guard<std::mutex> lock(f.mu);
    for (auto& s : f.sent) byes += s.find("loungeScreenDisconnected") != std::string::npos;
  }
  CHECK(byes >= 3);
  // The pairing survives a restart: the same screen, no new token.
  {
    int tokens = f.counted("token_batch");
    Lounge l(path, &f, true);
    l.clock = [&] { return clock.load(); };
    std::string code, error;
    CHECK(l.pairingCode(code, error) && f.counted("token_batch") == tokens &&
          f.counted("generate_screen_id") == 2);
  }
  // Offline: nothing goes out.
  {
    size_t before = f.urls.size();
    Lounge l(dir + "/off.json", &f, false);
    std::string code, error;
    CHECK(!l.pairingCode(code, error) && !error.empty());
    l.setWanted(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(!l.bound() && f.urls.size() == before);
  }
}
#endif

// ---------------------------------------------------------------- Jellyfin cast

// The server's messages, the capabilities body, the socket address, the
// queue, stream numbers to player tracks and back, and the report fields.
static void testJellyfinRemoteMessages() {
  using namespace media;
  using namespace media::jfremote;
  Message m;
  CHECK(parseMessage(R"({"MessageType":"Play","MessageId":"x","Data":{"ItemIds":["a","b"],
        "StartPositionTicks":300000000,"PlayCommand":"PlayNow","ControllingUserId":"u","StartIndex":1,
        "MediaSourceId":"s2","AudioStreamIndex":2,"SubtitleStreamIndex":-1}})",
                     m));
  CHECK(m.kind == Message::Play && m.play.itemIds.size() == 2 && m.play.itemIds[1] == "b");
  CHECK(m.play.command == "PlayNow" && m.play.startTicks == 300000000 && m.play.startIndex == 1);
  CHECK(m.play.mediaSourceId == "s2" && m.play.audioIndex == 2 && m.play.subtitleIndex == -1);
  CHECK(describe(m) == "Play PlayNow 2 items from 2 at 30 s audio 2 subtitles -1 (a chosen source)");
  // Nulls are not given.
  CHECK(parseMessage(R"({"MessageType":"Play","Data":{"ItemIds":["a"],"StartPositionTicks":null,
        "PlayCommand":"PlayLast","StartIndex":null,"AudioStreamIndex":null}})",
                     m));
  CHECK(m.play.startTicks == -1 && m.play.startIndex == 0 && m.play.audioIndex == kUnset &&
        m.play.subtitleIndex == kUnset && m.play.command == "PlayLast");
  CHECK(!parseMessage(R"({"MessageType":"Play","Data":{"ItemIds":[]}})", m));
  CHECK(parseMessage(R"({"MessageType":"Playstate","Data":{"Command":"Seek","SeekPositionTicks":125000000}})", m));
  CHECK(m.kind == Message::Playstate && m.command == "Seek" && m.seekTicks == 125000000);
  CHECK(describe(m) == "Playstate Seek to 12.5 s");
  CHECK(parseMessage(R"({"MessageType":"Playstate","Data":{"Command":"Pause","SeekPositionTicks":null}})", m));
  CHECK(m.command == "Pause" && m.seekTicks == -1);
  CHECK(parseMessage(R"({"MessageType":"GeneralCommand","Data":{"Name":"SetVolume",
        "Arguments":{"Volume":"35"}}})",
                     m));
  CHECK(m.kind == Message::General && m.command == "SetVolume" && m.arg("Volume") == "35");
  CHECK(parseMessage(R"({"MessageType":"GeneralCommand","Data":{"Name":"DisplayMessage",
        "Arguments":{"Header":"Hi","Text":"secret words","TimeoutMs":"5000"}}})",
                     m));
  CHECK(m.arg("Text") == "secret words" && describe(m) == "GeneralCommand DisplayMessage TimeoutMs=5000");
  CHECK(parseMessage(R"({"MessageType":"ForceKeepAlive","Data":60})", m));
  CHECK(m.kind == Message::ForceKeepAlive && m.keepAliveSeconds == 60);
  CHECK(parseMessage(R"({"MessageType":"KeepAlive"})", m) && m.kind == Message::KeepAlive);
  CHECK(parseMessage(R"({"MessageType":"UserDataChanged","Data":{"UserId":"u"}})", m) && m.kind == Message::Other);
  CHECK(!parseMessage("not json", m) && !parseMessage(R"({"Data":1})", m));

  // Capabilities.
  nlohmann::json caps = nlohmann::json::parse(capabilitiesBody());
  CHECK(caps["SupportsMediaControl"] == true);
  CHECK(caps["PlayableMediaTypes"] == nlohmann::json({"Video", "Audio"}));
  auto has = [&](const char* c) {
    for (auto& x : caps["SupportedCommands"])
      if (x == c) return true;
    return false;
  };
  CHECK(has("Play") && has("PlayState") && has("SetVolume") && has("SetAudioStreamIndex") &&
        has("SetSubtitleStreamIndex") && has("DisplayMessage") && has("ToggleMute") && has("Mute") &&
        has("Unmute") && has("GoHome") && has("Back") && has("MoveUp") && has("MoveRight"));
  CHECK(nlohmann::json::parse(capabilitiesBody(false))["SupportsMediaControl"] == false);
  CHECK(jf::deviceName().rfind("Manatee (", 0) == 0);
  CHECK(jf::authHeader(jf::deviceName(), "d", "1", "t").find("Device=\"Manatee (") != std::string::npos);

  CHECK(socketUrl("https://jf.example.com/jellyfin/", "t k", "dev") ==
        "wss://jf.example.com/jellyfin/socket?api_key=t%20k&deviceId=dev");
  CHECK(socketUrl("http://192.168.1.5:8096", "t", "d") == "ws://192.168.1.5:8096/socket?api_key=t&deviceId=d");

  // The queue.
  Queue q;
  PlayRequest r;
  r.itemIds = {"a", "b", "c"};
  r.startIndex = 1;
  CHECK(q.apply(r, false) && q.current() == "b" && q.index() == 1 && q.size() == 3);
  CHECK(q.follows("b") && !q.follows("a") && !q.follows(""));
  std::string pidB = q.playlistItemId(1);
  CHECK(!pidB.empty() && pidB != q.playlistItemId(0));
  PlayRequest next;
  next.itemIds = {"x"};
  next.command = "PlayNext";
  CHECK(!q.apply(next, true) && q.items() == std::vector<std::string>({"a", "b", "x", "c"}) && q.current() == "b");
  CHECK(q.playlistItemId(1) == pidB);  // the playing entry keeps its id
  PlayRequest last;
  last.itemIds = {"y", "a"};
  last.command = "PlayLast";
  CHECK(!q.apply(last, true) && q.size() == 6 && q.items()[5] == "a");
  CHECK(q.playlistItemId(0) != q.playlistItemId(5));  // the same item twice: two entries
  CHECK(q.find("a") == 0 && q.find("b") == 1 && q.find("zz") == -1);
  CHECK(q.next() && q.current() == "x" && q.next() && q.current() == "c");
  CHECK(q.previous() && q.current() == "x");
  while (q.next()) {
  }
  CHECK(q.current() == "a" && !q.hasNext() && !q.next());
  CHECK(q.find("a") == 5);  // the entry playing, not the first
  // PlayNext with nothing playing starts a new list.
  CHECK(q.apply(next, false) && q.items() == std::vector<std::string>({"x"}) && q.index() == 0);
  // A start index past the end lands on the last.
  r.startIndex = 9;
  CHECK(q.apply(r, true) && q.current() == "c");
  q.clear();
  CHECK(q.empty() && q.current().empty() && q.index() == -1 && !q.hasNext());

  // Stream numbers. Video 0, audio 1 and 2, subtitles 3 and 4 in the
  // file, an external subtitle 5.
  MediaSource src;
  src.id = "s";
  auto stream = [&](int i, const char* type, bool ext = false) {
    MediaStream st;
    st.index = i;
    st.type = type;
    st.external = ext;
    src.streams.push_back(st);
  };
  stream(0, "Video");
  stream(2, "Audio");
  stream(1, "Audio");
  stream(3, "Subtitle");
  stream(4, "Subtitle");
  stream(5, "Subtitle", true);
  std::vector<TrackRef> audio = {{1, false}, {2, false}};
  std::vector<TrackRef> subs = {{1, false}, {2, false}, {3, true}};
  CHECK(playerTrack(src, 1, true, audio) == 1 && playerTrack(src, 2, true, audio) == 2);
  CHECK(playerTrack(src, 3, false, subs) == 1 && playerTrack(src, 4, false, subs) == 2);
  CHECK(playerTrack(src, 5, false, subs) == 3);
  CHECK(playerTrack(src, -1, false, subs) == 0);  // off
  CHECK(playerTrack(src, 7, false, subs) == -1 && playerTrack(src, 0, true, audio) == -1);
  CHECK(jellyfinStream(src, 2, true, audio) == 2 && jellyfinStream(src, 3, false, subs) == 5);
  CHECK(jellyfinStream(src, 1, false, subs) == 3 && jellyfinStream(src, 0, false, subs) == -1);
  // The external file not added (yet): no match.
  CHECK(playerTrack(src, 5, false, {{1, false}, {2, false}}) == -1);

  // Report fields.
  PlayerReport rep;
  nlohmann::json body = {{"ItemId", "b"}};
  jf::addPlayerReport(body, rep);
  CHECK(!body.contains("VolumeLevel"));  // not valid: nothing added
  rep.valid = true;
  rep.volume = 40;
  rep.muted = true;
  rep.audioStream = 2;
  rep.subtitleStream = -1;
  rep.queue = {{"a", "playlistItem0"}, {"b", "playlistItem1"}};
  rep.playlistItemId = "playlistItem1";
  jf::addPlayerReport(body, rep);
  CHECK(body["VolumeLevel"] == 40 && body["IsMuted"] == true && body["AudioStreamIndex"] == 2 &&
        body["SubtitleStreamIndex"] == -1 && body["PlaylistItemId"] == "playlistItem1");
  CHECK(body["NowPlayingQueue"].size() == 2 && body["NowPlayingQueue"][1]["Id"] == "b" &&
        body["NowPlayingQueue"][1]["PlaylistItemId"] == "playlistItem1");
  rep.audioStream = -1;
  nlohmann::json b2 = nlohmann::json::object();
  jf::addPlayerReport(b2, rep);
  CHECK(!b2.contains("AudioStreamIndex"));
}

// A server for JellyfinRemote: answers the capabilities POST and hands out
// sockets whose messages the test feeds.
class FakeJellyfinSocket : public net::WebSocket {
 public:
  struct Shared {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::string> toClient;
    std::vector<std::string> fromClient, urls, headers;
    int opens = 0, closes = 0;
    bool refuse = false, dropNow = false, open = false;
  };
  explicit FakeJellyfinSocket(std::shared_ptr<Shared> s) : s_(std::move(s)) {}
  bool open(const std::string& url, const std::vector<std::string>& headers, int,
            const std::shared_ptr<std::atomic<bool>>&, std::string& error) override {
    std::lock_guard<std::mutex> lock(s_->mu);
    s_->urls.push_back(url);
    for (auto& h : headers) s_->headers.push_back(h);
    if (s_->refuse) {
      error = "HTTP 401";
      return false;
    }
    ++s_->opens;
    s_->open = true;
    s_->dropNow = false;
    return true;
  }
  Got receive(std::string& text, int waitMs) override {
    std::unique_lock<std::mutex> lock(s_->mu);
    s_->cv.wait_for(lock, std::chrono::milliseconds(waitMs), [&] { return !s_->toClient.empty() || s_->dropNow; });
    if (s_->dropNow) return Got::Closed;
    if (s_->toClient.empty()) return Got::Timeout;
    text = s_->toClient.front();
    s_->toClient.pop_front();
    return Got::Message;
  }
  bool send(const std::string& text) override {
    std::lock_guard<std::mutex> lock(s_->mu);
    s_->fromClient.push_back(text);
    return true;
  }
  void close() override {
    std::lock_guard<std::mutex> lock(s_->mu);
    if (s_->open) ++s_->closes;
    s_->open = false;
  }

 private:
  std::shared_ptr<Shared> s_;
};

class FakeCapabilities : public net::Transport {
 public:
  std::mutex mu;
  std::vector<std::string> urls, bodies, auths;
  std::atomic<int> status{204};
  net::Response send(const net::Request& r) override {
    std::lock_guard<std::mutex> lock(mu);
    urls.push_back(r.method + " " + r.url);
    bodies.push_back(r.body);
    for (auto& h : r.headers)
      if (h.rfind("Authorization:", 0) == 0) auths.push_back(h);
    net::Response res;
    res.status = status;
    return res;
  }
  size_t count() {
    std::lock_guard<std::mutex> lock(mu);
    return urls.size();
  }
};

// JellyfinRemote against the fakes: the capabilities then the socket, the
// keep-alive answer, commands passed on, a dropped socket opened again, an
// address switch, the hidden app closing the socket and opening it when
// shown, casting off, a refused socket, and nothing at all offline.
static void testJellyfinRemoteSession() {
  using namespace media;
  auto sh = std::make_shared<FakeJellyfinSocket::Shared>();
  FakeCapabilities t;
  Session s;
  s.serverUrl = "http://main.example:8096";
  s.localUrl = "http://192.168.1.5:8096";
  s.userId = "u";
  s.accessToken = "tok";
  s.deviceId = "dev1";
  auto base = std::make_shared<ServerBase>(s.serverUrl, s.localUrl);
  auto connected = [&] {
    std::lock_guard<std::mutex> lock(sh->mu);
    return sh->open;
  };
  auto opens = [&] {
    std::lock_guard<std::mutex> lock(sh->mu);
    return sh->opens;
  };
  auto push = [&](const std::string& m) {
    {
      std::lock_guard<std::mutex> lock(sh->mu);
      sh->toClient.push_back(m);
    }
    sh->cv.notify_all();
  };
  {
    JellyfinRemote r(&t, [sh] { return std::make_unique<FakeJellyfinSocket>(sh); }, true);
    r.backoffStartMs = 20;
    r.tickMs = 10;
    std::mutex gotMu;
    std::vector<jfremote::Message> got;
    r.onMessage = [&](const jfremote::Message& m) {
      std::lock_guard<std::mutex> lock(gotMu);
      got.push_back(m);
    };
    auto gotCount = [&] {
      std::lock_guard<std::mutex> lock(gotMu);
      return got.size();
    };
    // Wanted but no session: nothing goes out.
    r.setWanted(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    CHECK(t.count() == 0 && opens() == 0);
    r.setTarget(s, base);
    CHECK(waitFor([&] { return r.connected(); }));
    {
      std::lock_guard<std::mutex> lock(t.mu);
      CHECK(t.urls.size() == 1 && t.urls[0] == "POST http://main.example:8096/Sessions/Capabilities/Full");
      CHECK(nlohmann::json::parse(t.bodies[0])["SupportsMediaControl"] == true);
      CHECK(t.auths[0].find("Token=\"tok\"") != std::string::npos &&
            t.auths[0].find("DeviceId=\"dev1\"") != std::string::npos);
    }
    {
      std::lock_guard<std::mutex> lock(sh->mu);
      CHECK(sh->urls.back() == "ws://main.example:8096/socket?api_key=tok&deviceId=dev1");
      CHECK(sh->headers.back().find("Client=\"Manatee\"") != std::string::npos);
    }
    // Keep-alive: answered at once, then every half period, never passed on.
    push(R"({"MessageType":"ForceKeepAlive","Data":2})");
    CHECK(waitFor([&] {
      std::lock_guard<std::mutex> lock(sh->mu);
      return sh->fromClient.size() >= 2;
    }));
    {
      std::lock_guard<std::mutex> lock(sh->mu);
      CHECK(sh->fromClient[0] == R"({"MessageType":"KeepAlive"})");
    }
    push(R"({"MessageType":"KeepAlive"})");
    push(R"({"MessageType":"Play","Data":{"ItemIds":["a","b"],"PlayCommand":"PlayNow"}})");
    push(R"({"MessageType":"Playstate","Data":{"Command":"Pause"}})");
    push(R"({"MessageType":"UserDataChanged","Data":{}})");
    push("garbage");
    CHECK(waitFor([&] { return gotCount() == 2; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    {
      std::lock_guard<std::mutex> lock(gotMu);
      CHECK(got.size() == 2 && got[0].kind == jfremote::Message::Play && got[1].command == "Pause");
    }
    // The server drops the socket: back after the short wait, with the
    // capabilities again.
    size_t caps = t.count();
    {
      std::lock_guard<std::mutex> lock(sh->mu);
      sh->dropNow = true;
    }
    sh->cv.notify_all();
    CHECK(waitFor([&] { return opens() == 2 && r.connected(); }));
    CHECK(t.count() == caps + 1);
    // The address in use moves to the local one: a new socket there.
    base->useLocal(true);
    CHECK(waitFor([&] {
      std::lock_guard<std::mutex> lock(sh->mu);
      return sh->opens == 3 && sh->urls.back().rfind("ws://192.168.1.5:8096/socket", 0) == 0;
    }));
    // Hidden: stays while short, closes after hiddenStop, back when shown.
    r.hiddenStop = 0.15;
    r.setHidden(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(r.connected());
    CHECK(waitFor([&] { return !r.connected(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(opens() == 3);
    r.setHidden(false);
    CHECK(waitFor([&] { return r.connected() && opens() == 4; }));
    // Casting off: closed and kept closed.
    r.setWanted(false);
    CHECK(waitFor([&] { return !r.connected() && !connected(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(opens() == 4);
    // A refused socket: an error, tries again later, and gets back.
    {
      std::lock_guard<std::mutex> lock(sh->mu);
      sh->refuse = true;
    }
    r.setWanted(true);
    CHECK(waitFor([&] { return r.error() == "HTTP 401"; }));
    CHECK(!r.connected());
    {
      std::lock_guard<std::mutex> lock(sh->mu);
      sh->refuse = false;
    }
    CHECK(waitFor([&] { return r.connected() && r.error().empty(); }));
    // Signed out by the server: the capabilities say so, no socket.
    r.setWanted(false);
    CHECK(waitFor([&] { return !r.connected(); }));
    t.status = 401;
    int before = opens();
    r.setWanted(true);
    CHECK(waitFor([&] { return r.error() == "Signed out"; }));
    CHECK(opens() == before);
    t.status = 204;
    // Signing out drops the target.
    CHECK(waitFor([&] { return r.connected(); }));
    r.setTarget(Session{}, nullptr);
    CHECK(waitFor([&] { return !r.connected(); }));
  }
  // Offline: never.
  {
    size_t before = t.count();
    int o = opens();
    JellyfinRemote r(&t, [sh] { return std::make_unique<FakeJellyfinSocket>(sh); }, false);
    r.setTarget(s, base);
    r.setWanted(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(!r.connected() && t.count() == before && opens() == o);
  }
}

// AirPlay: UxPlay's command line and output lines, the SDP, the RTP
// details, the session's open and close, the sound fill, the child
// process on a terminal, the relay (kept stream, hand over, numbering,
// silence) and the receiver running a stand-in program (restart, drop,
// off, its log).
static std::vector<uint8_t> rtp(int pt, uint16_t seq, uint32_t ts, bool marker, std::vector<uint8_t> payload) {
  std::vector<uint8_t> p = {0x80, uint8_t(pt | (marker ? 0x80 : 0)), uint8_t(seq >> 8), uint8_t(seq), uint8_t(ts >> 24),
                            uint8_t(ts >> 16), uint8_t(ts >> 8), uint8_t(ts), 1, 2, 3, 4};
  p.insert(p.end(), payload.begin(), payload.end());
  return p;
}
static uint32_t rtpTs(const std::vector<uint8_t>& p) {
  return (uint32_t(p[4]) << 24) | (uint32_t(p[5]) << 16) | (uint32_t(p[6]) << 8) | p[7];
}
static uint16_t rtpSeq(const std::vector<uint8_t>& p) { return uint16_t((p[2] << 8) | p[3]); }

static int udpTo(int port, const std::vector<uint8_t>& p) {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(uint16_t(port));
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int r = int(sendto(s, p.data(), p.size(), 0, reinterpret_cast<sockaddr*>(&a), sizeof a));
  close(s);
  return r;
}
static int udpListen(int port) {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(uint16_t(port));
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
    close(s);
    return -1;
  }
  return s;
}
static std::vector<std::vector<uint8_t>> udpRead(int s, int waitMs, size_t want = 1000) {
  std::vector<std::vector<uint8_t>> out;
  auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
  while (out.size() < want && std::chrono::steady_clock::now() < until) {
    pollfd pf{s, POLLIN, 0};
    if (poll(&pf, 1, 20) <= 0) continue;
    uint8_t buf[4096];
    ssize_t n = recv(s, buf, sizeof buf, 0);
    if (n > 0) out.emplace_back(buf, buf + n);
  }
  return out;
}

static void testAirplay() {
  using namespace media::airplay;
  Ports ports{5000, 5002, 6000, 6002};
  std::vector<std::string> args = uxplayArgs("/x/uxplay", "manatee", ports);
  CHECK(args.size() == 11 && args[0] == "/x/uxplay");
  CHECK(args[1] == "-n" && args[2] == "manatee" && args[3] == "-nh" && args[4] == "-nohold");
  CHECK(args[5] == "-fps" && args[6] == "60");
  CHECK(args[7] == "-vrtp" && args[8] == "config-interval=-1 pt=96 ! udpsink host=127.0.0.1 port=5000 sync=false");
  CHECK(args[9] == "-artp" && args[10] == "pt=97 ! udpsink host=127.0.0.1 port=5002 sync=false");
  std::string sd = sdp(ports);
  CHECK(sd.find("m=video 6000 RTP/AVP 96\n") != std::string::npos);
  CHECK(sd.find("a=rtpmap:96 H264/90000\n") != std::string::npos);
  CHECK(sd.find("a=fmtp:96 packetization-mode=1\n") != std::string::npos);
  CHECK(sd.find("m=audio 6002 RTP/AVP 97\n") != std::string::npos);
  CHECK(sd.find("a=rtpmap:97 L16/44100/2\n") != std::string::npos);
  CHECK(sd.find("c=IN IP4 127.0.0.1\n") != std::string::npos);

  // UxPlay 1.73.7's own lines.
  Event e = parseLine("UxPlay 1.73.7: An Open-Source AirPlay mirroring and audio-streaming server.");
  CHECK(e.kind == Kind::Version && e.text == "1.73.7");
  CHECK(parseLine("Initialized server socket(s)").kind == Kind::Ready);
  e = parseLine("connection request from Jo's iPhone (2) (iPhone15,2) with deviceID = 11:22:33:44:55:66");
  CHECK(e.kind == Kind::Client && e.phone == "Jo's iPhone (2)" && e.model == "iPhone15,2");
  e = parseLine("connection request from iPad (iPad13,1) with deviceID = AA:BB:CC:DD:EE:FF");
  CHECK(e.kind == Kind::Client && e.phone == "iPad" && e.model == "iPad13,1");
  CHECK(parseLine("raop_rtp_mirror starting mirroring").kind == Kind::MirrorStart);
  CHECK(parseLine("Begin streaming to GStreamer video pipeline").kind == Kind::Picture);
  CHECK(parseLine("raop_rtp_mirror->running is no longer true").kind == Kind::MirrorStop);
  CHECK(parseLine("*** ERROR lost connection with client (network problem?)").kind == Kind::Lost);
  e = parseLine("*** ERROR: DNSServiceRegister call returned kDNSServiceErr_NameConflict");
  CHECK(e.kind == Kind::Failed && e.text.find("NameConflict") != std::string::npos);
  CHECK(parseLine("Required gstreamer plugin 'libav' not found").kind == Kind::Failed);
  CHECK(parseLine("unknown option -foo, stopping (for help use option \"-h\")").kind == Kind::Failed);
  CHECK(parseLine("raop_rtp starting audio").kind == Kind::None);
  CHECK(parseLine("").kind == Kind::None);

  // RTP: single units, STAP-A, FU-A start and middle, marker, timestamp,
  // an extension header.
  auto sps = rtp(96, 1, 0, false, {0x67, 0x64, 0x00});
  auto pps = rtp(96, 2, 0, false, {0x68, 0xee});
  auto stap = rtp(96, 3, 0, false, {0x18, 0x00, 0x02, 0x06, 0x05, 0x00, 0x02, 0x67, 0x64});  // SEI, then SPS
  auto fuStart = rtp(96, 4, 0, false, {0x7c, 0x85, 0x11});
  auto fuMid = rtp(96, 5, 0, true, {0x7c, 0x05, 0x22});
  CHECK(h264NalType(sps.data(), sps.size()) == 7 && h264HasSps(sps.data(), sps.size()));
  CHECK(h264NalType(pps.data(), pps.size()) == 8 && !h264HasSps(pps.data(), pps.size()));
  CHECK(h264NalType(stap.data(), stap.size()) == 6 && h264HasSps(stap.data(), stap.size()));
  CHECK(h264NalType(fuStart.data(), fuStart.size()) == 5);
  CHECK(h264NalType(fuMid.data(), fuMid.size()) == -1);
  CHECK(!rtpMarker(fuStart.data(), fuStart.size()) && rtpMarker(fuMid.data(), fuMid.size()));
  setRtpTimestamp(sps.data(), sps.size(), 0x01020304);
  CHECK(rtpTs(sps) == 0x01020304);
  auto ext = rtp(96, 6, 0, false, {0x00, 0x01, 0x00, 0x01, 9, 9, 9, 9, 0x67});
  ext[0] |= 0x10;
  CHECK(h264NalType(ext.data(), ext.size()) == 7);
  std::vector<uint8_t> junk = {0x40, 0, 0};
  CHECK(h264NalType(junk.data(), junk.size()) == -1);

  // Where UxPlay is found.
  {
    std::string dir = tempDir("manatee-test-airplay-find");
    std::filesystem::create_directories(dir + "/app/bin");
    std::filesystem::create_directories(dir + "/app/libexec");
    std::filesystem::create_directories(dir + "/path");
    auto exe = [](const std::string& p) {
      std::ofstream(p) << "#!/bin/sh\n";
      chmod(p.c_str(), 0755);
    };
    CHECK(findUxplay("", dir + "/app/bin", dir + "/path").empty());
    exe(dir + "/path/uxplay");
    CHECK(findUxplay("", dir + "/app/bin", "/nowhere:" + dir + "/path") == dir + "/path/uxplay");
    exe(dir + "/app/bin/uxplay");
    CHECK(findUxplay("", dir + "/app/bin", dir + "/path") == dir + "/app/bin/uxplay");
    exe(dir + "/app/libexec/uxplay");
    CHECK(findUxplay("", dir + "/app/bin", dir + "/path") == dir + "/app/libexec/uxplay");
    CHECK(findUxplay(dir + "/missing", dir + "/app/bin", dir + "/path").empty());
    CHECK(findUxplay(dir + "/path/uxplay", dir + "/app/bin", "") == dir + "/path/uxplay");
    // Bundled plugins: GStreamer looks only there.
    CHECK(bundleEnv(dir + "/app/libexec/uxplay", "/c").empty());
    std::filesystem::create_directories(dir + "/app/lib/gstreamer-1.0");
    std::vector<std::string> env = bundleEnv(dir + "/app/libexec/uxplay", "/c");
    CHECK(std::find(env.begin(), env.end(), "GST_PLUGIN_SYSTEM_PATH_1_0=" + dir + "/app/lib/gstreamer-1.0") !=
          env.end());
    CHECK(std::find(env.begin(), env.end(), "GST_REGISTRY_1_0=/c/gstreamer-registry.bin") != env.end());
    CHECK(std::find(env.begin(), env.end(), "GST_PLUGIN_PATH_1_0=") != env.end());
    bool ld = false;
    for (auto& v : env) ld |= v.rfind("LD_LIBRARY_PATH=" + dir + "/app/lib", 0) == 0;
    CHECK(ld);
  }

  // The session: open on a mirror, close on its end, a second phone with
  // -nohold, a lost phone, UxPlay going away, the app letting go.
  {
    using Do = Session::Do;
    Session s;
    CHECK(s.phase() == Session::Phase::Off);
    CHECK(s.event({Kind::Started}) == Do::Nothing && s.phase() == Session::Phase::Starting);
    CHECK(s.event({Kind::Ready}) == Do::Nothing && s.phase() == Session::Phase::Ready);
    CHECK(s.connectedNotice() == "iPhone connected");
    Event c;
    c.kind = Kind::Client;
    c.phone = "Jo's iPhone";
    c.model = "iPhone15,2";
    CHECK(s.event(c) == Do::Nothing && s.phone() == "Jo's iPhone");
    CHECK(s.connectedNotice() == "Jo's iPhone connected");
    CHECK(s.event({Kind::Picture}) == Do::Nothing);
    CHECK(s.event({Kind::MirrorStart}) == Do::Open && s.mirroring());
    // A second device takes over: its start comes before the first's end.
    CHECK(s.event({Kind::MirrorStart}) == Do::Open);
    CHECK(s.event({Kind::MirrorStop}) == Do::Nothing && s.mirroring());
    CHECK(s.event({Kind::MirrorStop}) == Do::Close && s.phase() == Session::Phase::Ready);
    CHECK(s.event({Kind::MirrorStop}) == Do::Nothing);
    CHECK(s.event({Kind::MirrorStart}) == Do::Open);
    CHECK(s.event({Kind::Lost}) == Do::Close && !s.mirroring());
    CHECK(s.event({Kind::Lost}) == Do::Nothing);
    CHECK(s.event({Kind::MirrorStart}) == Do::Open);
    CHECK(s.dropped() == Do::Nothing && !s.mirroring());
    CHECK(s.event({Kind::Exited}) == Do::Nothing && s.phase() == Session::Phase::Off);
    CHECK(s.event({Kind::Started}) == Do::Nothing);
    CHECK(s.event({Kind::MirrorStart}) == Do::Open);
    CHECK(s.event({Kind::Exited}) == Do::Close && s.phase() == Session::Phase::Off);
    c.phone = "";
    c.model = "iPad13,1";
    s.event(c);
    CHECK(s.connectedNotice() == "iPad connected");
    c.phone = std::string(40, 'x');
    s.event(c);
    CHECK(s.connectedNotice() == std::string(30, 'x') + "\xE2\x80\xA6 connected");
  }

  // Sound fill: silence at once after start, the phone's sound carrying on
  // the same numbers and clock, silence again after a gap.
  {
    SoundFill f;
    int64_t t = 1'000'000'000;
    f.start(t);
    auto sil = f.silence(t);
    CHECK(sil.size() == 1 && sil[0].size() == 12 + 441 * 4 && f.silent());
    CHECK(rtpSeq(sil[0]) == 0 && rtpTs(sil[0]) == 0 && (sil[0][1] & 0x7f) == 97);
    CHECK(f.silence(t + 5'000'000).empty());
    CHECK(f.silence(t + 20'000'000).size() == 2);
    auto p = rtp(97, 4000, 123456, false, std::vector<uint8_t>(1000 * 4, 0));
    f.restamp(p.data(), p.size(), t + 25'000'000);
    CHECK(!f.silent() && rtpSeq(p) == 3 && rtpTs(p) == 3 * 441);
    CHECK(f.silence(t + 100'000'000).empty());  // under the gap
    sil = f.silence(t + 126'000'000);
    CHECK(sil.size() == 1 && rtpSeq(sil[0]) == 4 && rtpTs(sil[0]) == 3 * 441 + 1000);
  }

  // A child on a terminal: lines as they come, the exit code, a stop.
  {
    ChildProcess c;
    std::string err;
    CHECK(c.start({"/bin/sh", "-c", "[ -t 1 ] && echo tty; echo \"$MT_X\"; printf 'no newline'; exit 3"},
                  {"MT_X=hello"}, &err));
    std::vector<std::string> lines;
    auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < until) {
      pollfd pf{c.fd(), POLLIN, 0};
      poll(&pf, 1, 50);
      if (!c.read([&](const std::string& l) { lines.push_back(l); })) break;
    }
    CHECK(!c.running() && c.exitCode() == 3);
    CHECK(lines == std::vector<std::string>({"tty", "hello", "no newline"}));
    CHECK(c.start({"/bin/sh", "-c", "echo up; exec sleep 30"}, {}, &err));
    auto t0 = std::chrono::steady_clock::now();
    CHECK(c.running() && c.pid() > 0);
    c.stop(2000);
    CHECK(!c.running() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3));
    CHECK(!c.start({"/nonexistent/program"}, {}, &err) || (c.stop(), true));
  }

  // The relay: nothing kept before a stream begins; from the picture with
  // the SPS on, kept until mpv listens, then handed over with one time per
  // picture and numbers in order; live after that; silence for the sound.
  {
    media::AirplayRelay r;
    std::string err;
    CHECK(r.open(&err));
    Ports p = r.ports();
    CHECK(p.videoIn > 0 && p.audioIn > 0 && p.videoOut > 0 && p.audioOut > 0 && p.videoOut % 2 == 0);
    int vout = udpListen(p.videoOut), aout = udpListen(p.audioOut);
    CHECK(vout >= 0 && aout >= 0);
    udpTo(p.videoIn, rtp(96, 900, 7, true, {0x41, 0x01}));   // a picture from before the stream
    udpTo(p.videoIn, rtp(96, 901, 7, false, {0x67, 0x64}));  // SPS
    udpTo(p.videoIn, rtp(96, 902, 7, false, {0x68, 0xee}));  // PPS
    udpTo(p.videoIn, rtp(96, 903, 7, false, {0x7c, 0x85, 1}));
    udpTo(p.videoIn, rtp(96, 904, 7, true, {0x7c, 0x45, 2}));  // end of the key picture
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    udpTo(p.videoIn, rtp(96, 905, 7, true, {0x41, 0x02}));  // a later picture, same UxPlay time
    udpTo(p.audioIn, rtp(97, 1, 0, false, std::vector<uint8_t>(400, 0)));  // before mpv: dropped
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(udpRead(vout, 50).empty());
    media::AirplayRelay::Stats st = r.stats();
    CHECK(st.videoPackets == 6 && st.audioPackets == 1 && st.streaming && !st.attached && st.kept > 0);
    r.attach();
    auto got = udpRead(vout, 1000, 5);
    CHECK(got.size() == 5);
    uint16_t lastSeq = got.empty() ? 0 : rtpSeq(got.back());
    if (got.size() == 5) {
      CHECK(h264HasSps(got[0].data(), got[0].size()));
      for (size_t i = 1; i < 5; ++i) CHECK(rtpSeq(got[i]) == uint16_t(rtpSeq(got[0]) + i));
      CHECK(rtpTs(got[0]) == rtpTs(got[3]) && rtpTs(got[0]) >= 90000);
      CHECK(rtpTs(got[4]) >= rtpTs(got[3]) + 90 * 25);  // 30 ms later, at 90 kHz
    }
    udpTo(p.videoIn, rtp(96, 2, 7, true, {0x41, 0x03}));  // UxPlay's numbers start again
    got = udpRead(vout, 1000, 1);
    CHECK(got.size() == 1 && !got.empty() && rtpSeq(got[0]) == uint16_t(lastSeq + 1) && r.stats().attached);
    // A burst: pictures back to back still get times 1 ms or more apart.
    uint32_t before = got.empty() ? 0 : rtpTs(got[0]);
    for (uint8_t k = 0; k < 3; ++k) udpTo(p.videoIn, rtp(96, uint16_t(10 + k), 7, true, {0x41, k}));
    got = udpRead(vout, 1000, 3);
    CHECK(got.size() == 3);
    if (got.size() == 3)
      CHECK(int32_t(rtpTs(got[0]) - before) >= 90 && int32_t(rtpTs(got[1]) - rtpTs(got[0])) >= 90 &&
            int32_t(rtpTs(got[2]) - rtpTs(got[1])) >= 90);
    auto sound = udpRead(aout, 300, 3);
    CHECK(sound.size() == 3 && !sound.empty() && sound[0].size() == 12 + 441 * 4);
    r.detach();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    udpRead(vout, 30);
    udpTo(p.videoIn, rtp(96, 3, 7, true, {0x41, 0x04}));
    CHECK(udpRead(vout, 100).empty() && !r.stats().attached);
    close(vout);
    close(aout);
  }

  // The receiver with a stand-in for UxPlay: started with the relay's
  // ports, its lines as events and in airplay.log, restarted when it
  // dies, restarted at once on drop, stopped when not wanted.
  {
    std::string dir = tempDir("manatee-test-airplay-rx");
    std::string prog = dir + "/uxplay";
    std::ofstream(prog) << "#!/bin/sh\n"
                           "echo \"$@\" > \"$(dirname \"$0\")/args.$$\"\n"
                           "echo 'UxPlay 1.73.7: An Open-Source AirPlay mirroring and audio-streaming server.'\n"
                           "echo 'Initialized server socket(s)'\n"
                           "if [ -e \"$(dirname \"$0\")/die\" ]; then rm \"$(dirname \"$0\")/die\"; exit 5; fi\n"
                           "echo 'connection request from Test (iPhone15,2) with deviceID = 1'\n"
                           "echo 'raop_rtp_mirror starting mirroring'\n"
                           "exec sleep 60\n";
    chmod(prog.c_str(), 0755);
    std::mutex mu;
    std::vector<Kind> kinds;
    media::AirplayReceiver::Options o;
    o.program = prog;
    o.logDir = dir;
    o.sdpPath = dir + "/airplay.sdp";
    o.onEvent = [&](const Event& ev) {
      std::lock_guard<std::mutex> lock(mu);
      kinds.push_back(ev.kind);
    };
    auto count = [&](Kind k) {
      std::lock_guard<std::mutex> lock(mu);
      return int(std::count(kinds.begin(), kinds.end(), k));
    };
    auto waitFor = [&](Kind k, int n, int ms) {
      auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
      while (count(k) < n && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      return count(k) >= n;
    };
    {
      media::AirplayReceiver rx(o);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      CHECK(count(Kind::Started) == 0 && !rx.status().running && rx.status().installed);
      rx.setWanted(true);
      CHECK(waitFor(Kind::MirrorStart, 1, 3000));
      CHECK(count(Kind::Version) == 1 && count(Kind::Ready) == 1 && count(Kind::Client) == 1);
      CHECK(rx.status().running);
      std::string sd = readFile(o.sdpPath);
      CHECK(sd.find("m=video " + std::to_string(rx.relay().ports().videoOut)) != std::string::npos);
      bool argsOk = false;
      for (auto& f : std::filesystem::directory_iterator(dir))
        if (f.path().filename().string().rfind("args.", 0) == 0)
          argsOk |= readFile(f.path().string()).find("port=" + std::to_string(rx.relay().ports().videoIn)) !=
                    std::string::npos;
      CHECK(argsOk);
      // Drop: stopped and started again at once.
      rx.drop();
      CHECK(waitFor(Kind::Started, 2, 2000) && count(Kind::Exited) == 1);
      CHECK(waitFor(Kind::MirrorStart, 2, 2000));
      // Dies on its own: started again after a second.
      std::ofstream(dir + "/die") << "";
      rx.drop();
      CHECK(waitFor(Kind::Exited, 3, 2000));
      auto t0 = std::chrono::steady_clock::now();
      CHECK(waitFor(Kind::MirrorStart, 3, 4000));
      CHECK(std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(800));
      CHECK(rx.status().running);
      rx.setWanted(false);
      CHECK(waitFor(Kind::Exited, 4, 4000));
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      CHECK(!rx.status().running);
      rx.setWanted(true);
      CHECK(waitFor(Kind::Started, 5, 3000));
    }
    // Gone with the receiver.
    CHECK(count(Kind::Exited) == 5);
    std::string log = readFile(dir + "/airplay.log");
    CHECK(log.find("raop_rtp_mirror starting mirroring") != std::string::npos);
    CHECK(log.find("-- exited with status 5") != std::string::npos);
    CHECK(log.find("-- stopped by Manatee") != std::string::npos);
    // Not installed: never runs.
    o.program.clear();
    media::AirplayReceiver none(o);
    none.setWanted(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(!none.status().installed && !none.status().running);
  }
}

// ---------------------------------------------------------------- mDNS
// The DNS messages, the responder (probe, announce, answer, conflict,
// goodbye) on a made-up interface and clock, and libdns_sd (dnssd_shim.c)
// with MdnsAnnouncer end to end over the unix socket. No network.
static void testMdns() {
  using namespace media::mdns;
  // Messages: written and read back, an escaped dot in a label, the QU and
  // cache-flush bits.
  {
    Message m;
    m.id = 7;
    m.flags = 0x8400;
    m.questions.push_back({"_airplay._tcp.local", kPtr, kIn, true});
    std::string inst = escapeLabel("My.TV") + "._airplay._tcp.local";
    CHECK(inst == "My\\.TV._airplay._tcp.local");
    m.answers.push_back(ptrRecord("_airplay._tcp.local", inst, 4500));
    m.answers.push_back(srvRecord(inst, 7000, "host.local", 120));
    m.additional.push_back(aRecord("host.local", 0xC0A80073, 120));
    m.additional.push_back(txtRecord(inst, {5, 'a', '=', 'b', 'c', 'd', 3, 'x', '=', '1'}, 4500));
    m.authority.push_back(nsecRecord("host.local", {kA}, 120));
    std::vector<uint8_t> bytes = encode(m);
    Message back;
    CHECK(parse(bytes.data(), bytes.size(), back));
    CHECK(back.id == 7 && back.response() && back.questions.size() == 1 && back.questions[0].unicast);
    CHECK(back.answers.size() == 2 && back.additional.size() == 2 && back.authority.size() == 1);
    CHECK(rdataName(back.answers[0]) == inst && !back.answers[0].flush);
    CHECK(back.answers[1].flush && srvPort(back.answers[1]) == 7000 && rdataName(back.answers[1]) == "host.local");
    CHECK(aAddress(back.additional[0]) == 0xC0A80073 && back.additional[0].ttl == 120);
    CHECK((txtItems(back.additional[1]) == std::vector<std::string>{"a=bcd", "x=1"}));
    CHECK(back.authority[0].sameData(nsecRecord("host.local", {kA}, 120)));
    CHECK(sameName("Host.LOCAL.", "host.local") && !sameName("host.local", "host2.local"));
    // A compressed name: the PTR target points back into the question.
    std::vector<uint8_t> c = {0, 0, 0x84, 0, 0, 1, 0, 1, 0, 0, 0, 0};
    for (const char* l : {"_raop", "_tcp", "local"}) {
      c.push_back(uint8_t(std::strlen(l)));
      c.insert(c.end(), l, l + std::strlen(l));
    }
    c.insert(c.end(), {0, 0, 12, 0, 1});
    c.insert(c.end(), {0xC0, 12, 0, 12, 0, 1, 0, 0, 0x11, 0x94, 0, 5, 2, 'h', 'i', 0xC0, 12});
    CHECK(parse(c.data(), c.size(), back));
    CHECK(back.answers.size() == 1 && back.answers[0].name == "_raop._tcp.local");
    if (back.answers.size() == 1)
      CHECK(rdataName(back.answers[0]) == "hi._raop._tcp.local" && back.answers[0].ttl == 4500);
    // Broken packets are refused: cut short, a pointer loop.
    CHECK(!parse(c.data(), c.size() - 3, back));
    std::vector<uint8_t> loop = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xC0, 12, 0, 1, 0, 1};
    CHECK(!parse(loop.data(), loop.size(), back));
    // A PTR whose name ends before its record does.
    std::vector<uint8_t> longer = c;
    longer[longer.size() - 7] = 6;
    longer.push_back(0);
    CHECK(!parse(longer.data(), longer.size(), back));
    // A record whose name cannot be written is left out; the rest goes.
    Message bad;
    bad.flags = 0x8400;
    bad.answers.push_back(aRecord(std::string(70, 'x') + ".local", 1, 120));
    bad.answers.push_back(ptrRecord("_airplay._tcp.local", std::string(70, 'y') + ".local", 120));
    bad.answers.push_back(aRecord("ok.local", 2, 120));
    bytes = encode(bad);
    CHECK(parse(bytes.data(), bytes.size(), back) && back.answers.size() == 1 && aAddress(back.answers[0]) == 2);
  }

  // The responder on one interface, 10.0.0.5, on a clock run by hand.
  const uint32_t me = 0x0A000005, phone = 0x0A000009;
  const Iface wlan{3, "wlan0", me, 0xFFFFFF00};
  struct Seen {
    Responder::Packet p;
    Message m;
  };
  auto run = [](Responder& r, int64_t& now, int64_t untilMs) {
    std::vector<Seen> out;
    for (; now <= untilMs; now += 10)
      for (auto& p : r.due(now)) {
        Seen s{p, {}};
        if (parse(p.data.data(), p.data.size(), s.m)) out.push_back(std::move(s));
      }
    return out;
  };
  auto has = [](const std::vector<Record>& v, uint16_t type, const std::string& name) {
    for (const Record& r : v)
      if (r.type == type && sameName(r.name, name)) return &r;
    return static_cast<const Record*>(nullptr);
  };
  auto query = [](const std::string& name, uint16_t type, bool qu = false) {
    Message q;
    q.questions.push_back({name, type, kIn, qu});
    return q;
  };
  auto feed = [](Responder& r, const Message& m, uint32_t from, uint16_t port, int64_t now) {
    std::vector<uint8_t> b = encode(m);
    r.receive(b.data(), b.size(), 3, from, port, now);
  };
  const std::string inst = "Manatee._airplay._tcp.local";
  std::vector<uint8_t> txt = {11, 'd', 'e', 'v', 'i', 'c', 'e', 'i', 'd', '=', 'A', 'B'};
  {
    Responder r("manatee-test", 7);
    int64_t now = 0;
    r.setInterfaces({wlan}, now);
    int id = r.add("Manatee", "_airplay._tcp", 7000, txt, now);
    CHECK(!r.services()[0].live && r.hostName() == "manatee-test.local");
    std::vector<Seen> out = run(r, now, 3000);
    // Three probes, 250 ms apart, none asking for a unicast answer (one to
    // port 5353 could reach avahi-daemon's socket instead of ours).
    int probes = 0, announces = 0;
    for (const Seen& s : out) {
      if (!s.m.response()) {
        ++probes;
        CHECK(s.m.questions.size() == 2 && s.m.questions[0].type == kAny && s.p.to == 0 && s.p.ifindex == 3);
        CHECK(!s.m.questions[0].unicast);
        CHECK(has(s.m.authority, kSrv, inst) && has(s.m.authority, kA, "manatee-test.local"));
      } else {
        ++announces;
        const Record* srv = has(s.m.answers, kSrv, inst);
        const Record* a = has(s.m.answers, kA, "manatee-test.local");
        CHECK(has(s.m.answers, kPtr, "_airplay._tcp.local") && has(s.m.answers, kTxt, inst));
        CHECK(has(s.m.answers, kPtr, "_services._dns-sd._udp.local"));
        CHECK(srv && srvPort(*srv) == 7000 && rdataName(*srv) == "manatee-test.local" && srv->flush);
        CHECK(a && aAddress(*a) == me);
      }
    }
    CHECK(probes == 3 && announces == 2);
    CHECK(r.services()[0].live && r.hostLive());
    CHECK(r.nextAt() == INT64_MAX);

    // A query for the type: the PTR after a short wait, with the SRV, TXT
    // and address alongside.
    feed(r, query("_airplay._tcp.local", kPtr), phone, kPort, now);
    out = run(r, now, now + 200);
    CHECK(out.size() == 1 && out[0].p.to == 0);
    if (out.size() == 1) {
      CHECK(has(out[0].m.answers, kPtr, "_airplay._tcp.local"));
      CHECK(has(out[0].m.additional, kSrv, inst) && has(out[0].m.additional, kTxt, inst));
      CHECK(has(out[0].m.additional, kA, "manatee-test.local"));
    }
    // Asked again at once: not sent to the group twice in a second.
    feed(r, query("_airplay._tcp.local", kPtr), phone, kPort, now);
    CHECK(run(r, now, now + 200).empty());
    now += 1000;
    // The asker already has the PTR: nothing.
    Message known = query("_airplay._tcp.local", kPtr);
    known.answers.push_back(ptrRecord("_airplay._tcp.local", inst, 4000));
    feed(r, known, phone, kPort, now);
    CHECK(run(r, now, now + 200).empty());
    // QU: straight back to the phone.
    feed(r, query(inst, kSrv, true), phone, kPort, now);
    out = run(r, now, now);
    CHECK(out.size() == 1 && out[0].p.to == phone && out[0].p.port == kPort);
    if (out.size() == 1) CHECK(has(out[0].m.answers, kSrv, inst) && has(out[0].m.additional, kA, "manatee-test.local"));
    // A plain DNS query from another port: its ID and question back, TTL 10.
    Message legacy = query("manatee-test.local", kA);
    legacy.id = 0x1234;
    feed(r, legacy, phone, 40000, now);
    out = run(r, now, now);
    CHECK(out.size() == 1 && out[0].p.to == phone && out[0].p.port == 40000);
    if (out.size() == 1) {
      CHECK(out[0].m.id == 0x1234 && out[0].m.questions.size() == 1);
      CHECK(!out[0].m.answers.empty() && out[0].m.answers[0].ttl == 10 && !out[0].m.answers[0].flush);
    }
    // No IPv6 address: an AAAA question gets the NSEC.
    now += 1000;
    feed(r, query("manatee-test.local", kAaaa), phone, kPort, now);
    out = run(r, now, now + 200);
    CHECK(out.size() == 1 && out.size() == 1 && has(out[0].m.answers, kNsec, "manatee-test.local"));
    // Nothing for names that are not ours.
    feed(r, query("_googlecast._tcp.local", kPtr), phone, kPort, now);
    CHECK(run(r, now, now + 200).empty());

    // Another device probes for our name: defended at once.
    Message probe = query(inst, kAny);
    probe.authority.push_back(srvRecord(inst, 9000, "other.local", 120));
    feed(r, probe, phone, kPort, now);
    out = run(r, now, now);
    CHECK(out.size() == 1 && has(out[0].m.answers, kSrv, inst));

    // Another device answers with our name and its own SRV: renamed, the
    // old name said goodbye to, probed and announced again.
    Message clash;
    clash.flags = 0x8400;
    clash.answers.push_back(srvRecord(inst, 9000, "other.local", 120));
    feed(r, clash, phone, kPort, now);
    CHECK(r.services()[0].instance == "Manatee (2)" && !r.services()[0].live);
    out = run(r, now, now + 3000);
    CHECK(!out.empty() && has(out[0].m.answers, kSrv, inst) && out[0].m.answers[0].ttl == 0);
    CHECK(r.services()[0].live);
    bool announced2 = false;
    for (const Seen& s : out) announced2 |= s.m.response() && has(s.m.answers, kSrv, "Manatee (2)._airplay._tcp.local");
    CHECK(announced2);
    // Our own packets coming back are no conflict.
    Message echo;
    echo.flags = 0x8400;
    echo.answers.push_back(srvRecord("Manatee (2)._airplay._tcp.local", 7000, "manatee-test.local", 120));
    echo.answers.push_back(aRecord("manatee-test.local", me, 120));
    feed(r, echo, me, kPort, now);
    CHECK(r.services()[0].instance == "Manatee (2)" && r.hostName() == "manatee-test.local");

    // Withdrawn: goodbyes (TTL 0) for the service and the address, in one
    // packet, sent again 250 ms later.
    r.remove(id, now);
    out = run(r, now, now);
    CHECK(out.size() == 1);
    if (out.size() == 1) {
      const Record* ptr = has(out[0].m.answers, kPtr, "_airplay._tcp.local");
      const Record* a = has(out[0].m.answers, kA, "manatee-test.local");
      CHECK(ptr && ptr->ttl == 0 && rdataName(*ptr) == "Manatee (2)._airplay._tcp.local");
      CHECK(a && a->ttl == 0 && has(out[0].m.answers, kSrv, "Manatee (2)._airplay._tcp.local"));
    }
    CHECK(!r.idle() && r.services().empty());
    out = run(r, now, now + 300);
    CHECK(out.size() == 1 && r.idle());
  }
  // The host name is taken while probing: renamed, and the SRV follows.
  {
    Responder r("manatee-test", 3);
    int64_t now = 0;
    r.setInterfaces({wlan}, now);
    r.add("Manatee", "_airplay._tcp", 7000, txt, now);
    run(r, now, 300);
    Message clash;
    clash.flags = 0x8400;
    clash.answers.push_back(aRecord("manatee-test.local", 0x0A000077, 120));
    feed(r, clash, 0x0A000077, kPort, now);
    CHECK(r.hostName() == "manatee-test-2.local");
    std::vector<Seen> out = run(r, now, now + 3000);
    CHECK(r.hostLive() && r.services()[0].live);
    const Record* srv = nullptr;
    for (const Seen& s : out)
      if (s.m.response()) srv = has(s.m.answers, kSrv, inst);
    CHECK(srv && rdataName(*srv) == "manatee-test-2.local");
    // A new interface hears everything again.
    r.setInterfaces({wlan, {5, "usb0", 0xC0A80701}}, now);
    out = run(r, now, now + 100);
    bool usb = false;
    for (const Seen& s : out)
      if (s.p.ifindex == 5) {
        const Record* a = has(s.m.answers, kA, "manatee-test-2.local");
        usb |= a && aAddress(*a) == 0xC0A80701 && has(s.m.answers, kPtr, "_airplay._tcp.local");
      }
    CHECK(usb);
  }
  // Two hosts probe for one name at once: the lower records wait a second.
  {
    Responder r("manatee-test", 5);
    int64_t now = 0;
    r.setInterfaces({wlan}, now);
    r.add("Manatee", "_airplay._tcp", 7000, txt, now);
    run(r, now, 260);
    Message probe = query("manatee-test.local", kAny);
    probe.authority.push_back(aRecord("manatee-test.local", 0x0A0000FE, 120));  // higher than ours
    feed(r, probe, 0x0A0000FE, kPort, now);
    CHECK(r.nextAt() >= now + 1000);
    run(r, now, now + 900);
    CHECK(!r.hostLive());
    run(r, now, now + 2000);
    CHECK(r.hostLive() && r.hostName() == "manatee-test.local");
  }
  auto liveResponder = [&](Responder& r, int64_t& now, const std::string& name) {
    r.setInterfaces({wlan}, now);
    r.add(name, "_airplay._tcp", 7000, txt, now);
    run(r, now, now + 3000);
  };
  // Packets from outside the link are dropped: no answer, no conflict.
  {
    Responder r("manatee-test", 9);
    int64_t now = 0;
    liveResponder(r, now, "Manatee");
    feed(r, query("_airplay._tcp.local", kPtr, true), 0xC0A80505, kPort, now);
    CHECK(run(r, now, now + 200).empty());
    Message clash;
    clash.flags = 0x8400;
    clash.answers.push_back(srvRecord(inst, 9000, "other.local", 120));
    feed(r, clash, 0xC0A80505, kPort, now);
    CHECK(r.services()[0].instance == "Manatee");
    feed(r, query("_airplay._tcp.local", kPtr, true), phone, kPort, now);
    CHECK(run(r, now, now).size() == 1);
  }
  // Two interfaces on one LAN: our own probes and announcements come back
  // on the other one, and are no conflict.
  {
    Responder r("manatee-test", 11);
    int64_t now = 0;
    std::vector<Iface> two = {wlan, {4, "eth0", 0x0A000006, 0xFFFFFF00}};
    r.setInterfaces(two, now);
    r.add("Manatee", "_airplay._tcp", 7000, txt, now);
    for (; now <= 3000; now += 10)
      for (auto& p : r.due(now)) {
        const Iface& from = p.ifindex == 3 ? two[0] : two[1];
        r.receive(p.data.data(), p.data.size(), p.ifindex == 3 ? 4 : 3, from.addr, kPort, now);
      }
    CHECK(r.hostLive() && r.services()[0].live);
    CHECK(r.hostName() == "manatee-test.local" && r.services()[0].instance == "Manatee");
  }
  // No interface yet: nothing is probed or announced until one comes.
  {
    Responder r("manatee-test", 13);
    int64_t now = 0;
    r.add("Manatee", "_airplay._tcp", 7000, txt, now);
    CHECK(run(r, now, 3000).empty() && !r.services()[0].live && r.nextAt() == INT64_MAX);
    r.setInterfaces({wlan}, now);
    int probes = 0;
    for (const Seen& s : run(r, now, now + 3000)) probes += !s.m.response();
    CHECK(probes == 3 && r.services()[0].live);
  }
  // The host name taken while live: the SRV naming it is withdrawn, and the
  // service waits for the new name before it answers.
  {
    Responder r("manatee-test", 15);
    int64_t now = 0;
    liveResponder(r, now, "Manatee");
    Message clash;
    clash.flags = 0x8400;
    clash.answers.push_back(aRecord("manatee-test.local", 0x0A000077, 120));
    feed(r, clash, 0x0A000077, kPort, now);
    CHECK(r.hostName() == "manatee-test-2.local");
    std::vector<Seen> out = run(r, now, now);
    bool srvBye = false;
    for (const Seen& s : out)
      for (const Record& x : s.m.answers)
        srvBye |= x.type == kSrv && x.ttl == 0 && rdataName(x) == "manatee-test.local";
    CHECK(srvBye);
    run(r, now, now + 300);  // the goodbyes' second copy
    CHECK(!r.hostLive());
    feed(r, query("_airplay._tcp.local", kPtr, true), phone, kPort, now);
    bool answered = false;
    for (const Seen& x : run(r, now, now)) answered |= x.m.response();  // probes may be due
    CHECK(!answered);
    run(r, now, now + 3000);
    feed(r, query(inst, kSrv, true), phone, kPort, now);
    out = run(r, now, now);
    const Record* srv = out.size() == 1 ? has(out[0].m.answers, kSrv, inst) : nullptr;
    CHECK(srv && rdataName(*srv) == "manatee-test-2.local");
  }
  // A long name renamed: cut on a character boundary to fit 63 bytes.
  {
    Responder r("manatee-test", 17);
    int64_t now = 0;
    std::string longName;
    for (int k = 0; k < 31; ++k) longName += "\xC3\xA9";  // é, two bytes
    liveResponder(r, now, longName);
    Message clash;
    clash.flags = 0x8400;
    clash.answers.push_back(srvRecord(longName + "._airplay._tcp.local", 9000, "other.local", 120));
    feed(r, clash, phone, kPort, now);
    std::string renamed = r.services()[0].instance;
    CHECK(renamed.size() <= 63 && renamed.size() == 29 * 2 + 4 && renamed.substr(renamed.size() - 4) == " (2)");
    bool announced = false;
    for (const Seen& s : run(r, now, now + 3000))
      announced |= s.m.response() && has(s.m.answers, kSrv, escapeLabel(renamed) + "._airplay._tcp.local");
    CHECK(announced && r.services()[0].live);
  }

  // libdns_sd and the announcer, end to end.
  void* lib = dlopen(MANATEE_DNSSD_SHIM, RTLD_NOW | RTLD_LOCAL);
  CHECK(lib);
  if (!lib) return;
  using Reg = int32_t (*)(void**, uint32_t, uint32_t, const char*, const char*, const char*, const char*, uint16_t,
                          uint16_t, const void*, void*, void*);
  using Dealloc = void (*)(void*);
  using TxtCreate = void (*)(void*, uint16_t, void*);
  using TxtSet = int32_t (*)(void*, const char*, uint8_t, const void*);
  using TxtLen = uint16_t (*)(const void*);
  using TxtBytes = const void* (*)(const void*);
  using TxtFree = void (*)(void*);
  auto reg = reinterpret_cast<Reg>(dlsym(lib, "DNSServiceRegister"));
  auto dealloc = reinterpret_cast<Dealloc>(dlsym(lib, "DNSServiceRefDeallocate"));
  auto txtCreate = reinterpret_cast<TxtCreate>(dlsym(lib, "TXTRecordCreate"));
  auto txtSet = reinterpret_cast<TxtSet>(dlsym(lib, "TXTRecordSetValue"));
  auto txtLen = reinterpret_cast<TxtLen>(dlsym(lib, "TXTRecordGetLength"));
  auto txtBytes = reinterpret_cast<TxtBytes>(dlsym(lib, "TXTRecordGetBytesPtr"));
  auto txtFree = reinterpret_cast<TxtFree>(dlsym(lib, "TXTRecordDeallocate"));
  CHECK(reg && dealloc && txtCreate && txtSet && txtLen && txtBytes && txtFree);
  if (!(reg && dealloc && txtCreate && txtSet && txtLen && txtBytes && txtFree)) return;
  // The TXT helpers, as UxPlay uses them: a key set twice keeps the last.
  alignas(8) char rec[16];
  txtCreate(rec, 0, nullptr);
  CHECK(txtLen(rec) == 0);
  CHECK(txtSet(rec, "sf", 3, "0x4") == 0);
  CHECK(txtSet(rec, "pw", 5, "false") == 0);
  CHECK(txtSet(rec, "SF", 3, "0x8") == 0);
  CHECK(txtSet(rec, "flag", 0, nullptr) == 0);
  CHECK(txtSet(rec, "a=b", 1, "x") != 0);
  std::string bytes(static_cast<const char*>(txtBytes(rec)), txtLen(rec));
  CHECK(bytes == std::string("\x08pw=false\x06SF=0x8\x04" "flag", 21));
  std::vector<uint8_t> uxTxt(bytes.begin(), bytes.end());
  // A caller's own buffer that fills up.
  char small[8];
  alignas(8) char rec2[16];
  txtCreate(rec2, sizeof small, small);
  CHECK(txtSet(rec2, "ab", 3, "123") == 0 && txtSet(rec2, "c", 3, "456") != 0);
  // A value too big for it fails and keeps the old one.
  CHECK(txtSet(rec2, "ab", 5, "12345") != 0);
  CHECK(std::string(static_cast<const char*>(txtBytes(rec2)), txtLen(rec2)) == "\x06" "ab=123");
  txtFree(rec2);

  // No app to talk to: the error UxPlay reports as "No DNS-SD Server found".
  ::unsetenv(MANATEE_DNSSD_ENV);
  void* ref = nullptr;
  CHECK(reg(&ref, 0, 0, "Manatee", "_airplay._tcp", nullptr, nullptr, htons(7000), 0, nullptr, nullptr, nullptr) ==
        -65537);
  CHECK(ref == nullptr);

  // A process that registers and exits, forked now while this test has no
  // other threads; it waits for the socket name on a pipe.
  int toChild[2];
  CHECK(::pipe(toChild) == 0);
  pid_t pid = fork();
  if (pid == 0) {
    ::close(toChild[1]);
    char name[128] = {};
    ssize_t n = ::read(toChild[0], name, sizeof name - 1);
    if (n > 0) {
      ::setenv(MANATEE_DNSSD_ENV, name, 1);
      void* r2 = nullptr;
      reg(&r2, 0, 0, "Child", "_airplay._tcp", nullptr, nullptr, htons(7000), 0, nullptr, nullptr, nullptr);
      ::usleep(200000);
    }
    _exit(0);
  }
  ::close(toChild[0]);
  std::mutex mu;
  std::vector<Message> sent;
  media::MdnsAnnouncer::Options o;
  o.hostLabel = "manatee-e2e";
  o.interfaces = [&] { return std::vector<Iface>{wlan}; };
  o.send = [&](const Responder::Packet& p) {
    Message m;
    if (!parse(p.data.data(), p.data.size(), m)) return;
    std::lock_guard<std::mutex> lock(mu);
    sent.push_back(std::move(m));
  };
  auto waitUntil = [](const std::function<bool()>& f, int ms) {
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!f() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return f();
  };
  auto sentHas = [&](uint16_t type, const std::string& name, bool goodbye) {
    std::lock_guard<std::mutex> lock(mu);
    for (const Message& m : sent)
      for (const Record& r : m.answers)
        if (r.type == type && sameName(r.name, name) && (r.ttl == 0) == goodbye) return true;
    return false;
  };
  {
    media::MdnsAnnouncer an(o);
    std::string err;
    CHECK(an.open(&err));
    ::setenv(MANATEE_DNSSD_ENV, an.socketName().c_str(), 1);
    void* raop = nullptr;
    CHECK(reg(&raop, 0, 0, "AABBCCDDEEFF@Manatee", "_raop._tcp", nullptr, nullptr, htons(7000), uint16_t(uxTxt.size()),
              uxTxt.data(), nullptr, nullptr) == 0);
    CHECK(reg(&ref, 0, 0, "Manatee", "_airplay._tcp", "local.", nullptr, htons(7100), uint16_t(uxTxt.size()),
              uxTxt.data(), nullptr, nullptr) == 0);
    CHECK(ref && raop);
    auto liveCount = [&] {
      int n = 0;
      for (auto& s : an.services()) n += s.live;
      return n;
    };
    CHECK(waitUntil([&] { return liveCount() == 2; }, 3000));
    CHECK(an.hostName() == "manatee-e2e.local");
    CHECK(waitUntil([&] { return sentHas(kSrv, "Manatee._airplay._tcp.local", false); }, 1000));
    CHECK(sentHas(kPtr, "_raop._tcp.local", false));
    {
      std::lock_guard<std::mutex> lock(mu);
      const Record* t = nullptr;
      const Record* s = nullptr;
      for (const Message& m : sent) {
        if (!t) t = has(m.answers, kTxt, "Manatee._airplay._tcp.local");
        if (!s) s = has(m.answers, kSrv, "Manatee._airplay._tcp.local");
      }
      CHECK(t && (txtItems(*t) == std::vector<std::string>{"pw=false", "SF=0x8", "flag"}));
      CHECK(s && srvPort(*s) == 7100 && rdataName(*s) == "manatee-e2e.local");
    }
    // A phone asks; the answer comes through the announcer's thread.
    {
      std::lock_guard<std::mutex> lock(mu);
      sent.clear();
    }
    an.receive(encode(query("_raop._tcp.local", kPtr, true)), 3, phone, kPort);
    CHECK(waitUntil([&] { return sentHas(kPtr, "_raop._tcp.local", false); }, 1000));
    // Deallocate withdraws one; the other stays.
    dealloc(ref);
    ref = nullptr;
    CHECK(waitUntil([&] { return an.services().size() == 1; }, 1000));
    CHECK(waitUntil([&] { return sentHas(kPtr, "_airplay._tcp.local", true); }, 1000));
    // UxPlay ended: everything goes.
    an.withdrawAll();
    CHECK(an.services().empty());
    CHECK(waitUntil([&] { return sentHas(kPtr, "_raop._tcp.local", true); }, 1000));
    dealloc(raop);
    // A process that exits closes its connection: withdrawn too.
    CHECK(::write(toChild[1], an.socketName().data(), an.socketName().size()) > 0);
    CHECK(waitUntil([&] { return an.services().size() == 1; }, 2000));
    int st = 0;
    waitpid(pid, &st, 0);
    pid = -1;
    CHECK(waitUntil([&] { return an.services().empty(); }, 2000));
    // At most eight connections at once: the ninth is closed.
    std::vector<int> conns;
    for (int k = 0; k < 9; ++k) {
      int s = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
      sockaddr_un a{};
      a.sun_family = AF_UNIX;
      std::memcpy(a.sun_path + 1, an.socketName().data(), an.socketName().size());
      CHECK(::connect(s, reinterpret_cast<sockaddr*>(&a),
                      socklen_t(offsetof(sockaddr_un, sun_path) + 1 + an.socketName().size())) == 0);
      conns.push_back(s);
    }
    pollfd last{conns.back(), POLLIN, 0};
    char b;
    CHECK(::poll(&last, 1, 2000) == 1 && ::recv(conns.back(), &b, 1, 0) == 0);
    pollfd first{conns.front(), POLLIN, 0};
    CHECK(::poll(&first, 1, 100) == 0);  // still open
    for (int s : conns) ::close(s);
    ::unsetenv(MANATEE_DNSSD_ENV);
  }
  ::close(toChild[1]);
  if (pid > 0) waitpid(pid, nullptr, 0);
  txtFree(rec);
  dlclose(lib);
}

// ---------------------------------------------------------------- media buttons

// A bus of the test's own, so nothing reaches the desktop's buses.
struct PrivateBus {
  std::string dir, address;
  ChildProcess daemon;
  explicit PrivateBus(const std::string& d) : dir(d), address("unix:path=" + d + "/bus") {
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/bus.conf")
        << "<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\"\n"
           " \"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n"
           "<busconfig><listen>"
        << address
        << "</listen><auth>EXTERNAL</auth><policy context=\"default\"><allow send_destination=\"*\" eavesdrop=\"true\"/>"
           "<allow eavesdrop=\"true\"/><allow own=\"*\"/></policy></busconfig>\n";
  }
  bool start(const std::string& program) {
    ::unlink((dir + "/bus").c_str());
    std::string err;
    if (!daemon.start({program, "--nofork", "--nopidfile", "--config-file=" + dir + "/bus.conf"}, {}, &err)) return false;
    for (int i = 0; i < 200 && daemon.running(); ++i) {
      daemon.read([](const std::string& l) { std::printf("dbus-daemon: %s\n", l.c_str()); });
      if (std::filesystem::exists(dir + "/bus")) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  }
  void stop() { daemon.stop(1000); }
};

// A value as text, dicts as "{key=value,...}" in their order.
static std::string busText(DBusMessageIter* it) {
  int t = dbus_message_iter_get_arg_type(it);
  if (t == DBUS_TYPE_STRING || t == DBUS_TYPE_OBJECT_PATH) {
    const char* s;
    dbus_message_iter_get_basic(it, &s);
    return s;
  }
  if (t == DBUS_TYPE_BOOLEAN) {
    dbus_bool_t b;
    dbus_message_iter_get_basic(it, &b);
    return b ? "true" : "false";
  }
  if (t == DBUS_TYPE_INT64) {
    dbus_int64_t v;
    dbus_message_iter_get_basic(it, &v);
    return std::to_string(v);
  }
  if (t == DBUS_TYPE_DOUBLE) {
    double d;
    dbus_message_iter_get_basic(it, &d);
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", d);
    return b;
  }
  DBusMessageIter in;
  if (t == DBUS_TYPE_VARIANT) {
    dbus_message_iter_recurse(it, &in);
    return busText(&in);
  }
  if (t == DBUS_TYPE_ARRAY) {
    std::string out = "{";
    for (dbus_message_iter_recurse(it, &in); dbus_message_iter_get_arg_type(&in) != DBUS_TYPE_INVALID;
         dbus_message_iter_next(&in)) {
      if (out.size() > 1) out += ",";
      if (dbus_message_iter_get_arg_type(&in) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter e;
        dbus_message_iter_recurse(&in, &e);
        out += busText(&e) + "=";
        dbus_message_iter_next(&e);
        out += busText(&e);
      } else {
        out += busText(&in);
      }
    }
    return out + "}";
  }
  return "?";
}

static std::string busArgs(DBusMessage* m) {
  DBusMessageIter it;
  std::string out;
  if (dbus_message_iter_init(m, &it)) do {
      out += (out.empty() ? "" : " ") + busText(&it);
    } while (dbus_message_iter_next(&it));
  return out;
}

// Another program on a private bus: a client that calls the player and
// hears its signals, or a stand-in for bluetoothd with adapters at `adapters`.
struct BusPeer {
  DBusConnection* c = nullptr;
  std::vector<std::string> adapters;
  std::string refuse;                    // an adapter that takes no player
  std::vector<std::string> registered;   // "adapter sender path {properties}"
  std::vector<std::string> signals;      // "Member args" from the player's object
  std::string player;                    // the unique name that registered

  explicit BusPeer(const std::string& address) {
    DBusError e = DBUS_ERROR_INIT;
    c = dbus_connection_open_private(address.c_str(), &e);
    if (c && !dbus_bus_register(c, &e)) close();
    dbus_error_free(&e);
    if (!c) return;
    dbus_connection_set_exit_on_disconnect(c, FALSE);
    dbus_connection_add_filter(c, filter, this, nullptr);
    dbus_bus_add_match(c, "type='signal',path='/org/mpris/MediaPlayer2'", nullptr);
    dbus_connection_flush(c);
  }
  ~BusPeer() { close(); }
  void close() {
    if (!c) return;
    dbus_connection_close(c);
    dbus_connection_unref(c);
    c = nullptr;
  }
  bool own(const char* name) {
    return dbus_bus_request_name(c, name, DBUS_NAME_FLAG_DO_NOT_QUEUE, nullptr) == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER;
  }
  bool has(const std::string& name) { return dbus_bus_name_has_owner(c, name.c_str(), nullptr); }
  bool pump(const std::function<bool()>& done, int ms) {
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!done()) {
      if (std::chrono::steady_clock::now() > end) return false;
      dbus_connection_read_write_dispatch(c, 10);
    }
    return true;
  }
  // The answer as text, or the error's name.
  std::string call(const std::string& to, const char* iface, const char* member,
                   const std::function<void(DBusMessage*)>& args = {}) {
    DBusMessage* m = dbus_message_new_method_call(to.c_str(), "/org/mpris/MediaPlayer2", iface, member);
    if (args) args(m);
    DBusError e = DBUS_ERROR_INIT;
    DBusMessage* r = dbus_connection_send_with_reply_and_block(c, m, 2000, &e);
    dbus_message_unref(m);
    std::string out = r ? busArgs(r) : e.name ? e.name : "?";
    if (r) dbus_message_unref(r);
    dbus_error_free(&e);
    return out;
  }
  std::string get(const std::string& to, const char* name) {
    return call(to, "org.freedesktop.DBus.Properties", "Get", [&](DBusMessage* m) {
      const char* i = "org.mpris.MediaPlayer2.Player";
      dbus_message_append_args(m, DBUS_TYPE_STRING, &i, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
    });
  }
  std::string setNumber(const std::string& to, const char* name, double d) {
    return call(to, "org.freedesktop.DBus.Properties", "Set", [&](DBusMessage* m) {
      const char* i = "org.mpris.MediaPlayer2.Player";
      DBusMessageIter it, v;
      dbus_message_iter_init_append(m, &it);
      dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &i);
      dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &name);
      dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "d", &v);
      dbus_message_iter_append_basic(&v, DBUS_TYPE_DOUBLE, &d);
      dbus_message_iter_close_container(&it, &v);
    });
  }
  // As bluetoothd does it: no answer wanted.
  void press(const char* member) {
    DBusMessage* m = dbus_message_new_method_call(player.c_str(), "/org/mpris/MediaPlayer2",
                                                  "org.mpris.MediaPlayer2.Player", member);
    dbus_message_set_no_reply(m, TRUE);
    dbus_connection_send(c, m, nullptr);
    dbus_message_unref(m);
    dbus_connection_flush(c);
  }

  static void appendInterfaces(DBusMessageIter* it, const char* iface) {
    DBusMessageIter d, e, props;
    dbus_message_iter_open_container(it, DBUS_TYPE_ARRAY, "{sa{sv}}", &d);
    for (const char* n : {"org.bluez.Adapter1", iface}) {
      dbus_message_iter_open_container(&d, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
      dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &n);
      dbus_message_iter_open_container(&e, DBUS_TYPE_ARRAY, "{sv}", &props);
      dbus_message_iter_close_container(&e, &props);
      dbus_message_iter_close_container(&d, &e);
    }
    dbus_message_iter_close_container(it, &d);
  }
  void addAdapter(const char* path) {
    adapters.push_back(path);
    DBusMessage* m = dbus_message_new_signal("/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded");
    DBusMessageIter it;
    dbus_message_iter_init_append(m, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_OBJECT_PATH, &path);
    appendInterfaces(&it, "org.bluez.Media1");
    dbus_connection_send(c, m, nullptr);
    dbus_message_unref(m);
  }
  void removeAdapter(const char* path) {
    std::erase(adapters, path);
    DBusMessage* m = dbus_message_new_signal("/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved");
    const char* names[] = {"org.bluez.Adapter1", "org.bluez.Media1"};
    const char** p = names;
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &p, 2,
                             DBUS_TYPE_INVALID);
    dbus_connection_send(c, m, nullptr);
    dbus_message_unref(m);
  }

  static DBusHandlerResult filter(DBusConnection* c, DBusMessage* m, void* self) {
    BusPeer* p = static_cast<BusPeer*>(self);
    const char* path = dbus_message_get_path(m);
    if (dbus_message_get_type(m) == DBUS_MESSAGE_TYPE_SIGNAL) {
      if (path && std::string(path) == "/org/mpris/MediaPlayer2")
        p->signals.push_back(std::string(dbus_message_get_member(m)) + " " + busArgs(m));
      return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    DBusMessage* r = nullptr;
    if (dbus_message_is_method_call(m, "org.freedesktop.DBus.ObjectManager", "GetManagedObjects")) {
      r = dbus_message_new_method_return(m);
      DBusMessageIter it, d, e;
      dbus_message_iter_init_append(r, &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{oa{sa{sv}}}", &d);
      auto object = [&](const char* o, const char* iface) {
        dbus_message_iter_open_container(&d, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
        dbus_message_iter_append_basic(&e, DBUS_TYPE_OBJECT_PATH, &o);
        appendInterfaces(&e, iface);
        dbus_message_iter_close_container(&d, &e);
      };
      object("/org/bluez", "org.bluez.AgentManager1");  // not an adapter
      for (auto& a : p->adapters) object(a.c_str(), "org.bluez.Media1");
      dbus_message_iter_close_container(&it, &d);
    } else if (dbus_message_is_method_call(m, "org.bluez.Media1", "RegisterPlayer")) {
      p->player = dbus_message_get_sender(m);
      if (p->refuse == path) {
        r = dbus_message_new_error(m, "org.bluez.Error.NotSupported", "no");
      } else {
        p->registered.push_back(std::string(path) + " " + dbus_message_get_signature(m) + " " + busArgs(m));
        r = dbus_message_new_method_return(m);
      }
    }
    if (!r) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_connection_send(c, r, nullptr);
    dbus_message_unref(r);
    return DBUS_HANDLER_RESULT_HANDLED;
  }
};

static void testMpris() {
  using media::Mpris;
  using media::mpris::Command;
  using media::mpris::State;
  using media::mpris::Status;
  const char* path = std::getenv("PATH");
  std::string daemon = findOnPath("dbus-daemon", path ? path : "");
  if (daemon.empty()) {
    std::printf("SKIP media buttons: no dbus-daemon\n");
    return;
  }
  std::string dir = std::filesystem::temp_directory_path() / ("manatee-bus-" + std::to_string(::getpid()));
  PrivateBus session(dir + "/session"), system(dir + "/system");
  if (!session.start(daemon) || !system.start(daemon)) {
    CHECK(!"dbus-daemon did not start");
    return;
  }
  struct sigaction pipeWas {}, pipeNow {};
  sigaction(SIGPIPE, nullptr, &pipeWas);

  std::mutex mu;
  std::vector<Command> got;
  auto options = [&](bool onSession, bool onSystem) {
    Mpris::Options o;
    if (onSession) o.sessionBus = session.address;
    if (onSystem) o.systemBus = system.address;
    o.onCommand = [&](const Command& c) {
      std::lock_guard<std::mutex> lock(mu);
      got.push_back(c);
    };
    o.retryMs = 50;
    o.maxRetryMs = 200;
    return o;
  };
  auto count = [&] {
    std::lock_guard<std::mutex> lock(mu);
    return got.size();
  };
  auto last = [&] {
    std::lock_guard<std::mutex> lock(mu);
    return got.empty() ? Command{} : got.back();
  };
  auto msSince = [](std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
  };
  const std::string name = "org.mpris.MediaPlayer2.manatee";
  const char* player = "org.mpris.MediaPlayer2.Player";
  State film;
  film.status = Status::Playing;
  film.key = "secret-item-id";
  film.title = "The Film";
  film.artist = "The Show";
  film.length = 100;
  film.position = 0;
  film.canPlay = film.canPause = film.canPrevious = film.canSeek = true;

  // The session bus.
  {
    Mpris m(options(true, false));
    BusPeer peer(session.address);
    CHECK(peer.c);
    if (!peer.c) return;
    CHECK(peer.pump([&] { return peer.has(name); }, 3000));
    CHECK(peer.get(name, "PlaybackStatus") == "Stopped");
    CHECK(peer.get(name, "Metadata") == "{}");
    CHECK(peer.get(name, "CanGoNext") == "false" && peer.get(name, "CanControl") == "true");
    CHECK(peer.get(name, "Nonsense") == "org.freedesktop.DBus.Error.UnknownProperty");
    auto all = [&](const char* iface) {
      return peer.call(name, "org.freedesktop.DBus.Properties", "GetAll",
                       [&](DBusMessage* q) { dbus_message_append_args(q, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID); });
    };
    CHECK(all("org.mpris.MediaPlayer2") ==
          "{CanQuit=false,CanRaise=false,HasTrackList=false,Identity=Manatee,DesktopEntry=manatee,"
          "SupportedUriSchemes={},SupportedMimeTypes={}}");
    CHECK(all("no.such.Interface") == "org.freedesktop.DBus.Error.UnknownInterface");
    CHECK(peer.call(name, "org.freedesktop.DBus.Introspectable", "Introspect").find("SetPosition") != std::string::npos);

    // Something plays: one signal with what changed, and no id or jump.
    m.setState(film);
    CHECK(peer.pump([&] { return !peer.signals.empty(); }, 2000));
    CHECK(peer.signals[0] ==
          "PropertiesChanged org.mpris.MediaPlayer2.Player {PlaybackStatus=Playing,Metadata={mpris:trackid="
          "/manatee/track/1,xesam:title=The Film,xesam:artist={The Show},mpris:length=100000000},CanGoPrevious=true,"
          "CanPlay=true,CanPause=true,CanSeek=true} {}");
    CHECK(all(player).find("secret") == std::string::npos);
    CHECK(all(player).find("Position=0,Rate=1.00") != std::string::npos);
    // Playing on is no change, but the position can be asked for.
    peer.signals.clear();
    auto began = std::chrono::steady_clock::now();
    for (int i = 0; i < 15; ++i) {
      film.position = msSince(began) / 1000;
      m.setState(film);
      peer.pump([] { return false; }, 10);
    }
    CHECK(peer.signals.empty());
    CHECK(peer.get(name, "Position") == std::to_string(std::llround(film.position * 1e6)));
    // A jump is told once.
    film.position = 60;
    m.setState(film);
    m.setState(film);
    CHECK(peer.pump([&] { return !peer.signals.empty(); }, 2000));
    peer.pump([] { return false; }, 50);
    CHECK(peer.signals.size() == 1 && peer.signals[0] == "Seeked 60000000");
    // Paused: the status alone, and time standing still is no jump.
    peer.signals.clear();
    film.status = Status::Paused;
    m.setState(film);
    CHECK(peer.pump([&] { return !peer.signals.empty(); }, 2000));
    CHECK(peer.signals[0] == "PropertiesChanged org.mpris.MediaPlayer2.Player {PlaybackStatus=Paused} {}");
    peer.pump([] { return false; }, 1200);
    m.setState(film);
    peer.pump([] { return false; }, 50);
    CHECK(peer.signals.size() == 1);

    // Buttons.
    const std::pair<const char*, Command::Kind> buttons[] = {
        {"Play", Command::Play}, {"Pause", Command::Pause}, {"PlayPause", Command::PlayPause},
        {"Stop", Command::Stop}, {"Next", Command::Next},   {"Previous", Command::Previous}};
    for (auto& [n, kind] : buttons) {
      size_t was = count();
      CHECK(peer.call(name, player, n).empty());
      CHECK(count() == was + 1 && last().kind == kind);
    }
    auto seek = [&](dbus_int64_t by) {
      return peer.call(name, player, "Seek",
                       [&](DBusMessage* q) { dbus_message_append_args(q, DBUS_TYPE_INT64, &by, DBUS_TYPE_INVALID); });
    };
    CHECK(seek(-5000000).empty() && last().kind == Command::Seek && last().value == -5);
    CHECK(peer.call(name, player, "Seek") == "org.freedesktop.DBus.Error.InvalidArgs");
    auto moveTo = [&](const char* track, dbus_int64_t to) {
      size_t was = count();
      peer.call(name, player, "SetPosition", [&](DBusMessage* q) {
        dbus_message_append_args(q, DBUS_TYPE_OBJECT_PATH, &track, DBUS_TYPE_INT64, &to, DBUS_TYPE_INVALID);
      });
      return count() == was + 1 && last().kind == Command::SetPosition && last().value == double(to) / 1e6;
    };
    CHECK(moveTo("/manatee/track/1", 30000000));
    CHECK(!moveTo("/manatee/track/9", 30000000));   // another video
    CHECK(!moveTo("/manatee/track/1", 130000000));  // past the end
    CHECK(!moveTo("/manatee/track/1", -1));
    CHECK(peer.setNumber(name, "Volume", 0.4).empty() && last().kind == Command::Volume && last().value == 0.4);
    CHECK(peer.setNumber(name, "Position", 1) == "org.freedesktop.DBus.Error.PropertyReadOnly");
    CHECK(peer.call(name, player, "Dance") == "org.freedesktop.DBus.Error.UnknownMethod");

    // The next video, its position not known yet, with a name that is not
    // UTF-8 (libdbus would end the process).
    peer.signals.clear();
    film.key = "another";
    film.title = "Caf\xE9 \xC3\xA9";
    film.artist.clear();
    film.length = 0;
    film.position = -1;
    m.setState(film);
    CHECK(peer.pump([&] { return !peer.signals.empty(); }, 2000));
    CHECK(peer.signals[0] == "PropertiesChanged org.mpris.MediaPlayer2.Player {Metadata={mpris:trackid="
                             "/manatee/track/2,xesam:title=Caf? \xC3\xA9}} {}");
    // Resumed at 50 s: the length, then where it is.
    peer.signals.clear();
    film.length = 100;
    film.position = 50;
    m.setState(film);
    CHECK(peer.pump([&] { return peer.signals.size() >= 2; }, 2000));
    CHECK(peer.signals.size() == 2 && peer.signals[1] == "Seeked 50000000");
    m.setState({});
    CHECK(peer.pump([&] { return peer.get(name, "PlaybackStatus") == "Stopped"; }, 2000));
    CHECK(peer.get(name, "Metadata") == "{}");

    // A second copy takes a name of its own.
    Mpris second(options(true, false));
    CHECK(peer.pump([&] { return peer.has(name + ".instance" + std::to_string(::getpid())); }, 3000));
  }

  // BlueZ, not running at first.
  film = State{};
  film.status = Status::Playing;
  film.key = "a";
  film.title = "The Film";
  film.length = 100;
  film.position = 40;
  film.canPlay = film.canPause = true;
  {
    Mpris m(options(false, true));
    m.setState(film);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    auto bluez = std::make_unique<BusPeer>(system.address);
    bluez->adapters = {"/org/bluez/hci1", "/org/bluez/hci2", "/org/bluez/hci7"};
    bluez->refuse = "/org/bluez/hci2";
    CHECK(bluez->own("org.bluez"));
    CHECK(bluez->pump([&] { return bluez->registered.size() >= 2; }, 3000));
    // Every adapter that takes one, with the properties BlueZ reads, the
    // position after the metadata (which sets it to 0 there).
    CHECK(bluez->registered.size() == 2 && bluez->registered[1].rfind("/org/bluez/hci7 oa{sv} ", 0) == 0);
    CHECK(bluez->registered[0] ==
          "/org/bluez/hci1 oa{sv} /org/mpris/MediaPlayer2 {Identity=Manatee,PlaybackStatus=Playing,Metadata={"
          "mpris:trackid=/manatee/track/1,xesam:title=The Film,mpris:length=100000000},Position=40000000,Rate=1.00,"
          "MinimumRate=1.00,MaximumRate=1.00,Volume=1.00,CanGoNext=false,CanGoPrevious=false,CanPlay=true,"
          "CanPause=true,CanSeek=false,CanControl=true}");
    // Buttons, and the status back to the headphones.
    size_t was = count();
    bluez->press("Pause");
    CHECK(bluez->pump([&] { return count() == was + 1; }, 2000) && last().kind == Command::Pause);
    film.status = Status::Paused;
    m.setState(film);
    CHECK(bluez->pump([&] { return !bluez->signals.empty(); }, 2000));
    CHECK(bluez->signals[0] == "PropertiesChanged org.mpris.MediaPlayer2.Player {PlaybackStatus=Paused} {}");
    bluez->press("Play");
    CHECK(bluez->pump([&] { return count() == was + 2; }, 2000) && last().kind == Command::Play);
    // An adapter plugged in, out and in again.
    bluez->addAdapter("/org/bluez/hci9");
    CHECK(bluez->pump([&] { return bluez->registered.size() == 3; }, 2000));
    CHECK(bluez->registered.back().rfind("/org/bluez/hci9 ", 0) == 0);
    bluez->removeAdapter("/org/bluez/hci9");
    bluez->addAdapter("/org/bluez/hci9");
    CHECK(bluez->pump([&] { return bluez->registered.size() == 4; }, 2000));
    // bluetoothd restarts: registered again, with the state as it is now.
    bluez.reset();
    film.canNext = true;
    m.setState(film);
    bluez = std::make_unique<BusPeer>(system.address);
    bluez->adapters = {"/org/bluez/hci0"};
    CHECK(bluez->own("org.bluez"));
    CHECK(bluez->pump([&] { return bluez->registered.size() == 1; }, 3000));
    CHECK(bluez->registered[0].find("PlaybackStatus=Paused") != std::string::npos &&
          bluez->registered[0].find("CanGoNext=true") != std::string::npos);
    // The whole bus goes and comes back.
    system.stop();
    bluez.reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK(system.start(daemon));
    bluez = std::make_unique<BusPeer>(system.address);
    bluez->adapters = {"/org/bluez/hci0"};
    CHECK(bluez->c && bluez->own("org.bluez"));
    CHECK(bluez->pump([&] { return bluez->registered.size() == 1; }, 3000));
    was = count();
    bluez->press("PlayPause");
    CHECK(bluez->pump([&] { return count() == was + 1; }, 2000));
  }

  // No bus at all, and a bus that takes the connection and says nothing:
  // the state still goes in at once and quitting does not wait.
  {
    std::string stuck = dir + "/stuck";
    int s = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    std::snprintf(a.sun_path, sizeof a.sun_path, "%s", stuck.c_str());
    CHECK(::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 && ::listen(s, 4) == 0);
    Mpris::Options o = options(false, false);
    o.sessionBus = "unix:path=" + dir + "/missing";
    o.systemBus = "unix:path=" + stuck;
    o.helloMs = 50;
    auto began = std::chrono::steady_clock::now();
    {
      Mpris m(o);
      m.setState(film);
      CHECK(msSince(began) < 100);
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      began = std::chrono::steady_clock::now();
    }
    CHECK(msSince(began) < 500);
    ::close(s);
    Mpris none(options(false, false));
    none.setState(film);
  }
  sigaction(SIGPIPE, nullptr, &pipeNow);
  CHECK(pipeNow.sa_handler == pipeWas.sa_handler);
  session.stop();
  system.stop();
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

int main() {
  testFocusFade();
  testServerAddresses();
  testInputAndPlaybackRules();
  testStabilizer();
  testPinned();
  testEnvironments();
  testAccents();
  testStyles();
  testFacing();
  testSidePanel();
  testMove();
  testMoveFacesHead();
  testEyeCenter();
  testHoldButton();
  testResize();
  testScreenSizeLimits();
  testUnderCornerMirror();
  testHandles();
  testOverlayCards();
  testRotate();
  testCurvedHit();
  testRecenter();
  testConfig();
  testFocus();
  testDragScroll();
  testJellyfinMapping();
  testDetailMapping();
  testRepositoryCache();
  testVirtualList();
  testStoreMigration();
  testVolumes();
  testLocalFiles();
  testStillShape();
  testStillCache();
  testMakeStill();
  testOldName();
  testDownloads();
  testSync();
  testOpenPlayback();
  testReportOrder();
  testResumeRule();
  testSeerrMapping();
  testRequestStates();
  testSearchMerge();
  testTracks();
  testLayoutNames();
  testLayoutResolve();
  testLayoutRects();
  testLayoutStore();
  testSphereView();
  testBrowserStack();
  testWebMedia();
  testWebStore();
  testDirectDownload();
  testLookupUrl();
  testBackground();
#if MANATEE_YOUTUBE
  testInnertube();
#endif
#if MANATEE_YOUTUBE
  testVideoQualities();
#endif
#if MANATEE_YOUTUBE
  testComments();
#endif
#if MANATEE_YOUTUBE
  testYoutubeQueue();
#endif
  testWebDownloadSize();
#if MANATEE_YOUTUBE
  testYoutubeRepository();
#endif
#if MANATEE_YOUTUBE
  testSavedComments();
#endif
#if MANATEE_YOUTUBE
  testTvLayouts();
#endif
#if MANATEE_YOUTUBE
  testYoutubeAuth();
#endif
#if MANATEE_YOUTUBE
  testYoutubeSignedIn();
#endif
  testQr();
#if MANATEE_YOUTUBE
  testCookiesFallback();
#endif
#if MANATEE_YOUTUBE
  testLoungeMessages();
#endif
#if MANATEE_YOUTUBE
  testLoungeSession();
#endif
  testJellyfinRemoteMessages();
  testJellyfinRemoteSession();
  testAirplay();
  testMdns();
  testMpris();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
