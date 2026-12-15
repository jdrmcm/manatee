// Audio and subtitle choice: language codes, picking a track by language,
// and the plan for one file from the library default, the user's own pick
// for a show or movie, and the server's subtitle preference. Pure
// functions; the player resolves the plan against the tracks it finds.
#pragma once

#include <string>
#include <vector>

#include "media/model.h"

namespace mt::media {

// "ja", "jpn", "jp", "ja-JP" -> "jpn"; "chi", "zh", "zh-Hans" -> "zho".
// Lower case three letters where the code is known, else the input lower
// cased. Empty and "und" give "".
std::string normLang(const std::string& code);
bool sameLang(const std::string& a, const std::string& b);
// "Japanese"; the code itself when unknown.
std::string langName(const std::string& code);
// Common languages to offer when the library's own are not known.
const std::vector<std::string>& commonLanguages();

// One track as the picker sees it (from the server's stream list or the
// player's track list).
struct TrackInfo {
  int id = 0;
  std::string lang, title;
  bool isDefault = false, forced = false, external = false;
  int channels = 0;
};

// Signs and songs only: by the title when it says ("Signs & Songs",
// "Forced", "Full", "Dialogue"), else by the forced flag.
bool isSignsTrack(const TrackInfo& t);
bool isCommentary(const TrackInfo& t);

// Index of the best audio track in `lang`: not commentary, then the
// default flag, then most channels. -1 if none matches.
int pickAudio(const std::vector<TrackInfo>& tracks, const std::string& lang);
// Index of the best subtitle track in `lang`: full or signs-only as asked
// (the other kind if that is all there is), not commentary, then the
// default flag. -1 if none matches.
int pickSubtitle(const std::vector<TrackInfo>& tracks, const std::string& lang, bool preferSigns);

// Fills the track plan of `p` (audioLanguage, subtitle fields). `own` is
// the user's pick for this show or movie, `lib` the library default; the
// first set value wins. Without either, the server's preference decides
// as before. Uses the item's stream list to see what the file has.
void chooseTracks(Playable& p, const SubtitlePrefs& server, const TrackPrefs& lib, const TrackPrefs& own);

// Resolves a plan against the player's tracks. Audio: the track to select
// (-1 leaves the file's default). Subtitles: an embedded track, 0 for off,
// -1 to leave the player's own choice.
int resolveAudio(const std::vector<TrackInfo>& audio, const std::string& want);
int resolveSubtitle(const std::vector<TrackInfo>& subs, const std::string& want, bool signs);

// What to remember when the user picks a track by hand.
std::string audioPickValue(const TrackInfo& t);
std::string subtitlePickValue(const TrackInfo* t);  // null: off

// Where a choice is kept: "lib/<id>", "show/<series id>", "movie/<id>".
std::string libraryScope(const std::string& libraryId);
std::string ownScope(const Item& item);
// For what belongs to one file, not its whole show (the 3D layout):
// "file/<id>", empty without an id.
std::string fileScope(const Item& item);

}  // namespace mt::media
