// Facts a detail or person page shows, worked out from an item: the
// picture and sound badges from its streams, its languages, dates, money,
// ages and the time a film ends. Pure functions (the clock aside), so the
// tests can check them.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "media/model.h"

namespace mt::media {

// Picture and sound of an item's first media source.
struct TechInfo {
  std::string resolution;  // "4K", "HD", "SD"; empty without a video stream
  std::string hdr;         // "Dolby Vision", "HDR10+", "HDR10", "HLG", "HDR"; empty for SDR
  std::string videoCodec;  // "HEVC", "H.264", "AV1", ...
  std::string audio;       // the main track's format: "Dolby Atmos", "TrueHD", "DTS-HD MA", "Dolby Digital", ...
  std::string channels;    // the main track's layout: "7.1", "5.1", "Stereo", "Mono"
  bool atmos = false;      // any track has Atmos
  bool sdh = false;        // subtitles for the deaf and hard of hearing
  std::vector<std::string> audioLanguages, subtitleLanguages;  // names, file order, once each
};
TechInfo techInfo(const Item& item);
// The badges under a title: resolution, HDR, then the surround format and
// channels where they say more than stereo.
std::vector<std::string> techBadges(const TechInfo& t);

// "21:42", or "9:42 PM" on a 12 hour clock.
std::string clockText(int hour, int minute, bool twelveHour);
// Steam's own "24-hour clock" choice from the text of a user's
// sharedconfig.vdf (`"b24HourClock":true` in FriendsUIJSON): 1 for 24
// hours, 0 for 12, -1 when the file doesn't say.
int steam24HourClock(const std::string& sharedconfig);
// True for a 12 hour clock. Steam's setting wins (Steam starts apps with
// en_US, which would always say 12); the time locale (LC_ALL, LC_TIME,
// LANG) decides without it.
bool uses12HourClock();
// "Ends at 9:42 PM": now plus `secondsLeft`, local time. Empty when there
// is nothing left.
std::string endsAtText(double secondsLeft);

// "12 Mar 2021" from an ISO date ("12 March 2021" with `longMonth`).
// Empty when the date does not parse.
std::string dateText(const std::string& iso, bool longMonth = false);
// Whole years from one ISO date to another (an age), -1 if either is bad.
int yearsBetween(const std::string& fromIso, const std::string& toIso);
// Today as an ISO date, local time.
std::string todayIso();
// "$165 million", "$1.2 billion", "$850,000". Empty for 0.
std::string moneyText(int64_t usd);
// "850 MB", "4.2 GB", "120 GB".
std::string bytesText(int64_t bytes);
// "Behind the Scenes" for "BehindTheScenes"; "Extra" when empty.
std::string extraTypeName(const std::string& type);

// People of the given types ("Director", "Writer", ...), in order, each
// name once.
std::vector<Person> peopleOfType(const Item& item, const std::vector<std::string>& types);
// Names joined with commas, at most `max` of them.
std::string joinNames(const std::vector<Person>& people, size_t max);

}  // namespace mt::media
