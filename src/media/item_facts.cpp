#include "media/item_facts.h"

#include <langinfo.h>
#include <locale.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "media/tracks.h"

namespace mt::media {

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool has(const std::string& text, const char* word) { return lower(text).find(word) != std::string::npos; }

std::string codecName(const std::string& c) {
  std::string k = lower(c);
  if (k == "hevc" || k == "h265") return "HEVC";
  if (k == "h264" || k == "avc") return "H.264";
  if (k == "av1") return "AV1";
  if (k == "vp9") return "VP9";
  if (k == "vp8") return "VP8";
  if (k == "mpeg2video") return "MPEG-2";
  if (k == "vc1") return "VC-1";
  for (char& ch : k) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  return k;
}

std::string audioName(const MediaStream& s) {
  std::string c = lower(s.codec), p = s.profile;
  if (has(p, "atmos")) return "Dolby Atmos";
  if (c == "truehd" || c == "mlp") return "TrueHD";
  if (c == "dts" || c == "dca") {
    if (has(p, "dts:x") || has(p, "dts-x")) return "DTS:X";
    if (has(p, "ma")) return "DTS-HD MA";
    if (has(p, "hra") || has(p, "hd")) return "DTS-HD";
    return "DTS";
  }
  if (c == "eac3") return "Dolby Digital Plus";
  if (c == "ac3") return "Dolby Digital";
  if (c == "aac") return "AAC";
  if (c == "flac") return "FLAC";
  if (c == "opus") return "Opus";
  if (c == "mp3") return "MP3";
  if (c.rfind("pcm", 0) == 0) return "PCM";
  return codecName(s.codec);
}

std::string layoutName(const MediaStream& s) {
  const std::string& l = s.channelLayout;
  // "5.1(side)", "7.1", "stereo"
  if (l.size() >= 3 && std::isdigit(static_cast<unsigned char>(l[0])) && l[1] == '.') return l.substr(0, 3);
  switch (s.channels) {
    case 8: return "7.1";
    case 7: return "6.1";
    case 6: return "5.1";
    case 2: return "Stereo";
    case 1: return "Mono";
  }
  if (has(l, "stereo")) return "Stereo";
  if (has(l, "mono")) return "Mono";
  return {};
}

// Year, month, day of an ISO date; false if it does not parse.
bool ymd(const std::string& iso, int& y, int& m, int& d) {
  if (iso.size() < 10 || iso[4] != '-' || iso[7] != '-') return false;
  for (int i : {0, 1, 2, 3, 5, 6, 8, 9})
    if (!std::isdigit(static_cast<unsigned char>(iso[i]))) return false;
  y = std::atoi(iso.c_str());
  m = std::atoi(iso.c_str() + 5);
  d = std::atoi(iso.c_str() + 8);
  return m >= 1 && m <= 12 && d >= 1 && d <= 31 && y > 0;
}

}  // namespace

TechInfo techInfo(const Item& item) {
  TechInfo t;
  if (item.sources.empty()) return t;
  const MediaSource& src = item.sources[0];
  const MediaStream* video = nullptr;
  const MediaStream* audio = nullptr;
  for (const MediaStream& s : src.streams) {
    if (s.type == "Video" && !video) video = &s;
    if (s.type == "Audio") {
      // The default track, else the first that is not commentary.
      if (!audio || (s.isDefault && !audio->isDefault) ||
          (!audio->isDefault && has(audio->title, "commentary") && !has(s.title, "commentary")))
        audio = &s;
      if (has(s.profile, "atmos")) t.atmos = true;
      std::string lang = normLang(s.language);
      if (!lang.empty()) {
        std::string name = langName(lang);
        if (std::find(t.audioLanguages.begin(), t.audioLanguages.end(), name) == t.audioLanguages.end())
          t.audioLanguages.push_back(name);
      }
    }
    if (s.type == "Subtitle") {
      if (has(s.title, "sdh") || has(s.title, "hearing")) t.sdh = true;
      std::string lang = normLang(s.language);
      if (!lang.empty()) {
        std::string name = langName(lang);
        if (std::find(t.subtitleLanguages.begin(), t.subtitleLanguages.end(), name) == t.subtitleLanguages.end())
          t.subtitleLanguages.push_back(name);
      }
    }
  }
  if (video) {
    int w = video->width, h = video->height;
    t.resolution = w >= 3200 || h >= 2000 ? "4K" : w >= 1200 || h >= 700 ? "HD" : w > 0 ? "SD" : "";
    std::string r = video->videoRangeType;
    if (r.rfind("DOVI", 0) == 0)
      t.hdr = "Dolby Vision";
    else if (r == "HDR10Plus")
      t.hdr = "HDR10+";
    else if (r == "HDR10")
      t.hdr = "HDR10";
    else if (r == "HLG")
      t.hdr = "HLG";
    else if (r.empty() && !video->videoRange.empty() && video->videoRange != "SDR")
      t.hdr = "HDR";
    if (!video->codec.empty()) t.videoCodec = codecName(video->codec);
  }
  if (audio) {
    t.audio = audioName(*audio);
    t.channels = layoutName(*audio);
  }
  return t;
}

