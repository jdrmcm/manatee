#include "browse/track_choice.h"

#include <algorithm>

#include "media/tracks.h"

namespace mt::browse {

namespace {

// Languages to offer: those found in the library that have a name, else
// common ones; the current choice is always there.
std::vector<std::string> offered(const std::vector<std::string>& found, const std::string& current) {
  std::vector<std::string> v;
  for (auto& l : found)
    if (media::langName(l) != l) v.push_back(l);  // codes with no name are left out
  if (v.empty()) v = media::commonLanguages();
  if (!current.empty() && current != "off" && std::find(v.begin(), v.end(), current) == v.end())
    v.insert(v.begin(), current);
  return v;
}

}  // namespace

LanguageChoice audioChoice(const media::LibraryLanguages& found, const media::TrackPrefs& prefs) {
  LanguageChoice c;
  c.options = {"Auto"};
  c.details = {"File default"};
  c.codes = {""};
  for (auto& l : offered(found.audio, prefs.audio)) {
    if (l == prefs.audio) c.selected = int(c.options.size());
    c.options.push_back(media::langName(l));
    c.codes.push_back(l);
  }
  return c;
}

LanguageChoice subtitleChoice(const media::LibraryLanguages& found, const media::TrackPrefs& prefs) {
  LanguageChoice c;
  c.options = {"Auto", "Off"};
  c.details = {"On for foreign audio", ""};
  c.codes = {"", "off"};
  c.selected = prefs.subtitles == "off" ? 1 : 0;
  for (auto& l : offered(found.subtitles, prefs.subtitles)) {
    if (l == prefs.subtitles) c.selected = int(c.options.size());
    c.options.push_back(media::langName(l));
    c.codes.push_back(l);
  }
  return c;
}

std::string audioLabel(const media::TrackPrefs& p) { return p.audio.empty() ? "Auto" : media::langName(p.audio); }

std::string subtitleLabel(const media::TrackPrefs& p) {
  return p.subtitles.empty() ? "Auto" : p.subtitles == "off" ? "Off" : media::langName(p.subtitles);
}

}  // namespace mt::browse
