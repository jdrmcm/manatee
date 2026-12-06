// A library's default audio and subtitle language, as the library page and
// Settings offer them: the popup's options and what a pick sets.
#pragma once

#include <string>
#include <vector>

#include "media/model.h"

namespace mt::browse {

struct LanguageChoice {
  std::vector<std::string> options, details;
  int selected = 0;
  std::vector<std::string> codes;  // per option: "", "off" or a language
};

LanguageChoice audioChoice(const media::LibraryLanguages& found, const media::TrackPrefs& prefs);
LanguageChoice subtitleChoice(const media::LibraryLanguages& found, const media::TrackPrefs& prefs);
// "Auto", "Off" or the language's name.
std::string audioLabel(const media::TrackPrefs& prefs);
std::string subtitleLabel(const media::TrackPrefs& prefs);

}  // namespace mt::browse