std::vector<std::string> techBadges(const TechInfo& t) {
  std::vector<std::string> out;
  if (!t.resolution.empty()) out.push_back(t.resolution);
  if (!t.hdr.empty()) out.push_back(t.hdr);
  if (t.atmos)
    out.push_back("Dolby Atmos");
  else if (t.audio == "TrueHD" || t.audio.rfind("DTS", 0) == 0)
    out.push_back(t.audio);
  if (t.channels == "5.1" || t.channels == "7.1" || t.channels == "6.1") out.push_back(t.channels);
  if (t.sdh) out.push_back("SDH");
  return out;
}

std::string clockText(int hour, int minute, bool twelveHour) {
  char buf[40];
  if (twelveHour) {
    int h = hour % 12;
    std::snprintf(buf, sizeof buf, "%d:%02d %s", h == 0 ? 12 : h, minute, hour < 12 ? "AM" : "PM");
  } else {
    std::snprintf(buf, sizeof buf, "%02d:%02d", hour, minute);
  }
  return buf;
}

int steam24HourClock(const std::string& sharedconfig) {
  // Inside a JSON string in the VDF, so the quotes come escaped.
  for (const char* key : {"\\\"b24HourClock\\\":", "\"b24HourClock\":"}) {
    size_t at = sharedconfig.find(key);
    if (at == std::string::npos) continue;
    at += std::string(key).size();
    if (sharedconfig.compare(at, 4, "true") == 0) return 1;
    if (sharedconfig.compare(at, 5, "false") == 0) return 0;
  }
  return -1;
}

namespace {

// The setting from the Steam user who used this machine last: the newest
// userdata/<id>/7/remote/sharedconfig.vdf.
int steamClockSetting() {
  namespace fs = std::filesystem;
  const char* home = std::getenv("HOME");
  if (!home) return -1;
  std::error_code ec;
  fs::path newest;
  fs::file_time_type newestTime{};
  for (const char* root : {"/.steam/steam/userdata", "/.local/share/Steam/userdata"}) {
    fs::path dir = fs::path(home).concat(root);
    for (const auto& user : fs::directory_iterator(dir, ec)) {
      fs::path f = user.path() / "7" / "remote" / "sharedconfig.vdf";
      auto t = fs::last_write_time(f, ec);
      if (ec) continue;
      if (newest.empty() || t > newestTime) newest = f, newestTime = t;
    }
    if (!newest.empty()) break;
  }
  if (newest.empty()) return -1;
  std::ifstream in(newest);
  std::stringstream text;
  text << in.rdbuf();
  return steam24HourClock(text.str());
}

}  // namespace

bool uses12HourClock() {
  static const bool twelve = [] {
    if (int steam = steamClockSetting(); steam >= 0) return steam == 0;
    // The locale's own time format, without touching the process locale
    // (number parsing depends on it).
    locale_t loc = newlocale(LC_TIME_MASK, "", locale_t(0));
    if (!loc) return false;
    std::string fmt = nl_langinfo_l(T_FMT, loc);
    freelocale(loc);
    return fmt.find("%r") != std::string::npos || fmt.find("%I") != std::string::npos ||
           fmt.find("%l") != std::string::npos || fmt.find("%p") != std::string::npos;
  }();
  return twelve;
}

