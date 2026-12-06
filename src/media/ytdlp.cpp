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

}  // namespace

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
      out.size += sizeOf(f);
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
    out.size = sizeOf(j);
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
  ProcessOptions o;
  o.timeoutMs = 90000;
  o.cancel = cancel;
  ProcessResult r = runProcess(ytdlp::resolveArgs(base, url, maxHeight), o);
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
  return true;
}

WebSource::Result YtdlpSource::fetch(Job& job, std::string& error) {
  DownloadRow& row = *job.row;
  WebVideo v;
  ProcessOptions o;
  o.timeoutMs = 90000;
  o.cancel = job.cancel;
  std::vector<std::string> base = tools_->ytdlpCommand();
  if (base.empty()) {
    error = "yt-dlp is not installed";
    return Result::Failed;
  }
  // Fresh stream addresses for each try: the old ones expire.
  ProcessResult r = runProcess(ytdlp::resolveArgs(base, row.sourceUrl, maxHeight), o);
  if (r.cancelled) return Result::Stopped;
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
  // Keep the id the row was queued under; take the rest.
  std::string id = row.itemId;
  Item fresh = v.item;
  fresh.id = id;
  if (fresh.webUrl.empty()) fresh.webUrl = row.sourceUrl;
  row.item = fresh;
  if (v.size > 0) row.total = v.size;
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
  for (auto& p : parts) {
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
      int64_t all = v.size > 0 ? v.size : before + total;
      if (job.progress) job.progress(before + done, all, rate);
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
