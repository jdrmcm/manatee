#include "app/script.h"

#include <cstdlib>

#include "ui/keyboard.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "app/app.h"
#include "core/log.h"
#include "media/media_url.h"
#if MANATEE_YOUTUBE
#include "media/youtube_repository.h"
#endif

#include <nlohmann/json.hpp>

namespace mt {

bool ScriptRunner::parse(const std::string& text) {
  std::string norm = text;
  for (char& c : norm)
    if (c == ';') c = '\n';
  std::stringstream lines(norm);
  std::string line;
  while (std::getline(lines, line)) {
    std::stringstream ws(line);
    Cmd c;
    if (!(ws >> c.op) || c.op[0] == '#') continue;
    std::string a;
    while (ws >> a) c.args.push_back(a);
    cmds_.push_back(std::move(c));
  }
  return true;
}

double ScriptRunner::timeout(double now) const {
  if (!active()) return 1e9;
  if (moving_ || waitingLoad_ || sampling_ || waitingIdle_) return 0.01;
  if (waitingDownloads_ || waitingTools_ || waitingCast_ != -100 || !waitingJf_.empty() || !waitingAirplay_.empty())
    return 0.1;
  return std::max(0.0, waitUntil_ - now);
}

static bool keyByName(const std::string& n, NavKey& k) {
  static const std::pair<const char*, NavKey> map[] = {
      {"up", NavKey::Up}, {"down", NavKey::Down}, {"left", NavKey::Left}, {"right", NavKey::Right},
      {"accept", NavKey::Accept}, {"back", NavKey::Back}, {"menu", NavKey::Menu},
      {"recenter", NavKey::Recenter}, {"playpause", NavKey::PlayPause},
      {"tilt", NavKey::RayTilt}};
  for (auto& [name, key] : map)
    if (n == name) {
      k = key;
      return true;
    }
  return false;
}

void ScriptRunner::step(double now, ScriptHost& host) {
  App& app = host.scriptApp();
  if (sampling_) {
    avsyncMax_ = std::max(avsyncMax_, std::fabs(app.video().stats().avsync));
  }
  if (moving_) {
    double t = moveDur_ > 0 ? std::min(1.0, (now - moveStart_) / moveDur_) : 1.0;
    float e = float(t * t * (3 - 2 * t));
    cur_[0] = from_[0] + (to_[0] - from_[0]) * e;
    cur_[1] = from_[1] + (to_[1] - from_[1]) * e;
    host.scriptPoint(cur_[0], cur_[1]);
    if (t < 1.0) return;
    moving_ = false;
  }
  if (waitingLoad_) {
    const PlayerState& s = app.video().state();
    if (!s.error.empty()) {
      LOGE("script: load failed");
      host.scriptQuit();
      return;
    }
    if (!(s.loaded && s.videoWidth > 0 && s.duration > 0)) return;
    waitingLoad_ = false;
  }
  if (waitingIdle_) {
    // Idle (no loads, no animation) for a moment, or give up at the deadline.
    if (app.idle()) {
      if (idleSince_ < 0) idleSince_ = now;
    } else {
      idleSince_ = -1;
    }
    if ((idleSince_ >= 0 && now - idleSince_ >= 0.3) || now >= idleDeadline_) {
      if (now >= idleDeadline_) LOGW("script: wait-idle timed out");
      waitingIdle_ = false;
    } else {
      return;
    }
  }
  if (waitingDownloads_) {
    if (app.downloadsIdle() || now >= downloadsDeadline_) {
      if (now >= downloadsDeadline_) LOGW("script: wait-downloads timed out");
      waitingDownloads_ = false;
    } else {
      return;
    }
  }
#if MANATEE_YOUTUBE
  if (waitingTools_) {
    media::MediaTools* t = app.mediaTools();
    media::ToolsStatus st = t ? t->status() : media::ToolsStatus{};
    if ((!st.checking && !st.updating) || now >= toolsDeadline_) {
      if (now >= toolsDeadline_) LOGW("script: wait-tools timed out");
      waitingTools_ = false;
    } else {
      return;
    }
  }
  if (waitingCast_ != -100) {
    if (app.scriptCastState() == waitingCast_ || now >= castDeadline_) {
      if (now >= castDeadline_) LOGW("script: wait-cast timed out");
      waitingCast_ = -100;
    } else {
      return;
    }
  }
#endif
  if (!waitingJf_.empty()) {
    if (app.scriptJellyfinCastIs(waitingJf_) || now >= jfDeadline_) {
      if (now >= jfDeadline_) LOGW("script: wait-jf timed out");
      waitingJf_.clear();
    } else {
      return;
    }
  }
  if (!waitingAirplay_.empty()) {
    if (app.scriptAirplayIs(waitingAirplay_) || now >= airplayDeadline_) {
      if (now >= airplayDeadline_) LOGW("script: wait-airplay timed out");
      waitingAirplay_.clear();
    } else {
      return;
    }
  }
  while (active() && now >= waitUntil_ && !moving_ && !waitingLoad_ && !waitingIdle_ && !waitingDownloads_ &&
         !waitingTools_ && waitingCast_ == -100 && waitingJf_.empty() && waitingAirplay_.empty()) {
    const Cmd& c = cmds_[pc_++];
    auto f = [&](size_t i, float def = 0) { return i < c.args.size() ? std::stof(c.args[i]) : def; };
    if (c.op == "wait") {
      waitUntil_ = now + f(0, 1);
    } else if (c.op == "wait-loaded") {
      waitingLoad_ = true;
    } else if (c.op == "wait-idle") {
      waitingIdle_ = true;
      idleSince_ = -1;
      idleDeadline_ = now + f(0, 20);
    } else if (c.op == "type") {
      std::string t;
      for (size_t i = 0; i < c.args.size(); ++i) t += (i ? " " : "") + c.args[i];
      host.scriptText(t);
    } else if (c.op == "erase") {
      host.scriptText(std::string(size_t(f(0, 1)), '\b'));
    } else if (c.op == "open") {
      if (!c.args.empty()) app.scriptOpen(c.args[0], false);
    } else if (c.op == "play-item") {
      if (!c.args.empty()) app.scriptOpen(c.args[0], true);
    } else if (c.op == "download") {
      if (!c.args.empty()) app.scriptDownload(c.args[0]);
    } else if (c.op == "wait-downloads") {
      waitingDownloads_ = true;
      downloadsDeadline_ = now + f(0, 600);
    } else if (c.op == "download-pause" || c.op == "download-resume") {
      if (auto* lib = app.library()) lib->pauseDownload(media::Item{}, c.op == "download-pause");
    } else if (c.op == "download-remove") {
      if (auto* lib = app.library(); lib && !c.args.empty()) {
        media::Item it;
        it.id = c.args[0];
        lib->removeDownload(it);
      }
    } else if (c.op == "downloads") {
      if (auto* lib = app.library())
        for (auto& e : lib->downloadEntries())
          std::printf("DOWNLOAD %s state=%d done=%lld total=%lld extra=%lld rate=%.0f error=%s\n",
                      e.item.id.c_str(), int(e.state), (long long)e.done, (long long)e.total, (long long)e.extra,
                      e.rate, e.error.empty() ? "-" : e.error.c_str());
      std::fflush(stdout);
    } else if (c.op == "offline") {
      if (auto* lib = app.library()) lib->setOffline(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "open-downloads") {
      if (app.browser()) app.browser()->openDownloads();
    } else if (c.op == "open-search") {
      if (app.browser()) app.browser()->openSearch();
    } else if (c.op == "open-requests") {
      if (app.browser()) app.browser()->openRequests();
#if MANATEE_YOUTUBE
    } else if (c.op == "tools") {
      media::ToolsStatus st = app.mediaTools() ? app.mediaTools()->status() : media::ToolsStatus{};
      std::printf("TOOLS ytdlp=%s ytdlp_own=%d deno=%s deno_own=%d deno_ok=%d message=%s\n",
                  st.ytdlp.found() ? st.ytdlp.version.c_str() : "-", int(st.ytdlp.managed),
                  st.deno.found() ? st.deno.version.c_str() : "-", int(st.deno.managed), int(st.denoUsable),
                  st.message.empty() ? "-" : st.message.c_str());
      std::fflush(stdout);
    } else if (c.op == "tools-update" || c.op == "tools-refresh") {
      if (auto* t = app.mediaTools()) c.op == "tools-update" ? t->update() : t->refresh();
    } else if (c.op == "wait-tools") {
      waitingTools_ = true;
      toolsDeadline_ = now + f(0, 600);
#endif
    } else if (c.op == "play-url" || c.op == "download-url") {
      if (!c.args.empty()) app.scriptUrl(c.args[0], c.op == "download-url");
#if MANATEE_YOUTUBE
    } else if (c.op == "open-youtube") {
      if (app.browser()) app.browser()->openYoutube();
    } else if (c.op == "open-youtube-search") {
      if (app.browser()) app.browser()->openYoutubeSearch();
    } else if (c.op == "open-video" || c.op == "open-channel" || c.op == "download-video" || c.op == "open-comments") {
      // A YouTube video or channel id, with or without "yt:" / "ytc:".
      if (app.browser() && !c.args.empty()) {
        media::Item it;
        std::string id = c.args[0];
        if (c.op == "open-channel") {
          it.kind = media::ItemKind::Channel;
          it.channelId = media::isYoutubeChannelId(id) ? id.substr(4) : id;
          it.id = media::youtubeChannelItemId(it.channelId);
          app.browser()->openChannel(it);
        } else {
          it.kind = media::ItemKind::Video;
          it.id = media::isYoutubeId(id) ? id : "yt:" + id;
          it.webUrl = media::youtubeWatchUrl(media::youtubeIdOf(it.id));
          if (c.op == "open-video")
            app.browser()->openVideo(it);
          else if (c.op == "open-comments")
            app.browser()->openComments(it);
          else if (auto* lib = app.library())
            lib->downloadVideo(it, c.args.size() > 1 ? std::atoi(c.args[1].c_str()) : 0);
        }
      }
#endif
    } else if (c.op == "sign-in") {
      app.signIn();
#if MANATEE_YOUTUBE
    } else if (c.op == "youtube") {
      media::YoutubeRepository* y = app.library() ? app.library()->youtube() : nullptr;
      if (y)
        std::printf("YOUTUBE online=%d used=%d downloaded=%zu signed_in=%d\n", int(y->online()), int(y->used()),
                    y->downloaded().size(), int(y->signedIn()));
      else
        std::printf("YOUTUBE none\n");
      std::fflush(stdout);
    } else if (c.op == "youtube-account") {
      media::YoutubeRepository* y = app.library() ? app.library()->youtube() : nullptr;
      media::YoutubeAuth* a = y ? y->auth() : nullptr;
      if (a) {
        media::YoutubeAccount acct = a->account();
        std::printf("YTACCOUNT signed_in=%d name=%s handle=%s notice=%s\n", int(a->signedIn()),
                    acct.name.empty() ? "-" : acct.name.c_str(), acct.handle.empty() ? "-" : acct.handle.c_str(),
                    a->notice().empty() ? "-" : a->notice().c_str());
      } else {
        std::printf("YTACCOUNT none\n");
      }
      std::fflush(stdout);
    } else if (c.op == "open-link") {
      if (app.browser()) app.browser()->openYoutubeLink();
    } else if (c.op == "cast") {
      std::printf("%s\n", app.scriptCastLine().c_str());
      std::fflush(stdout);
    } else if (c.op == "cast-allow") {
      app.setCasting(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "cast-forget") {
      app.forgetPhones();
    } else if (c.op == "wait-cast") {
      // A state as the phone sees it: 1 playing, 2 paused, 3 loading, 0 ended, -1 none.
      waitingCast_ = c.args.empty() ? 1 : std::atoi(c.args[0].c_str());
      castDeadline_ = now + f(1, 60);
    } else if (c.op == "cast-remote") {
      // A message from the fake phone (tools/fake_lounge.py): name, then key=value pairs.
      const char* base = std::getenv("MANATEE_LOUNGE_URL");
      if (base && *base && !c.args.empty()) {
        nlohmann::json j = {{"name", c.args[0]}, {"args", nlohmann::json::object()}};
        for (size_t i = 1; i < c.args.size(); ++i) {
          size_t eq = c.args[i].find('=');
          if (eq != std::string::npos) j["args"][c.args[i].substr(0, eq)] = c.args[i].substr(eq + 1);
        }
        net::Request r;
        r.method = "POST";
        r.url = std::string(base) + "/fake/remote";
        r.headers = {"Content-Type: application/json"};
        r.body = j.dump();
        net::Response res = app.transport().send(r);
        if (!res.ok()) LOGW("script: cast-remote answered %d", res.status);
      } else {
        LOGW("script: cast-remote needs MANATEE_LOUNGE_URL");
      }
#endif
    } else if (c.op == "jf-cast") {
      std::printf("%s\n", app.scriptJellyfinCastLine().c_str());
      std::fflush(stdout);
    } else if (c.op == "jf-cast-allow") {
      app.setJellyfinCasting(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "wait-jf") {
      // connected, disconnected, playing, paused, loading or none.
      waitingJf_ = c.args.empty() ? "playing" : c.args[0];
      jfDeadline_ = now + f(1, 60);
    } else if (c.op == "jf-remote") {
      // A command from the fake phone (tools/fake_jellyfin.py): the message
      // type, then key=value pairs; the fake shapes them as the server does.
      std::string base = app.library() ? app.library()->serverBaseUrl() : std::string();
      if (!base.empty() && !c.args.empty()) {
        nlohmann::json j = {{"type", c.args[0]}, {"args", nlohmann::json::object()}};
        for (size_t i = 1; i < c.args.size(); ++i) {
          size_t eq = c.args[i].find('=');
          if (eq != std::string::npos) j["args"][c.args[i].substr(0, eq)] = c.args[i].substr(eq + 1);
        }
        net::Request r;
        r.method = "POST";
        r.url = base + "/fake/remote";
        r.headers = {"Content-Type: application/json"};
        r.body = j.dump();
        net::Response res = app.transport().send(r);
        if (!res.ok()) LOGW("script: jf-remote answered %d", res.status);
      } else {
        LOGW("script: jf-remote needs a Jellyfin session");
      }
    } else if (c.op == "airplay") {
      std::printf("%s\n", app.scriptAirplayLine().c_str());
      std::fflush(stdout);
    } else if (c.op == "airplay-allow") {
      app.setAirplay(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "wait-airplay") {
      // off, running, stopped, ready, mirroring or viewing.
      waitingAirplay_ = c.args.empty() ? "viewing" : c.args[0];
      airplayDeadline_ = now + f(1, 60);
    } else if (c.op == "airplay-remote") {
      // An order for the fake phone (tools/fake_airplay.py): name, then
      // key=value pairs.
      const char* base = std::getenv("MANATEE_AIRPLAY_FAKE_URL");
      if (base && *base && !c.args.empty()) {
        nlohmann::json j = {{"name", c.args[0]}, {"args", nlohmann::json::object()}};
        for (size_t i = 1; i < c.args.size(); ++i) {
          size_t eq = c.args[i].find('=');
          if (eq != std::string::npos) j["args"][c.args[i].substr(0, eq)] = c.args[i].substr(eq + 1);
        }
        net::Request r;
        r.method = "POST";
        r.url = std::string(base) + "/fake/remote";
        r.headers = {"Content-Type: application/json"};
        r.body = j.dump();
        net::Response res = app.transport().send(r);
        if (!res.ok()) LOGW("script: airplay-remote answered %d", res.status);
      } else {
        LOGW("script: airplay-remote needs MANATEE_AIRPLAY_FAKE_URL");
      }
#if MANATEE_YOUTUBE
    } else if (c.op == "youtube-sign-in") {
      if (app.browser()) app.browser()->openYoutubeSignIn();
    } else if (c.op == "youtube-sign-out") {
      media::YoutubeRepository* y = app.library() ? app.library()->youtube() : nullptr;
      if (y && y->auth()) {
        y->auth()->signOut();
        y->forgetAccount();
      }
    } else if (c.op == "open-feed") {
      media::YtFeedKind kind;
      if (app.browser() && !c.args.empty() && media::feedFromName(c.args[0], kind)) app.browser()->openFeed(kind);
    } else if (c.op == "open-playlist") {
      if (app.browser() && !c.args.empty()) {
        media::Item it;
        it.kind = media::ItemKind::Playlist;
        it.id = media::isYoutubePlaylistId(c.args[0]) ? c.args[0] : media::youtubePlaylistItemId(c.args[0]);
        app.browser()->openPlaylist(it);
      }
    } else if (c.op == "cookies") {
      app.setYoutubeCookies(c.args.empty() || c.args[0] != "off");
#endif
    } else if (c.op == "open-media-url") {
      if (app.browser()) app.browser()->openMediaUrl();
    } else if (c.op == "open-server") {
      if (app.browser()) app.browser()->openServer();
    } else if (c.op == "open-settings") {
      if (app.browser()) app.browser()->openSettings();
    } else if (c.op == "open-welcome") {
      if (app.browser()) app.browser()->showWelcome();
    } else if (c.op == "open-files") {
      if (app.browser()) app.browser()->openFiles();
    } else if (c.op == "open-airplay") {
      if (app.browser()) app.browser()->openAirplay();
    } else if (c.op == "play-file") {
      std::string path;
      for (auto& a : c.args) path += (path.empty() ? "" : " ") + a;
      if (!path.empty()) app.playFile(path);
    } else if (c.op == "address") {
      auto a = app.addresses();
      std::printf("ADDRESS jellyfin=%s local_set=%d seerr=%s seerr_local_set=%d\n",
                  a.jellyfinOnLocal ? "local" : "main", int(!a.jellyfinLocal.empty()),
                  !a.seerrLinked ? "none" : a.seerrOnLocal ? "local" : "main", int(!a.seerrLocal.empty()));
      std::fflush(stdout);
    } else if (c.op == "link-seerr") {
      if (app.browser()) app.browser()->openLinkSeerr();
    } else if (c.op == "seerr") {
      if (auto* lib = app.library())
        std::printf("SEERR linked=%d can_request=%d\n", int(lib->requestsLinked()), int(lib->canRequest()));
      std::fflush(stdout);
    } else if (c.op == "sync") {
      if (auto* lib = app.library()) lib->syncNow();
    } else if (c.op == "mode") {
      if (auto* lib = app.library())
        std::printf("MODE %s signed_in=%d can_download=%d downloads=%d\n", lib->offline() ? "offline" : "online",
                    int(lib->signedIn()), int(lib->canDownload()), int(lib->hasDownloads()));
      else
        std::printf("MODE none\n");
      std::fflush(stdout);
    } else if (c.op == "shot-screen") {
      // Read back after the next frame draws.
      app.saveScreen(c.args.empty() ? "screen.png" : c.args[0]);
    } else if (c.op == "perf-start") {
      host.scriptPerf(true);
    } else if (c.op == "perf-stop") {
      host.scriptPerf(false);
    } else if (c.op == "point") {
      cur_[0] = f(0, 0.5f);
      cur_[1] = f(1, 0.5f);
      host.scriptPoint(cur_[0], cur_[1]);
    } else if (c.op == "move") {
      from_[0] = cur_[0];
      from_[1] = cur_[1];
      to_[0] = f(0, 0.5f);
      to_[1] = f(1, 0.5f);
      moveDur_ = f(2, 0.5f);
      moveStart_ = now;
      moving_ = true;
    } else if (c.op == "down" || c.op == "up") {
      bool grab = !c.args.empty() && c.args[0] == "grab";
      host.scriptButton(grab, c.op == "down");
    } else if (c.op == "click") {
      host.scriptButton(false, true);
      // Release on the next frame so the app sees both edges.
      cmds_.insert(cmds_.begin() + long(pc_), Cmd{"up", {}});
      waitUntil_ = now + 0.05;
    } else if (c.op == "key") {
      NavKey k;
      if (!c.args.empty() && keyByName(c.args[0], k))
        host.scriptKey(k);
      else
        LOGW("script: unknown key");
    } else if (c.op == "wheel") {
      host.scriptWheel(f(0, 1));
    } else if (c.op == "stick") {
      host.scriptStick(f(0), f(1));
    } else if (c.op == "head") {
      host.scriptHead(f(0), f(1));
    } else if (c.op == "shot") {
      host.scriptScreenshot(c.args.empty() ? "manatee.png" : c.args[0]);
      waitUntil_ = now + 0.1;  // let the frame with the shot render first
    } else if (c.op == "seek") {
      app.video().seek(f(0), true);
    } else if (c.op == "pause") {
      app.video().setPaused(true);
    } else if (c.op == "play") {
      app.video().setPaused(false);
    } else if (c.op == "screen-width" && !c.args.empty()) {
      app.setScreenWidth(f(0));
    } else if (c.op == "curve") {
      app.toggleCurve();
    } else if (c.op == "recenter") {
      app.recenter();
    } else if (c.op == "screen-place" && c.args.size() >= 3) {
      app.placeScreen({f(0), f(1), f(2)}, c.args.size() > 3 ? f(3) : 0);
    } else if (c.op == "screen-reset") {
      app.resetOrUndoScreen();
    } else if (c.op == "screen") {
      app.printScreen();
    } else if (c.op == "mark") {
      PlaybackStats s = app.video().stats();
      dropMark_ = s.frameDrops;
      decDropMark_ = s.decoderDrops;
      delayedMark_ = s.delayedFrames;
      markTime_ = app.video().state().position;
      avsyncMax_ = 0;
      sampling_ = true;
    } else if (c.op == "stats") {
      PlaybackStats s = app.video().stats();
      const PlayerState& st = app.video().state();
      std::printf(
          "STATS played=%.2fs vo_drops=%lld decoder_drops=%lld delayed=%lld avsync=%.4fs avsync_max=%.4fs "
          "total_avsync_change=%.4fs container_fps=%.3f estimated_fps=%.3f display_fps=%.3f hwdec=%s codec=%s "
          "pixfmt=%s hwpixfmt=%s size=%dx%d paused=%d\n",
          st.position - markTime_, (long long)(s.frameDrops - dropMark_),
          (long long)(s.decoderDrops - decDropMark_), (long long)(s.delayedFrames - delayedMark_), s.avsync,
          avsyncMax_, s.totalAvsyncChange, s.containerFps, s.estimatedFps, s.displayFps, s.hwdec.c_str(),
          s.videoCodec.c_str(), s.pixelFormat.c_str(), s.hwPixelFormat.c_str(), st.videoWidth, st.videoHeight,
          int(st.paused));
      std::fflush(stdout);
    } else if (c.op == "uptime") {
      std::printf("UPTIME %.0f ms\n", uptimeMs());
      std::fflush(stdout);
    } else if (c.op == "tracks") {
      const PlayerState& st = app.video().state();
      std::printf("TRACKS");
      for (auto& t : st.tracks)
        std::printf(" %s:%lld%s%s%s", t.type.c_str(), (long long)t.id, t.external ? ":external" : "",
                    t.selected ? ":selected" : "", t.lang.empty() ? "" : (":" + t.lang).c_str());
      std::printf(" position=%.1f duration=%.1f\n", st.position, st.duration);
      std::fflush(stdout);
    } else if (c.op == "pick" && c.args.size() >= 2) {
      // As if picked in the player's audio or subtitle list (0: subtitles off).
      app.scriptPickTrack(c.args[0] == "audio", std::atoll(c.args[1].c_str()));
#if MANATEE_YOUTUBE
    } else if (c.op == "comments") {
      // The player's Comments button (a YouTube video playing).
      app.scriptComments();
#endif
    } else if (c.op == "picker" && !c.args.empty()) {
      app.scriptOpenPicker(c.args[0]);
    } else if (c.op == "layout") {
      // With a name: as if picked in the player ("auto": no pick). Alone: print it.
      if (c.args.empty())
        app.printLayout();
      else
        app.setVideoLayout(c.args[0] == "auto" ? "" : c.args[0]);
    } else if (c.op == "eye") {
      host.scriptEye(!c.args.empty() && c.args[0] == "right" ? 1 : 0);
    } else if (c.op == "plane") {
      app.setPlaneMode(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "tilt") {
      app.setRayTilt(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "follow") {
      app.setFollow(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "placement" && !c.args.empty()) {
      app.setPlacement(placementFromName(c.args[0]));
    } else if (c.op == "accent" && !c.args.empty()) {
      app.setAccent(c.args[0]);
    } else if (c.op == "env") {
      app.setEnvironment(c.args.empty() ? std::string(kVoidEnvironment) : c.args[0]);
    } else if (c.op == "passthrough") {
      app.setPassthrough(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "env-dim") {
      app.setEnvironmentDim(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "env-picker") {
      app.openEnvironmentPicker();
    } else if (c.op == "bright") {
      app.stepBrightness(int(f(0, 1)));
    } else if (c.op == "night") {
      app.setNight(c.args.empty() || c.args[0] != "off");
    } else if (c.op == "view") {
      app.printView();
    } else if (c.op == "trace") {
      if (!app.startTrace(c.args.empty() ? "trace.csv" : c.args[0])) LOGW("script: cannot write the trace");
    } else if (c.op == "trace-stop") {
      app.stopTrace();
    } else if (c.op == "stabilize") {
      app.setStabilizerBypass(!c.args.empty() && c.args[0] == "off");
    } else if (c.op == "fault") {
      host.scriptFault(c.args);
    } else if (c.op == "session") {
      host.scriptSession(c.args.empty() ? "focused" : c.args[0]);
      // A lost session makes a new App: stop here and pick up next step.
      if (!c.args.empty() && c.args[0] == "lost") return;
    } else if (c.op == "pointer") {
      host.scriptPointerSource(!c.args.empty() && c.args[0] == "hand" ? PointerSource::Hand : PointerSource::Mouse);
    } else if (c.op == "pstick") {
      host.scriptPointerStick(f(0), f(1));
    } else if (c.op == "jitter") {
      host.scriptJitter(f(0, 0));
    } else if (c.op == "focus") {
      // FOCUS x y w h [label]: the focused node in its panel's pixels.
      ui::Node* n = app.focus().focused();
      if (!n) {
        std::printf("FOCUS none\n");
      } else {
        auto* k = dynamic_cast<ui::Key*>(n);
        std::printf("FOCUS %.0f %.0f %.0f %.0f %s\n", n->frame.x, n->frame.y, n->frame.w, n->frame.h,
                    k ? k->label().c_str() : "");
      }
      std::fflush(stdout);
    } else if (c.op == "rss") {
      std::ifstream st("/proc/self/status");
      std::string line;
      while (std::getline(st, line))
        if (line.rfind("VmRSS:", 0) == 0) std::printf("RSS %s\n", line.c_str() + 6);
      std::fflush(stdout);
    } else if (c.op == "quit") {
      host.scriptQuit();
    } else {
      LOGW("script: unknown command %s", c.op.c_str());
    }
  }
}

}  // namespace mt
