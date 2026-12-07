#include "media/ytdlp.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "core/process.h"
#include "media/innertube.h"
#include "media/media_url.h"

namespace mt::media {

using nlohmann::json;

namespace ytdlp {

std::string formatSpec(int maxHeight) {
  std::string h = "[height<=" + std::to_string(maxHeight) + "]";
  std::string http = "[protocol^=http]";
  return "bv" + h + "[vcodec^=avc1]" + http + "+ba[acodec^=mp4a]" + http +  // H.264 + AAC
         "/bv" + h + http + "+ba" + http +                                   // any picture + sound
         "/b" + h + "/bv" + h + "+ba/b";                                     // HLS, anything
}

std::vector<std::string> resolveArgs(const std::vector<std::string>& base, const std::string& url, int maxHeight) {
  std::vector<std::string> v = base;
  for (const char* a : {"--no-playlist", "--no-progress", "-J", "-f"}) v.push_back(a);
  v.push_back(formatSpec(maxHeight));
  v.push_back("--");
  v.push_back(url);
  return v;
}

std::vector<std::string> downloadArgs(const std::vector<std::string>& base, const std::string& infoJson,
                                      const std::string& format, const std::string& outPath) {
  std::vector<std::string> v = base;
  for (const char* a : {"--load-info-json"}) v.push_back(a);
  v.push_back(infoJson);
  v.push_back("-f");
  v.push_back(format);
  v.push_back("-o");
  v.push_back(outPath);
  for (const char* a : {"--continue", "--no-mtime", "--newline", "--progress-template",
                        "download:MTP %(progress.downloaded_bytes)s %(progress.total_bytes)s "
                        "%(progress.total_bytes_estimate)s %(progress.speed)s"})
    v.push_back(a);
  return v;
}

namespace {

std::string str(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

double num(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_number() ? it->get<double>() : 0.0;
}

int64_t sizeOf(const json& f) {
  double s = num(f, "filesize");
  if (s <= 0) s = num(f, "filesize_approx");
  return int64_t(s);
}

std::vector<std::string> headersOf(const json& f) {
  std::vector<std::string> out;
  auto h = f.find("http_headers");
  if (h == f.end() || !h->is_object()) return out;
  for (auto& [k, v] : h->items())
    if (v.is_string()) out.push_back(k + ": " + v.get<std::string>());
  return out;
}

bool hasVideo(const json& f) { return str(f, "vcodec") != "none"; }

// Bytes of one format: its size, else its bitrate over the length.
int64_t bytesOf(const json& f, double duration) {
  int64_t s = sizeOf(f);
  if (s <= 0 && duration > 0) s = int64_t(num(f, "tbr") * 1000 / 8 * duration);
  return s;
}

// What formatSpec(cap) picks, worked out from the format list: the best
// H.264 picture over HTTP up to `cap` with the best AAC sound, else any
// picture with any sound. Approximate where yt-dlp's own ranking differs.
std::vector<WebQuality> qualitiesOf(const json& formats, double duration) {
  std::vector<WebQuality> out;
  if (!formats.is_array()) return out;
  auto http = [](const json& f) { return str(f, "protocol").rfind("http", 0) == 0; };
  auto better = [](const json* a, const json& b) {
    if (!a) return true;
    double ha = num(*a, "height"), hb = num(b, "height");
    if (hb != ha) return hb > ha;
    if (num(b, "fps") != num(*a, "fps")) return num(b, "fps") > num(*a, "fps");
    return num(b, "tbr") > num(*a, "tbr");
  };
  auto bestAudio = [&](bool aac) {
    const json* best = nullptr;
    for (auto& f : formats) {
      if (!f.is_object() || hasVideo(f) || str(f, "acodec") == "none" || str(f, "acodec").empty() || !http(f)) continue;
      if (aac && str(f, "acodec").rfind("mp4a", 0) != 0) continue;
      if (!best || num(f, "abr") > num(*best, "abr")) best = &f;
    }
    return best;
  };
  const json* aac = bestAudio(true);
  const json* anyAudio = bestAudio(false);
  for (int cap : {1080, 720, 480, 360}) {
    const json* avc = nullptr;
    const json* any = nullptr;
    for (auto& f : formats) {
      if (!f.is_object() || !hasVideo(f) || str(f, "acodec") != "none" || !http(f)) continue;
      if (num(f, "height") <= 0 || num(f, "height") > cap) continue;
      if (str(f, "vcodec").rfind("avc1", 0) == 0 && better(avc, f)) avc = &f;
      if (better(any, f)) any = &f;
    }
    const json* v = avc && aac ? avc : any;
    const json* a = avc && aac ? aac : anyAudio;
    if (!v) continue;
    WebQuality q;
    q.height = int(num(*v, "height"));
    q.bytes = bytesOf(*v, duration) + (a ? bytesOf(*a, duration) : 0);
    if (!out.empty() && out.back().height == q.height) continue;
    out.push_back(q);
  }
  return out;
}

}  // namespace

int rowHeight(const std::string& source, int fallback) {
  if (source.rfind("ytdlp:", 0) != 0) return fallback;
  int h = std::atoi(source.c_str() + 6);
  return h > 0 ? h : fallback;
}

bool parseInfo(const std::string& text, WebVideo& out) {
  json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return false;
  std::string type = str(j, "_type");
  if (!type.empty() && type != "video") return false;  // a playlist or channel
  std::string id = str(j, "id");
  std::string extractor = str(j, "extractor_key");
  if (extractor.empty()) extractor = str(j, "extractor");
  if (id.empty()) return false;
  Item& it = out.item;
  it.id = webItemId(extractor, id);
  it.kind = ItemKind::Video;
  it.name = str(j, "title");
  if (it.name.empty()) it.name = str(j, "fulltitle");
  it.overview = str(j, "description");
  it.runtime = num(j, "duration");
  it.channel = str(j, "channel");
  if (it.channel.empty()) it.channel = str(j, "uploader");
  it.channelId = str(j, "channel_id");
  it.webUrl = str(j, "webpage_url");
  if (it.webUrl.empty()) it.webUrl = str(j, "original_url");
  std::string date = str(j, "upload_date");  // YYYYMMDD
  if (date.size() == 8) {
    it.premiereDate = date.substr(0, 4) + "-" + date.substr(4, 2) + "-" + date.substr(6, 2);
    it.year = std::atoi(date.substr(0, 4).c_str());
  }
  // YouTube's plain thumbnail address is stable; others give one.
  std::string thumb = isYoutubeId(it.id) ? "https://i.ytimg.com/vi/" + id + "/hqdefault.jpg" : str(j, "thumbnail");
  if (thumb.rfind("https://", 0) == 0) {
    it.thumb = {"web", ImageKind::Thumb, thumb, 0};
    it.primaryAspect = 16.f / 9.f;
  }
  out.live = j.value("is_live", false);
  it.views = innertube::viewsText(num(j, "view_count"));
  it.published = innertube::dateText(date);
  out.qualities = qualitiesOf(j.contains("formats") ? j["formats"] : json(), it.runtime);

  out.videoUrl.clear();
  out.audioUrl.clear();
  out.size = 0;
  auto req = j.find("requested_formats");
  if (req != j.end() && req->is_array() && !req->empty()) {
    for (auto& f : *req) {
      if (hasVideo(f) && out.videoUrl.empty()) {
        out.videoUrl = str(f, "url");
        out.videoFormat = str(f, "format_id");
        out.videoExt = str(f, "ext");
        out.headers = headersOf(f);
      } else if (out.audioUrl.empty()) {
        out.audioUrl = str(f, "url");
        out.audioFormat = str(f, "format_id");
        out.audioExt = str(f, "ext");
        if (out.headers.empty()) out.headers = headersOf(f);
      }
      out.size += bytesOf(f, it.runtime);
    }
    if (out.videoUrl.empty()) {  // sound only
      out.videoUrl = out.audioUrl, out.videoFormat = out.audioFormat, out.videoExt = out.audioExt;
      out.audioUrl.clear(), out.audioFormat.clear(), out.audioExt.clear();
    }
  } else {
    out.videoUrl = str(j, "url");
    out.videoFormat = str(j, "format_id");
    out.videoExt = str(j, "ext");
    out.headers = headersOf(j);
    out.size = bytesOf(j, it.runtime);
  }
  MediaSource src;
  src.id = out.videoFormat;
  src.container = out.videoExt;
  src.size = out.size;
  it.sources = {src};
  return !out.videoUrl.empty();
}

bool parseProgress(const std::string& line, int64_t& done, int64_t& total, double& rate) {
  if (line.rfind("MTP ", 0) != 0) return false;
  std::istringstream in(line.substr(4));
  std::string a, b, c, d;
  if (!(in >> a >> b >> c >> d)) return false;
  auto val = [](const std::string& s) { return s == "NA" ? -1.0 : std::strtod(s.c_str(), nullptr); };
  if (val(a) < 0) return false;
  done = int64_t(val(a));
  double t = val(b) > 0 ? val(b) : val(c);
  total = t > 0 ? int64_t(t) : 0;
  rate = std::max(0.0, val(d));
  return true;
}

int64_t overallTotal(int64_t expected, int64_t before, int64_t done, int64_t partTotal, bool lastPart) {
  int64_t got = before + std::max<int64_t>(0, done);
  if (expected > 0) return std::max(expected, got);
  if (lastPart && partTotal > 0) return std::max(before + partTotal, got);
  return 0;
}

bool retryable(const std::string& err, std::string& message) {
  auto has = [&](const char* s) { return err.find(s) != std::string::npos; };
  // The last ERROR line, without yt-dlp's prefix, for the log.
  if (has("Private video") || has("Video unavailable") || has("This video is unavailable") ||
      has("has been removed") || has("account associated with this video has been terminated")) {
    message = "Video unavailable";
    return false;
  }
  if (has("Sign in to confirm your age") || has("age-restricted") || has("inappropriate for some users")) {
    message = "Needs a signed-in account (age check)";
    return false;
  }
  if (has("members-only") || has("Join this channel")) {
    message = "Members only";
    return false;
  }
  if (has("Unsupported URL") || has("is not a valid URL")) {
    message = "This address has no video yt-dlp can read";
    return false;
  }
  if (has("Requested format is not available")) {
    message = "No stream to play";
    return false;
  }
  if (has("Sign in to confirm you") || has("not a bot")) {
    message = "YouTube wants a sign-in from this network";
    return true;
  }
  if (has("This content isn't available, try again later") || has("HTTP Error 429")) {
    message = "YouTube limits requests, trying later";
    return true;
  }
  if (has("Premieres in") || has("live event will begin")) {
    message = "Not started yet";
    return true;
  }
  if (has("n challenge") || has("JS runtime") || has("javascript runtime")) {
    message = "yt-dlp needs Deno; update the tools";
    return false;
  }
  message = "yt-dlp failed";
  return true;
}

bool needsAccount(const std::string& err) {
  auto has = [&](const char* s) { return err.find(s) != std::string::npos; };
  return has("Sign in to confirm your age") || has("age-restricted") || has("inappropriate for some users") ||
         has("members-only") || has("Join this channel") || has("channel's members") || has("Private video") ||
         has("This video is private");
}

std::vector<std::string> cookiesArgs(const std::string& home) {
  std::string spec = "firefox";
  // Flathub's Firefox keeps its profiles in one of these (newer builds
  // moved to the XDG layout).
  for (const char* rel : {"/.var/app/org.mozilla.firefox/config/mozilla/firefox",
                          "/.var/app/org.mozilla.firefox/.mozilla/firefox"}) {
    std::error_code ec;
    if (!home.empty() && std::filesystem::is_directory(home + rel, ec)) {
      spec += ":" + home + rel;
      break;
    }
  }
  return {"--cookies-from-browser", spec};
}

}  // namespace ytdlp

namespace {

std::string lastError(const std::string& err) {
  std::string last;
  std::istringstream in(err);
  std::string line;
  while (std::getline(in, line))
    if (line.rfind("ERROR:", 0) == 0) last = line;
  return last.empty() ? err.substr(0, 300) : last;
}

}  // namespace

ProcessResult YtdlpSource::runResolve(const std::vector<std::string>& base, const std::string& url, int height,
                                      const std::shared_ptr<std::atomic<bool>>& cancel, bool& usedCookies) {
  ProcessOptions o;
  o.timeoutMs = 90000;
  o.cancel = cancel;
  usedCookies = false;
  ProcessResult r = runProcess(ytdlp::resolveArgs(base, url, height), o);
  if (r.ok() || r.cancelled || !tools_->cookiesFallback() || !ytdlp::needsAccount(r.err)) return r;
  // Only this video, only after the anonymous try failed for want of an
  // account.
  const char* home = std::getenv("HOME");
  std::vector<std::string> withCookies = base;
  for (auto& a : ytdlp::cookiesArgs(home ? home : "")) withCookies.push_back(a);
  LOGI("yt-dlp: the video needs an account, trying again with Firefox's cookies");
  ProcessResult again = runProcess(ytdlp::resolveArgs(withCookies, url, height), o);
  if (!again.ok()) {
    LOGW("yt-dlp: with cookies too: %s", lastError(again.err).c_str());
    return again.cancelled ? again : r;
  }
  usedCookies = true;
  return again;
}

bool YtdlpSource::resolve(const std::string& url, WebVideo& out, std::string& error,
                          const std::shared_ptr<std::atomic<bool>>& cancel) {
  std::vector<std::string> base = tools_->ytdlpCommand();
  if (base.empty()) {
    error = "yt-dlp is not installed";
    return false;
  }
  if (!tools_->networkAllowed()) {
    error = "Network is off";
    return false;
  }
  bool cookies = false;
  ProcessResult r = runResolve(base, url, maxHeight, cancel, cookies);
  if (!r.ok()) {
    if (r.cancelled) {
      error = "Stopped";
      return false;
    }
    ytdlp::retryable(r.err, error);
    if (r.timedOut) error = "yt-dlp took too long";
    LOGW("yt-dlp: resolve failed (%d): %s", r.exitCode, lastError(r.err).c_str());
    return false;
  }
  if (!ytdlp::parseInfo(r.out, out)) {
    error = "No single video at this address";
    return false;
  }
  if (out.item.webUrl.empty()) out.item.webUrl = url;
  // Which YouTube client the streams are for (c=WEB, TVHTML5, ...), and the
  // formats: enough to tell a failing stream apart without its address.
  std::string client;
  if (size_t c = out.videoUrl.find("&c="); c != std::string::npos)
    client = out.videoUrl.substr(c + 3, out.videoUrl.find('&', c + 3) - c - 3);
  LOGI("yt-dlp: resolved, formats %s%s%s%s%s", out.videoFormat.c_str(), out.audioFormat.empty() ? "" : "+",
       out.audioFormat.c_str(), client.empty() ? "" : ", client ", client.c_str());
  return true;
}

WebSource::Result YtdlpSource::fetch(Job& job, std::string& error) {
  DownloadRow& row = *job.row;
  WebVideo v;
  std::vector<std::string> base = tools_->ytdlpCommand();
  if (base.empty()) {
    error = "yt-dlp is not installed";
    return Result::Failed;
  }
  // Fresh stream addresses for each try: the old ones expire.
  int height = ytdlp::rowHeight(row.source, maxHeight);
  bool cookies = false;
  ProcessResult r = runResolve(base, row.sourceUrl, height, job.cancel, cookies);
  if (r.cancelled) return Result::Stopped;
  if (cookies) {
    const char* home = std::getenv("HOME");
    for (auto& a : ytdlp::cookiesArgs(home ? home : "")) base.push_back(a);
  }
  if (!r.ok()) {
    bool again = ytdlp::retryable(r.err, error);
    LOGW("yt-dlp: resolve for download failed (%d): %s", r.exitCode, lastError(r.err).c_str());
    return again ? Result::Retry : Result::Failed;
  }
  if (!ytdlp::parseInfo(r.out, v)) {
    error = "No single video at this address";
    return Result::Failed;
  }
  if (v.live) {
    error = "Live streams can't be downloaded";
    return Result::Failed;
  }
  // Keep the id the row was queued under and the pictures and channel the
  // YouTube page had (yt-dlp has no channel picture); take the rest.
  std::string id = row.itemId;
  Item fresh = v.item;
  const Item& queued = row.item;
  fresh.id = id;
  if (fresh.webUrl.empty()) fresh.webUrl = row.sourceUrl;
  if (queued.thumb.valid()) fresh.thumb = queued.thumb;
  if (queued.backdrop.valid()) fresh.backdrop = queued.backdrop;
  if (queued.channelThumb.valid()) fresh.channelThumb = queued.channelThumb;
  if (fresh.channel.empty()) fresh.channel = queued.channel;
  if (fresh.channelId.empty()) fresh.channelId = queued.channelId;
  row.item = fresh;
  // The total from the start: the chosen formats' sizes, summed.
  if (v.size > 0) {
    row.total = v.size;
    if (job.progress) job.progress(std::min(row.done, v.size), v.size, 0);
  }
  if (v.size > 0 && job.roomFor && !job.roomFor(v.size - row.done)) {
    error = "Not enough space";
    return Result::NoSpace;
  }
  std::string info = job.dir + "/info.json";
  {
    std::ofstream f(info, std::ios::trunc);
    f << r.out;
    if (!f) {
      error = "Can't write";
      return Result::Failed;
    }
  }
  struct Part {
    std::string format, ext, name;
  };
  std::vector<Part> parts = {{v.videoFormat, v.videoExt, "media"}};
  if (!v.audioFormat.empty()) parts.push_back({v.audioFormat, v.audioExt, "audio"});
  int64_t before = 0;
  for (size_t i = 0; i < parts.size(); ++i) {
    const Part& p = parts[i];
    bool last = i + 1 == parts.size();
    std::string file = p.name + "." + (p.ext.empty() ? "mkv" : p.ext);
    std::string path = job.dir + "/" + file;
    int64_t partTotal = 0;
    ProcessOptions d;
    d.cancel = job.cancel;
    d.keepOut = false;
    d.onLine = [&](const std::string& line) {
      int64_t done = 0, total = 0;
      double rate = 0;
      if (!ytdlp::parseProgress(line, done, total, rate)) return;
      partTotal = std::max(partTotal, total);
      // One count across both files, from 0 to the total once.
      if (job.progress) job.progress(before + done, ytdlp::overallTotal(v.size, before, done, partTotal, last), rate);
    };
    ProcessResult dr = runProcess(ytdlp::downloadArgs(base, info, p.format, path), d);
    if (dr.cancelled) return Result::Stopped;
    if (!dr.ok() || ::access(path.c_str(), R_OK) != 0) {
      bool again = ytdlp::retryable(dr.err, error);
      if (dr.err.find("No space left") != std::string::npos) {
        error = "Disk full";
        return Result::NoSpace;
      }
      LOGW("yt-dlp: download failed (%d): %s", dr.exitCode, lastError(dr.err).c_str());
      return again ? Result::Retry : Result::Failed;
    }
    std::error_code ec;
    int64_t got = int64_t(std::filesystem::file_size(path, ec));
    before += ec ? partTotal : got;
    if (p.name == "media")
      row.file = file;
    else
      row.files.audioFile = file;
  }
  row.total = before;
  if (!row.item.sources.empty()) row.item.sources[0].size = before;
  LOGI("yt-dlp: downloaded %lld bytes in %zu part(s)", (long long)before, parts.size());
  return Result::Done;
}

}  // namespace mt::media