std::string endsAtText(double secondsLeft) {
  if (secondsLeft < 30) return {};
  std::time_t end = std::time(nullptr) + std::time_t(secondsLeft + 30);  // to the nearest minute
  std::tm tm{};
  localtime_r(&end, &tm);
  return "Ends at " + clockText(tm.tm_hour, tm.tm_min, uses12HourClock());
}

std::string dateText(const std::string& iso, bool longMonth) {
  static const char* months[] = {"January", "February", "March",     "April",   "May",      "June",
                                 "July",    "August",   "September", "October", "November", "December"};
  int y, m, d;
  if (!ymd(iso, y, m, d)) return {};
  std::string name = months[m - 1];
  if (!longMonth) name = name.substr(0, 3);
  return std::to_string(d) + " " + name + " " + std::to_string(y);
}

int yearsBetween(const std::string& from, const std::string& to) {
  int y1, m1, d1, y2, m2, d2;
  if (!ymd(from, y1, m1, d1) || !ymd(to, y2, m2, d2)) return -1;
  int years = y2 - y1;
  if (m2 < m1 || (m2 == m1 && d2 < d1)) --years;
  return years < 0 ? -1 : years;
}

std::string todayIso() {
  std::time_t now = std::time(nullptr);
  std::tm tm{};
  localtime_r(&now, &tm);
  char buf[40];
  std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
  return buf;
}

std::string bytesText(int64_t b) {
  char buf[32];
  double gb = double(b) / 1e9;
  if (gb >= 100) std::snprintf(buf, sizeof buf, "%.0f GB", gb);
  else if (gb >= 1) std::snprintf(buf, sizeof buf, "%.1f GB", gb);
  else std::snprintf(buf, sizeof buf, "%.0f MB", b <= 0 ? 0.0 : std::max(1.0, double(b) / 1e6));
  return buf;
}

std::string moneyText(int64_t usd) {
  if (usd <= 0) return {};
  char buf[48];
  if (usd >= 1000000000) {
    double b = double(usd) / 1e9;
    std::snprintf(buf, sizeof buf, b >= 10 ? "$%.0f billion" : "$%.1f billion", b);
  } else if (usd >= 1000000) {
    double m = double(usd) / 1e6;
    std::snprintf(buf, sizeof buf, m >= 10 ? "$%.0f million" : "$%.1f million", m);
  } else {
    std::string digits = std::to_string(usd), out;
    for (size_t i = 0; i < digits.size(); ++i) {
      if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
      out += digits[i];
    }
    return "$" + out;
  }
  std::string s = buf;
  // "$1.0 billion" reads better as "$1 billion".
  if (auto at = s.find(".0 "); at != std::string::npos) s.erase(at, 2);
  return s;
}

std::string extraTypeName(const std::string& type) {
  if (type.empty() || type == "Unknown") return "Extra";
  if (type == "BehindTheScenes") return "Behind the Scenes";
  if (type == "DeletedScene") return "Deleted Scene";
  if (type == "ThemeSong") return "Theme Song";
  if (type == "ThemeVideo") return "Theme Video";
  // "Featurette", "Interview", "Trailer", "Clip", "Scene", "Short", "Sample"
  return type;
}

std::vector<Person> peopleOfType(const Item& item, const std::vector<std::string>& types) {
  std::vector<Person> out;
  for (const Person& p : item.people) {
    if (std::find(types.begin(), types.end(), p.type) == types.end()) continue;
    bool dup = false;
    for (const Person& o : out) dup |= o.name == p.name;
    if (!dup) out.push_back(p);
  }
  return out;
}

std::string joinNames(const std::vector<Person>& people, size_t max) {
  std::string s;
  for (size_t i = 0; i < people.size() && i < max; ++i) s += (i ? ", " : "") + people[i].name;
  return s;
}

}  // namespace mt::media
