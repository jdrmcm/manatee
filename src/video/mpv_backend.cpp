#include "video/mpv_backend.h"

#include <dlfcn.h>
#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>

#include <time.h>

#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <future>
#include <iterator>
#include <sstream>

#include "core/log.h"
#include "video/decode_policy.h"
#include "video/q10c/q10c.h"

namespace mt {

namespace {

enum Prop : uint64_t {
  kTimePos = 1, kDuration, kPause, kPausedForCache, kEof, kTrackList, kChapterList,
  kDWidth, kDHeight, kCacheTime, kSubScale, kSubPos, kTitle, kAspect,
  kStereoMode, kSubText,
  // Playback statistics
  kFrameDrops, kDecoderDrops, kDelayed, kAvsync, kTotalAvsync, kContainerFps, kEstimatedFps, kDisplayFps,
  kHwdec, kCodec, kPixFmt, kHwPixFmt,
  // Requests and hooks for the decode policy
  kHookPreloaded, kReqTracks, kReqLocalHwdec, kReqLocalTrack
};

const mpv_node* mapGet(const mpv_node* map, const char* key) {
  if (!map || map->format != MPV_FORMAT_NODE_MAP) return nullptr;
  for (int i = 0; i < map->u.list->num; ++i)
    if (std::strcmp(map->u.list->keys[i], key) == 0) return &map->u.list->values[i];
  return nullptr;
}
std::string nodeStr(const mpv_node* n) {
  return n && n->format == MPV_FORMAT_STRING ? n->u.string : std::string();
}
int64_t nodeInt(const mpv_node* n) {
  if (!n) return 0;
  if (n->format == MPV_FORMAT_INT64) return n->u.int64;
  if (n->format == MPV_FORMAT_DOUBLE) return int64_t(n->u.double_);
  return 0;
}
double nodeDouble(const mpv_node* n) {
  if (!n) return 0;
  if (n->format == MPV_FORMAT_DOUBLE) return n->u.double_;
  if (n->format == MPV_FORMAT_INT64) return double(n->u.int64);
  return 0;
}
bool nodeFlag(const mpv_node* n) { return n && n->format == MPV_FORMAT_FLAG && n->u.flag; }

// Whether the Q10C converter (libmanatee_q10c.so, bundled for the Steam
// Frame) loads and works on this GPU. The patched libavcodec loads the same
// library; never closed.
bool q10cAvailable() {
  void* lib = dlopen("libmanatee_q10c.so", RTLD_NOW | RTLD_LOCAL);
  if (!lib) return false;
  auto get = reinterpret_cast<const MtQ10cApi* (*)()>(dlsym(lib, "mt_q10c_api"));
  const MtQ10cApi* api = get ? get() : nullptr;
  return api && api->version == MT_Q10C_API_VERSION && api->available();
}

}  // namespace

struct MpvBackend::Impl {
  mpv_handle* mpv = nullptr;
  mpv_render_context* render = nullptr;
  std::function<void()> wakeup;
  std::atomic<bool> updatePending{false};
  bool frameReady = false;
  bool live = false;     // LoadOptions::live: no holding frames for the display
  PlayerState state;
  bool paused = false;   // mpv's pause: it stays as it is from one file to the next
  PlaybackStats stats;
  VideoOptions opts;
  std::vector<LoadOptions::Subtitle> pendingSubs;  // added once the file opens
  // Decode policy (only when hwdec was not set by hand)
  DecodePolicy policy;
  std::future<bool> q10c;  // the converter's check, until the first file asks
  uint64_t hookId = 0;
  int hookWaits = 0;  // property writes to finish before the hook continues
  std::function<void(const std::vector<Track>&, int64_t&, int64_t&)> pickTracks;  // LoadOptions::pickTracks
  std::string videoKey;  // DecodePolicy::key of the file, empty while unknown
  std::string videoCodec;
  bool videoDeep = false;
  int loadDepth = 0;     // LoadOptions::videoBitDepth
  int hwErrors = 0;
  bool hwDropped = false;  // this file was moved to software
  bool hwShown = false;    // the hardware gave pictures for this file
  double hwFailPos = -1;   // position at the first hardware error
  // Display timing (VideoOptions::timed)
  int64_t displayNs = 0, periodNs = 0;
  int64_t clockOffsetNs = 0;  // mpv's clock minus CLOCK_MONOTONIC
  double lastLate = NAN;      // lateness of the last frame drawn, ms
  double latency = NAN;       // from drawing to the display, ms, smoothed
  double videoPeriod = NAN;   // between frame times, ms, smoothed
  int64_t lastTargetNs = 0;
  double drawnLate = 0;
};

MpvBackend::MpvBackend() : d_(std::make_unique<Impl>()) {}
MpvBackend::~MpvBackend() { shutdown(); }

static void onWakeup(void* ctx) {
  auto* d = static_cast<MpvBackend::Impl*>(ctx);
  if (d->wakeup) d->wakeup();
}

static void onRenderUpdate(void* ctx) {
  auto* d = static_cast<MpvBackend::Impl*>(ctx);
  d->updatePending = true;
  if (d->wakeup) d->wakeup();
}

bool MpvBackend::init(const VideoOptions& opts, void* (*getProc)(const char*), std::function<void()> wakeup) {
  d_->opts = opts;
  d_->policy = DecodePolicy(opts.hwdec);
  d_->wakeup = std::move(wakeup);
  d_->mpv = mpv_create();
  if (!d_->mpv) return false;
  mpv_handle* m = d_->mpv;
  auto set = [&](const char* k, const char* v) {
    if (mpv_set_option_string(m, k, v) < 0) LOGW("mpv option %s=%s rejected", k, v);
  };
  set("vo", "libmpv");
  set("hwdec", opts.hwdec.c_str());
  set("keep-open", "yes");
  set("idle", "yes");
  set("osd-level", "0");
  // Frames marked as 3D come whole, whatever layout the app shows them in.
  // Older versions of mpv cut them to one eye unless told; mpv 0.42 has no
  // such option and never does, so a refusal here is fine.
  mpv_set_option_string(m, "video-stereo-mode", "no");
  set("input-default-bindings", "no");
  set("input-vo-keyboard", "no");
  set("terminal", "no");
  set("sub-auto", "fuzzy");
  set("audio-file-auto", "no");
  set("demuxer-max-bytes", "150MiB");  // load() raises it for network streams
  // The app renders when the display is ready instead of mpv blocking for
  // the target time. Without display timing, show frames when they are due.
  // With it (XR), mpv hands each frame over 0.1 s early and the app keeps it
  // for the display frame nearest its time (see frameReady).
  set("video-timing-offset", opts.timed ? "0.1" : "0");
  if (opts.mute) set("ao", "null");
  if (opts.linearOutput) {
    // Output goes into sRGB textures: the GPU encodes on write. mpv must
    // hand over linear light and must not dither in linear space.
    set("target-prim", "bt.709");
    set("target-trc", "linear");
    set("target-peak", "203");
    set("dither-depth", "no");
  }
  set("tone-mapping", "auto");
  set("hdr-compute-peak", "auto");
  if (!opts.extra.empty()) {
    std::stringstream ss(opts.extra);
    std::string kv;
    while (std::getline(ss, kv, ',')) {
      auto eq = kv.find('=');
      if (eq != std::string::npos) set(kv.substr(0, eq).c_str(), kv.substr(eq + 1).c_str());
    }
  }
  // MANATEE_MPV_LOG=v (or debug) shows more of mpv's log, for bring-up.
  const char* level = std::getenv("MANATEE_MPV_LOG");
  mpv_request_log_messages(m, level && *level ? level : "warn");
  if (mpv_initialize(m) < 0) {
    LOGE("mpv_initialize failed");
    return false;
  }

  mpv_opengl_init_params glInit{
      [](void* ctx, const char* name) -> void* {
        return reinterpret_cast<void* (*)(const char*)>(ctx)(name);
      },
      reinterpret_cast<void*>(getProc)};
  int advanced = 1;
  mpv_render_param params[] = {
      {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
      {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInit},
      {MPV_RENDER_PARAM_ADVANCED_CONTROL, &advanced},
      {MPV_RENDER_PARAM_INVALID, nullptr}};
  if (mpv_render_context_create(&d_->render, m, params) < 0) {
    LOGE("mpv_render_context_create failed");
    return false;
  }
  {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    d_->clockOffsetNs = mpv_get_time_us(m) * 1000 - (int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec);
  }
  mpv_set_wakeup_callback(m, onWakeup, d_.get());
  mpv_render_context_set_update_callback(d_->render, onRenderUpdate, d_.get());

  mpv_observe_property(m, kTimePos, "time-pos", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kDuration, "duration", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kPause, "pause", MPV_FORMAT_FLAG);
  mpv_observe_property(m, kPausedForCache, "paused-for-cache", MPV_FORMAT_FLAG);
  mpv_observe_property(m, kEof, "eof-reached", MPV_FORMAT_FLAG);
  mpv_observe_property(m, kTrackList, "track-list", MPV_FORMAT_NODE);
  mpv_observe_property(m, kChapterList, "chapter-list", MPV_FORMAT_NODE);
  mpv_observe_property(m, kDWidth, "dwidth", MPV_FORMAT_INT64);
  mpv_observe_property(m, kDHeight, "dheight", MPV_FORMAT_INT64);
  mpv_observe_property(m, kCacheTime, "demuxer-cache-time", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kSubScale, "sub-scale", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kSubPos, "sub-pos", MPV_FORMAT_INT64);
  mpv_observe_property(m, kTitle, "media-title", MPV_FORMAT_STRING);
  mpv_observe_property(m, kAspect, "video-params/aspect", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kStereoMode, "video-params/stereo-in", MPV_FORMAT_STRING);
  mpv_observe_property(m, kSubText, "sub-text", MPV_FORMAT_STRING);
  // Statistics are observed, not read with mpv_get_property: with advanced
  // control a synchronous call from the render thread can deadlock while
  // the core waits for that thread (hardware decoder setup does).
  mpv_observe_property(m, kFrameDrops, "frame-drop-count", MPV_FORMAT_INT64);
  mpv_observe_property(m, kDecoderDrops, "decoder-frame-drop-count", MPV_FORMAT_INT64);
  mpv_observe_property(m, kDelayed, "vo-delayed-frame-count", MPV_FORMAT_INT64);
  mpv_observe_property(m, kAvsync, "avsync", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kTotalAvsync, "total-avsync-change", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kContainerFps, "container-fps", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kEstimatedFps, "estimated-vf-fps", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kDisplayFps, "display-fps", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m, kHwdec, "hwdec-current", MPV_FORMAT_STRING);
  mpv_observe_property(m, kCodec, "video-codec", MPV_FORMAT_STRING);
  mpv_observe_property(m, kPixFmt, "video-params/pixelformat", MPV_FORMAT_STRING);
  mpv_observe_property(m, kHwPixFmt, "video-params/hw-pixelformat", MPV_FORMAT_STRING);
  // Before tracks are picked and decoders made: the decode policy and the
  // track choice.
  mpv_hook_add(m, kHookPreloaded, "on_preloaded", 0);
  if (opts.autoHwdec && opts.hwdec.rfind("v4l2m2m", 0) == 0) d_->q10c = std::async(std::launch::async, q10cAvailable);
  return true;
}

void MpvBackend::shutdown() {
  if (d_->render) {
    mpv_render_context_free(d_->render);
    d_->render = nullptr;
  }
  if (d_->mpv) {
    mpv_terminate_destroy(d_->mpv);
    d_->mpv = nullptr;
  }
}

// Never mpv_set_property from here: see the note on observed statistics.
static void setAsync(mpv_handle* m, const char* name, const std::string& value) {
  const char* v = value.c_str();
  mpv_set_property_async(m, 0, name, MPV_FORMAT_STRING, &v);
}

void MpvBackend::load(const std::string& url, double start, const LoadOptions& extra) {
  // Global options persist between files, so set (or clear) them each time.
  std::string s = start > 0 ? std::to_string(start) : "none";
  setAsync(d_->mpv, "start", s);
  // Network streams read far ahead (about 75 s of an 80 Mbit/s file) and
  // reconnect on their own, so a short drop never reaches the picture.
  // Local files keep the small defaults.
  bool network = url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
  setAsync(d_->mpv, "cache", network ? "yes" : "auto");
  setAsync(d_->mpv, "demuxer-max-bytes", network ? "768MiB" : "150MiB");
  setAsync(d_->mpv, "demuxer-max-back-bytes", network ? "96MiB" : "50MiB");
  setAsync(d_->mpv, "network-timeout", network ? "20" : "0");
  setAsync(d_->mpv, "stream-lavf-o",
           network ? "reconnect=1,reconnect_streamed=1,reconnect_on_network_error=1,reconnect_delay_max=8" : "");
  // Headers go in as a node list: values may contain commas.
  std::vector<mpv_node> items(extra.headers.size());
  for (size_t i = 0; i < extra.headers.size(); ++i) {
    items[i].format = MPV_FORMAT_STRING;
    items[i].u.string = const_cast<char*>(extra.headers[i].c_str());
  }
  mpv_node_list list{int(items.size()), items.data(), nullptr};
  mpv_node node;
  node.format = MPV_FORMAT_NODE_ARRAY;
  node.u.list = &list;
  if (mpv_set_property_async(d_->mpv, 0, "http-header-fields", MPV_FORMAT_NODE, &node) < 0)
    LOGW("mpv rejected the stream headers");
  // A list option: set as a node list, since a URL has colons.
  mpv_node audioItem;
  audioItem.format = MPV_FORMAT_STRING;
  audioItem.u.string = const_cast<char*>(extra.audioFile.c_str());
  mpv_node_list audioList{extra.audioFile.empty() ? 0 : 1, &audioItem, nullptr};
  mpv_node audioNode;
  audioNode.format = MPV_FORMAT_NODE_ARRAY;
  audioNode.u.list = &audioList;
  if (mpv_set_property_async(d_->mpv, 0, "audio-files", MPV_FORMAT_NODE, &audioNode) < 0)
    LOGW("mpv rejected the audio file");
  d_->pendingSubs = extra.subtitles;
  d_->pickTracks = extra.pickTracks;
  // The last file showed hardware pictures to its end (or until replaced)
  // with no hardware error: its class counts failures from 0 again.
  if (d_->hwShown && !d_->hwDropped && d_->hwErrors == 0 && !d_->videoKey.empty())
    d_->policy.recordSuccess(d_->videoKey);
  d_->videoKey.clear();
  d_->videoCodec.clear();
  d_->videoDeep = false;
  d_->loadDepth = extra.videoBitDepth;
  d_->live = extra.live;
  d_->hwErrors = 0;
  d_->hwDropped = false;
  d_->hwShown = false;
  d_->hwFailPos = -1;
  d_->lastLate = d_->videoPeriod = NAN;
  d_->lastTargetNs = 0;
  // Track choice for this file: off, a preferred language, or mpv's own.
  setAsync(d_->mpv, "slang", extra.subtitleLanguage);
  setAsync(d_->mpv, "sid", extra.subtitlesOff ? "no" : "auto");
  if (extra.live) {
    // Options for this file only, given with loadfile so they end with it.
    // The SDP names RTP over UDP, which lavf refuses unless allowed. No
    // cache and no probing; the decoder hands out each picture at once
    // (low_delay: a mirror stream has no reordered pictures); pictures show
    // as soon as they are decoded. The sound buffer is what the picture
    // ends up waiting for, so it is short (docs/architecture.md, AirPlay).
    // Decoded in software: the Frame's V4L2 decoder failed on a mirror
    // stream, and the switch to software mid-stream lost the reference
    // pictures (green blocks until the phone's next key picture, which may
    // never come). A phone's H.264 decodes at about three times real time
    // on one core of the Frame.
    char audioBuffer[32];
    std::snprintf(audioBuffer, sizeof audioBuffer, "%.3f", extra.liveAudioBuffer);
    std::vector<std::pair<std::string, std::string>> opts = {
        {"cache", "no"},
        {"cache-pause", "no"},
        {"demuxer-lavf-o", "protocol_whitelist=[file,udp,rtp],fflags=+nobuffer,reorder_queue_size=0,buffer_size=4194304"},
        {"demuxer-lavf-probe-info", "nostreams"},
        {"demuxer-lavf-analyzeduration", "0.1"},
        {"stream-buffer-size", "4k"},
        {"vd-lavc-o", "flags=+low_delay"},
        {"vd-lavc-threads", "1"},
        {"hwdec", "no"},
        {"untimed", "yes"},
        {"video-sync", "desync"},
        {"framedrop", "no"},
        {"interpolation", "no"},
        {"video-latency-hacks", "yes"},
        {"audio-buffer", audioBuffer},
    };
    std::vector<mpv_node> values(opts.size());
    std::vector<char*> keys(opts.size());
    for (size_t i = 0; i < opts.size(); ++i) {
      keys[i] = const_cast<char*>(opts[i].first.c_str());
      values[i].format = MPV_FORMAT_STRING;
      values[i].u.string = const_cast<char*>(opts[i].second.c_str());
    }
    mpv_node_list optList{int(values.size()), values.data(), keys.data()};
    const char* argKeys[] = {"name", "url", "flags", "options"};
    mpv_node args[4];
    args[0].format = args[1].format = args[2].format = MPV_FORMAT_STRING;
    args[0].u.string = const_cast<char*>("loadfile");
    args[1].u.string = const_cast<char*>(url.c_str());
    args[2].u.string = const_cast<char*>("replace");
    args[3].format = MPV_FORMAT_NODE_MAP;
    args[3].u.list = &optList;
    mpv_node_list argList{4, args, const_cast<char**>(argKeys)};
    mpv_node cmdNode;
    cmdNode.format = MPV_FORMAT_NODE_MAP;
    cmdNode.u.list = &argList;
    if (mpv_command_node_async(d_->mpv, 0, &cmdNode) < 0) LOGW("mpv rejected the live stream");
  } else {
    const char* cmd[] = {"loadfile", url.c_str(), nullptr};
    mpv_command_async(d_->mpv, 0, cmd);
  }
  d_->state = {};
  d_->state.paused = d_->paused;
}

void MpvBackend::stop() {
  const char* cmd[] = {"stop", nullptr};
  mpv_command_async(d_->mpv, 0, cmd);
  d_->pendingSubs.clear();
  d_->state = {};
  d_->frameReady = false;
}

static void parseTracks(const mpv_node* list, std::vector<Track>& out) {
  out.clear();
  if (!list || list->format != MPV_FORMAT_NODE_ARRAY) return;
  for (int i = 0; i < list->u.list->num; ++i) {
    const mpv_node* t = &list->u.list->values[i];
    Track tr;
    tr.id = nodeInt(mapGet(t, "id"));
    tr.type = nodeStr(mapGet(t, "type"));
    tr.title = nodeStr(mapGet(t, "title"));
    tr.lang = nodeStr(mapGet(t, "lang"));
    tr.codec = nodeStr(mapGet(t, "codec"));
    tr.profile = nodeStr(mapGet(t, "codec-profile"));
    tr.channels = int(nodeInt(mapGet(t, "demux-channel-count")));
    tr.selected = nodeFlag(mapGet(t, "selected"));
    tr.external = nodeFlag(mapGet(t, "external"));
    tr.isDefault = nodeFlag(mapGet(t, "default"));
    tr.forced = nodeFlag(mapGet(t, "forced"));
    out.push_back(std::move(tr));
  }
}

static void parseChapters(const mpv_node* list, std::vector<Chapter>& out) {
  out.clear();
  if (!list || list->format != MPV_FORMAT_NODE_ARRAY) return;
  for (int i = 0; i < list->u.list->num; ++i) {
    const mpv_node* c = &list->u.list->values[i];
    out.push_back({nodeDouble(mapGet(c, "time")), nodeStr(mapGet(c, "title"))});
  }
}

static void onStat(PlaybackStats& st, uint64_t id, const mpv_event_property* p) {
  bool none = p->format == MPV_FORMAT_NONE;
  auto i64 = [&] { return none ? int64_t(-1) : *static_cast<int64_t*>(p->data); };
  auto dbl = [&] { return none ? 0.0 : *static_cast<double*>(p->data); };
  auto str = [&] { return none ? std::string() : std::string(*static_cast<char**>(p->data)); };
  switch (id) {
    case kFrameDrops: st.frameDrops = i64(); break;
    case kDecoderDrops: st.decoderDrops = i64(); break;
    case kDelayed: st.delayedFrames = i64(); break;
    case kAvsync: st.avsync = dbl(); break;
    case kTotalAvsync: st.totalAvsyncChange = dbl(); break;
    case kContainerFps: st.containerFps = dbl(); break;
    case kEstimatedFps: st.estimatedFps = dbl(); break;
    case kDisplayFps: st.displayFps = dbl(); break;
    case kHwdec: st.hwdec = str(); break;
    case kCodec: st.videoCodec = str(); break;
    case kPixFmt: st.pixelFormat = str(); break;
    case kHwPixFmt: st.hwPixelFormat = str(); break;
    default: break;
  }
}

// The first video track that is not cover art: codec and profile.
static void firstVideo(const mpv_node* list, std::string& codec, std::string& profile) {
  if (!list || list->format != MPV_FORMAT_NODE_ARRAY) return;
  for (int i = 0; i < list->u.list->num; ++i) {
    const mpv_node* t = &list->u.list->values[i];
    if (nodeStr(mapGet(t, "type")) != "video" || nodeFlag(mapGet(t, "albumart")) || nodeFlag(mapGet(t, "image")))
      continue;
    codec = nodeStr(mapGet(t, "codec"));
    profile = nodeStr(mapGet(t, "codec-profile"));
    return;
  }
}

// The hardware failed on the current file (mpv has already moved to
// software) or gives the wrong picture (switch now). A failure may be a
// one-off (a V4L2 buffer request that fails once), so the next file of the
// same codec and bit depth class tries the hardware again, until three in a
// row fail. Wrong pictures come from what the decoder can output, so they
// come back every time: that class skips the hardware at once.
static void dropHardware(MpvBackend::Impl* d, const char* why, bool switchNow) {
  if (d->hwDropped) return;
  d->hwDropped = true;
  const char* key = d->videoKey.c_str();
  if (d->videoKey.empty()) {
    LOGI("hardware decoding %s: software for this file", why);
  } else if (switchNow) {
    d->policy.block(d->videoKey);
    LOGI("hardware decoding %s for %s: software for the rest of the session", why, key);
  } else {
    int n = d->policy.recordFailure(d->videoKey);
    if (n >= DecodePolicy::kMaxFailures)
      LOGI("hardware decoding %s for %s, %d files in a row: software for the rest of the session", why, key, n);
    else
      LOGI("hardware decoding %s for %s (%d of %d in a row): software for this file", why, key, n,
           DecodePolicy::kMaxFailures);
  }
  if (!switchNow) return;
  const char* no = "no";
  mpv_set_property_async(d->mpv, 0, "file-local-options/hwdec", MPV_FORMAT_STRING, &no);
}

// Called after events: did mpv fall back, or does the hardware hand over
// 8-bit pictures for a deeper stream?
static void checkDecoder(MpvBackend::Impl* d) {
  // A live stream decodes in software and says nothing about the hardware.
  if (!d->opts.autoHwdec || d->hwDropped || d->live) return;
  const PlaybackStats& st = d->stats;
  // Learn the depth once decoding runs: the decoder fills in the profile,
  // and software output shows it in the pixel format.
  for (const Track& t : d->state.tracks)
    if (t.type == "video" && t.selected) {
      if (d->videoCodec.empty()) d->videoCodec = t.codec;
      if (deepProfile(t.profile)) d->videoDeep = true;
      if (!t.profile.empty() && d->videoKey.empty()) d->videoKey = DecodePolicy::key(d->videoCodec, d->videoDeep);
    }
  if (st.hwdec == "no" && deepFormat(st.pixelFormat) && !d->videoDeep) {
    d->videoDeep = true;
    if (!d->videoCodec.empty()) d->videoKey = DecodePolicy::key(d->videoCodec, true);
  }
  if (!st.hwdec.empty() && st.hwdec != "no") d->hwShown = true;
  if (d->hwErrors > 0 && st.hwdec == "no") {
    // Failed in the middle of the file: the software decoder starts at the
    // next packet and shows nothing (H.264) or broken pictures (HEVC) until
    // the next keyframe, which can be seconds away. Decode again from the
    // keyframe before the failure, as an exact seek does.
    if (d->hwShown && d->hwFailPos >= 0) {
      std::string t = std::to_string(d->hwFailPos);
      const char* cmd[] = {"seek", t.c_str(), "absolute+exact", nullptr};
      mpv_command_async(d->mpv, 0, cmd);
      LOGI("hardware decoding failed at %.2f s: decoding again from there in software", d->hwFailPos);
      d->hwShown = false;
    }
    if (!d->videoKey.empty()) dropHardware(d, "failed", false);  // else wait until the depth is known
  }
  else if (!st.hwdec.empty() && st.hwdec != "no" && d->videoDeep &&
           eightBitFormat(st.hwPixelFormat.empty() ? st.pixelFormat : st.hwPixelFormat))
    dropHardware(d, "lost bit depth", true);
}

void MpvBackend::poll() {
  PlayerState& s = d_->state;
  while (true) {
    mpv_event* ev = mpv_wait_event(d_->mpv, 0);
    if (ev->event_id == MPV_EVENT_NONE) break;
    switch (ev->event_id) {
      case MPV_EVENT_FILE_LOADED: {
        s.loaded = true;
        s.error.clear();
        for (auto& sub : d_->pendingSubs) {
          const char* cmd[] = {"sub-add", sub.url.c_str(), sub.select ? "select" : "auto", sub.title.c_str(),
                               sub.lang.c_str(), nullptr};
          mpv_command_async(d_->mpv, 0, cmd);
        }
        d_->pendingSubs.clear();
        break;
      }
      case MPV_EVENT_END_FILE: {
        auto* e = static_cast<mpv_event_end_file*>(ev->data);
        if (e->reason == MPV_END_FILE_REASON_ERROR) {
          s.error = mpv_error_string(e->error);
          LOGE("playback failed: %s", s.error.c_str());
        }
        break;
      }
      case MPV_EVENT_HOOK: {
        auto* h = static_cast<mpv_event_hook*>(ev->data);
        d_->hookId = h->id;
        mpv_get_property_async(d_->mpv, kReqTracks, "track-list", MPV_FORMAT_NODE);
        break;
      }
      case MPV_EVENT_GET_PROPERTY_REPLY: {
        if (ev->reply_userdata != kReqTracks) break;
        auto* p = static_cast<mpv_event_property*>(ev->data);
        const mpv_node* list = ev->error >= 0 && p->format == MPV_FORMAT_NODE ? static_cast<mpv_node*>(p->data) : nullptr;
        d_->hookWaits = 0;
        if (d_->opts.autoHwdec) {
          std::string codec, profile;
          firstVideo(list, codec, profile);
          // mpv's own demuxers leave the profile empty until the decoder
          // runs; the server's bit depth fills the gap.
          d_->videoCodec = codec;
          d_->videoDeep = deepProfile(profile) || d_->loadDepth > 8;
          bool known = !profile.empty() || d_->loadDepth > 0;
          d_->videoKey = codec.empty() || !known ? std::string() : DecodePolicy::key(codec, d_->videoDeep);
          if (d_->q10c.valid()) {
            bool on = d_->q10c.get();
            d_->policy.setTenBitHevc(on);
            LOGI("10-bit HEVC: %s", on ? "hardware, Q10C converted on the GPU" : "software");
          }
          if (d_->policy.failed(d_->videoKey) || d_->policy.tooDeep(profile, d_->loadDepth)) {
            // Failed too often this session, or known not to work: straight
            // to software.
            d_->hwDropped = true;
            const char* no = "no";
            mpv_set_property_async(d_->mpv, kReqLocalHwdec, "file-local-options/hwdec", MPV_FORMAT_STRING, &no);
            ++d_->hookWaits;
          }
        }
        if (d_->pickTracks && list) {
          // The app's audio and subtitle choice, made on the file's own tracks.
          std::vector<Track> tracks;
          parseTracks(list, tracks);
          int64_t aid = -1, sid = -1;
          d_->pickTracks(tracks, aid, sid);
          if (aid > 0) {
            std::string v = std::to_string(aid);
            const char* c = v.c_str();
            mpv_set_property_async(d_->mpv, kReqLocalTrack, "file-local-options/aid", MPV_FORMAT_STRING, &c);
            ++d_->hookWaits;
          }
          if (sid >= 0) {
            std::string v = sid > 0 ? std::to_string(sid) : "no";
            const char* c = v.c_str();
            mpv_set_property_async(d_->mpv, kReqLocalTrack, "file-local-options/sid", MPV_FORMAT_STRING, &c);
            ++d_->hookWaits;
          }
        }
        if (d_->hookWaits == 0) mpv_hook_continue(d_->mpv, d_->hookId);
        break;
      }
      case MPV_EVENT_SET_PROPERTY_REPLY:
        if (ev->reply_userdata == kReqLocalHwdec || ev->reply_userdata == kReqLocalTrack) {
          if (ev->error < 0) LOGW("mpv refused a file option: %s", mpv_error_string(ev->error));
          if (--d_->hookWaits == 0) mpv_hook_continue(d_->mpv, d_->hookId);
        }
        break;
      case MPV_EVENT_LOG_MESSAGE: {
        auto* msg = static_cast<mpv_event_log_message*>(ev->data);
        std::string text = msg->text;
        if (!text.empty() && text.back() == '\n') text.pop_back();
        if (std::strcmp(msg->prefix, "vd") == 0 && text.find("(hardware decoding)") != std::string::npos) {
          if (d_->hwErrors++ == 0) d_->hwFailPos = s.position;
        }
        // No server addresses in the log: URLs become "<url>".
        for (size_t at = text.find("://"); at != std::string::npos; at = text.find("://", at)) {
          size_t from = at;
          while (from > 0 && std::isalpha(static_cast<unsigned char>(text[from - 1]))) --from;
          size_t to = text.find_first_of(" '\"\n", at);
          text.replace(from, (to == std::string::npos ? text.size() : to) - from, "<url>");
          at = from + 5;
        }
        LOGW("mpv %s: %s", msg->prefix, text.c_str());
        break;
      }
      case MPV_EVENT_PROPERTY_CHANGE: {
        auto* p = static_cast<mpv_event_property*>(ev->data);
        bool none = p->format == MPV_FORMAT_NONE;
        switch (ev->reply_userdata) {
          case kTimePos: s.position = none ? 0 : *static_cast<double*>(p->data); break;
          case kDuration: s.duration = none ? 0 : *static_cast<double*>(p->data); break;
          case kPause: s.paused = d_->paused = !none && *static_cast<int*>(p->data); break;
          case kPausedForCache: s.buffering = !none && *static_cast<int*>(p->data); break;
          case kEof: s.ended = !none && *static_cast<int*>(p->data); break;
          case kTrackList: parseTracks(none ? nullptr : static_cast<mpv_node*>(p->data), s.tracks); break;
          case kChapterList: parseChapters(none ? nullptr : static_cast<mpv_node*>(p->data), s.chapters); break;
          case kDWidth: s.videoWidth = none ? 0 : int(*static_cast<int64_t*>(p->data)); break;
          case kDHeight: s.videoHeight = none ? 0 : int(*static_cast<int64_t*>(p->data)); break;
          case kCacheTime: s.cachedUntil = none ? 0 : *static_cast<double*>(p->data); break;
          case kSubScale: if (!none) s.subScale = *static_cast<double*>(p->data); break;
          case kSubPos: if (!none) s.subPos = int(*static_cast<int64_t*>(p->data)); break;
          case kTitle: s.title = none ? "" : *static_cast<char**>(p->data); break;
          case kAspect:
            s.frameAspect = none ? 0 : *static_cast<double*>(p->data);
            if (!none) s.videoAspect = s.frameAspect;
            break;
          case kStereoMode: s.stereoMode = none ? "" : *static_cast<char**>(p->data); break;
          case kSubText: s.subText = none ? "" : *static_cast<char**>(p->data); break;
          default: onStat(d_->stats, ev->reply_userdata, p); break;
        }
        break;
      }
      default: break;
    }
  }
  if (s.videoWidth > 0 && s.videoHeight > 0) s.videoAspect = double(s.videoWidth) / s.videoHeight;
  checkDecoder(d_.get());
}

bool MpvBackend::frameReady() {
  if (d_->updatePending.exchange(false)) {
    uint64_t flags = mpv_render_context_update(d_->render);
    if (flags & MPV_RENDER_UPDATE_FRAME) d_->frameReady = true;
  }
  if (!d_->frameReady) return false;
  d_->drawnLate = 0;
  if (!d_->opts.timed || d_->live || d_->displayNs == 0 || d_->periodNs <= 0) return true;
  mpv_render_frame_info info{};
  if (mpv_render_context_get_info(d_->render, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info}) < 0) return true;
  if (!(info.flags & MPV_RENDER_FRAME_INFO_PRESENT) || (info.flags & MPV_RENDER_FRAME_INFO_REDRAW) ||
      info.target_time == 0)
    return true;
  // Lateness: how long after its time the frame reaches the display if
  // drawn now. Each frame goes out at the first display frame where that
  // is at least `lo`, so it lands in a window one display period wide.
  // Ideally the window is centred on zero (the nearest display frame), but
  // mpv hands a frame over only after the one before it was due, about one
  // video frame early, and the picture takes `latency` to reach the
  // display; the window starts 3 ms above what that allows, or the start
  // would hang on when mpv happens to wake. Near an edge of the window,
  // timing noise would flip frames between two display frames (cadence 4,
  // 2, 4, 2 for 24 fps at 72 Hz); after a frame close to an edge that edge
  // moves 2 ms out, so the step comes once.
  // The API says microseconds, like mpv_get_time_us(); mpv 0.37 and later
  // give nanoseconds.
  int64_t nowUs = mpv_get_time_us(d_->mpv);
  int64_t targetNs = (info.target_time > nowUs * 100 ? info.target_time : info.target_time * 1000) - d_->clockOffsetNs;
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  double latency = double(d_->displayNs - (int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec)) * 1e-6;
  d_->latency = std::isnan(d_->latency) ? latency : d_->latency + 0.05 * (latency - d_->latency);
  double late = double(d_->displayNs - targetNs) * 1e-6;
  double period = double(d_->periodNs) * 1e-6, slack = 2.0;
  double lo = -period / 2;
  if (!std::isnan(d_->videoPeriod)) lo = std::max(lo, d_->latency - d_->videoPeriod + 3.0);
  double edge = lo;
  if (!std::isnan(d_->lastLate)) {
    if (d_->lastLate < lo + slack) edge = lo - slack;
    else if (d_->lastLate > lo + period - slack) edge = lo + slack;
  }
  if (late < edge) return false;  // a later display frame is nearer its time
  // Far off (a seek, a stall): no history for the next one.
  d_->lastLate = late >= lo - slack && late <= lo + period + slack ? late : NAN;
  if (d_->lastTargetNs) {
    double vp = double(targetNs - d_->lastTargetNs) * 1e-6;
    if (vp > 5 && vp < 200)
      d_->videoPeriod = std::isnan(d_->videoPeriod) ? vp : d_->videoPeriod + 0.05 * (vp - d_->videoPeriod);
  }
  d_->lastTargetNs = targetNs;
  d_->drawnLate = late;
  return true;
}

void MpvBackend::setDisplayTiming(int64_t displayNs, int64_t periodNs) {
  d_->displayNs = displayNs;
  d_->periodNs = periodNs;
}

double MpvBackend::lastLatenessMs() const { return d_->drawnLate; }

void MpvBackend::render(const RenderTarget& target) {
  mpv_opengl_fbo fbo{int(target.fbo()), target.width(), target.height(),
                     d_->opts.linearOutput ? GL_SRGB8_ALPHA8 : GL_RGBA8};
  int flip = 1;
  int block = 0;
  mpv_render_param params[] = {{MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
                               {MPV_RENDER_PARAM_FLIP_Y, &flip},
                               {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
                               {MPV_RENDER_PARAM_INVALID, nullptr}};
  gl::enableSrgbWrite(d_->opts.linearOutput);
  mpv_render_context_render(d_->render, params);
  gl::enableSrgbWrite(false);
  d_->frameReady = false;
}

void MpvBackend::reportPresented() {
  if (d_->render) mpv_render_context_report_swap(d_->render);
}

const PlayerState& MpvBackend::state() const { return d_->state; }

PlaybackStats MpvBackend::stats() { return d_->stats; }

void MpvBackend::setPaused(bool paused) {
  int v = paused;
  mpv_set_property_async(d_->mpv, 0, "pause", MPV_FORMAT_FLAG, &v);
}

void MpvBackend::seek(double seconds, bool exact) {
  std::string t = std::to_string(seconds);
  const char* cmd[] = {"seek", t.c_str(), exact ? "absolute+exact" : "absolute+keyframes", nullptr};
  mpv_command_async(d_->mpv, 0, cmd);
}

void MpvBackend::seekRelative(double seconds) {
  std::string t = std::to_string(seconds);
  const char* cmd[] = {"seek", t.c_str(), "relative+exact", nullptr};
  mpv_command_async(d_->mpv, 0, cmd);
}

void MpvBackend::setAudioTrack(int64_t id) {
  mpv_set_property_async(d_->mpv, 0, "aid", MPV_FORMAT_INT64, &id);
}

void MpvBackend::setSubtitleTrack(int64_t id) {
  if (id <= 0) {
    setAsync(d_->mpv, "sid", "no");
    return;
  }
  mpv_set_property_async(d_->mpv, 0, "sid", MPV_FORMAT_INT64, &id);
}

void MpvBackend::setSubtitleScale(double scale) {
  mpv_set_property_async(d_->mpv, 0, "sub-scale", MPV_FORMAT_DOUBLE, &scale);
}

void MpvBackend::setSubtitlePosition(int pos) {
  int64_t p = pos;
  mpv_set_property_async(d_->mpv, 0, "sub-pos", MPV_FORMAT_INT64, &p);
}

void MpvBackend::setDisplayFps(double hz) {
  if (!d_ || !d_->mpv || !(hz > 0)) return;
  std::string v = std::to_string(hz);
  setAsync(d_->mpv, "display-fps-override", v);
  LOGI("mpv display-fps-override %.2f", hz);
}

void MpvBackend::setFrameLayout(const std::string& stereoMode, double aspect) {
  if (stereoMode.empty()) {
    const char* cmd[] = {"vf", "remove", "@layout", nullptr};
    mpv_command_async(d_->mpv, 0, cmd);
    return;
  }
  // Only relabels the frames: no conversion, and hardware frames pass.
  std::string f = "@layout:format:stereo-in=" + stereoMode;
  if (aspect > 0) {
    char dar[32];
    std::snprintf(dar, sizeof dar, ":dar=%.9f", aspect);
    f += dar;
  }
  const char* cmd[] = {"vf", "add", f.c_str(), nullptr};
  mpv_command_async(d_->mpv, 0, cmd);
}

void MpvBackend::setSubtitlesInPicture(bool on) { setAsync(d_->mpv, "sub-visibility", on ? "yes" : "no"); }

void MpvBackend::setVolume(double percent) {
  mpv_set_property_async(d_->mpv, 0, "volume", MPV_FORMAT_DOUBLE, &percent);
}

}  // namespace mt
