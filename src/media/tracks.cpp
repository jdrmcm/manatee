#include "media/tracks.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace mt::media {

namespace {

struct Lang {
  const char* code;
  const char* name;
  const char* aliases;  // space separated
};

// ISO 639-2 terminology codes, with the 639-1 and bibliographic forms.
const Lang kLangs[] = {
    {"eng", "English", "en"},          {"jpn", "Japanese", "ja jp"},
    {"zho", "Chinese", "zh chi cmn"},  {"yue", "Cantonese", ""},
    {"kor", "Korean", "ko"},           {"fra", "French", "fr fre"},
    {"deu", "German", "de ger"},       {"spa", "Spanish", "es"},
    {"ita", "Italian", "it"},          {"por", "Portuguese", "pt"},
    {"rus", "Russian", "ru"},          {"nld", "Dutch", "nl dut"},
    {"swe", "Swedish", "sv"},          {"nor", "Norwegian", "no nob nno nb nn"},
    {"dan", "Danish", "da"},           {"fin", "Finnish", "fi"},
    {"pol", "Polish", "pl"},           {"ces", "Czech", "cs cze"},
    {"slk", "Slovak", "sk slo"},       {"hun", "Hungarian", "hu"},
    {"ron", "Romanian", "ro rum"},     {"ell", "Greek", "el gre"},
    {"tur", "Turkish", "tr"},          {"ara", "Arabic", "ar"},
    {"heb", "Hebrew", "he"},           {"hin", "Hindi", "hi"},
    {"tha", "Thai", "th"},             {"vie", "Vietnamese", "vi"},
    {"ind", "Indonesian", "id"},       {"msa", "Malay", "ms may"},
    {"ukr", "Ukrainian", "uk"},        {"bul", "Bulgarian", "bg"},
    {"hrv", "Croatian", "hr"},         {"srp", "Serbian", "sr"},
    {"slv", "Slovenian", "sl"},        {"est", "Estonian", "et"},
    {"lav", "Latvian", "lv"},          {"lit", "Lithuanian", "lt"},
    {"isl", "Icelandic", "is ice"},    {"fas", "Persian", "fa per"},
    {"cat", "Catalan", "ca"},          {"tam", "Tamil", "ta"},
    {"tel", "Telugu", "te"},           {"fil", "Filipino", "tl tgl"},
};

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool hasWord(const std::string& text, const char* word) { return lower(text).find(word) != std::string::npos; }

const Lang* find(const std::string& code) {
  for (const Lang& l : kLangs) {
    if (code == l.code || code == lower(l.name)) return &l;
    std::string a = l.aliases;
    size_t at = 0;
    while (at < a.size()) {
      size_t sp = a.find(' ', at);
      if (sp == std::string::npos) sp = a.size();
      if (a.compare(at, sp - at, code) == 0) return &l;
      at = sp + 1;
    }
  }
  return nullptr;
}

int idOf(const std::string& want) { return want.size() > 1 && want[0] == '#' ? std::atoi(want.c_str() + 1) : 0; }

}  // namespace

std::string normLang(const std::string& code) {
  std::string s = lower(code);
  s.erase(0, s.find_first_not_of(" \t"));
  if (size_t cut = s.find_first_of("-_ "); cut != std::string::npos) s.resize(cut);
  if (s.empty() || s == "und" || s == "unk" || s == "mis" || s == "mul" || s == "zxx") return "";
  const Lang* l = find(s);
  return l ? l->code : s;
}

bool sameLang(const std::string& a, const std::string& b) {
  std::string x = normLang(a);
  return !x.empty() && x == normLang(b);
}

std::string langName(const std::string& code) {
  const Lang* l = find(normLang(code));
  return l ? l->name : code;
}

const std::vector<std::string>& commonLanguages() {
  static const std::vector<std::string> v = {"jpn", "eng", "kor", "zho", "fra", "deu", "spa", "ita"};
  return v;
}

bool isSignsTrack(const TrackInfo& t) {
  // The title says more than the flag: files flag full translations as
  // forced and the other way round.
  if (hasWord(t.title, "sign") || hasWord(t.title, "song") || hasWord(t.title, "forced")) return true;
  if (hasWord(t.title, "full") || hasWord(t.title, "dialog") || hasWord(t.title, "translation")) return false;
  return t.forced;
}

bool isCommentary(const TrackInfo& t) { return hasWord(t.title, "commentary"); }

int pickAudio(const std::vector<TrackInfo>& tracks, const std::string& lang) {
  int best = -1;
  long bestScore = -1;
  for (int i = 0; i < int(tracks.size()); ++i) {
    const TrackInfo& t = tracks[i];
    if (!sameLang(t.lang, lang)) continue;
    long score = (isCommentary(t) ? 0 : 4000) + (t.isDefault ? 1000 : 0) + std::min(t.channels, 99);
    if (score > bestScore) best = i, bestScore = score;
  }
  return best;
}

int pickSubtitle(const std::vector<TrackInfo>& tracks, const std::string& lang, bool preferSigns) {
  int best = -1, bestScore = -1;
  for (int i = 0; i < int(tracks.size()); ++i) {
    const TrackInfo& t = tracks[i];
    if (!sameLang(t.lang, lang)) continue;
    int score = (isSignsTrack(t) == preferSigns ? 8 : 0) + (isCommentary(t) ? 0 : 4) + (t.isDefault ? 2 : 0) +
                (t.external ? 0 : 1);
    if (score > bestScore) best = i, bestScore = score;
  }
  return best;
}

void chooseTracks(Playable& p, const SubtitlePrefs& server, const TrackPrefs& lib, const TrackPrefs& own) {
  chooseSubtitles(p, server);  // the server's preference, as before
  p.audioLanguage.clear();
  p.subtitleTrack.clear();
  p.subtitleSigns = false;

  // What the file has, in file order: embedded tracks get the player's
  // ids (1, 2, ...), external ones their place in p.subtitles.
  bool known = !p.item.sources.empty();
  std::vector<TrackInfo> audio, subs;
  if (known) {
    std::vector<MediaStream> streams = p.item.sources[0].streams;
    std::stable_sort(streams.begin(), streams.end(),
                     [](const MediaStream& a, const MediaStream& b) { return a.index < b.index; });
    for (const MediaStream& s : streams) {
      if (s.external) continue;
      TrackInfo t{0, s.language, s.title, s.isDefault, s.forced, false, s.channels};
      if (s.type == "Audio") {
        t.id = int(audio.size()) + 1;
        audio.push_back(t);
      } else if (s.type == "Subtitle") {
        t.id = int(subs.size()) + 1;
        subs.push_back(t);
      }
    }
  }
  for (int i = 0; i < int(p.subtitles.size()); ++i) {
    const ExternalSubtitle& s = p.subtitles[i];
    subs.push_back({i, s.language, s.title, s.isDefault, s.forced, true, 0});
  }

  // Audio: the show's or movie's own pick, else the library default.
  std::string wantA = !own.audio.empty() ? own.audio : lib.audio;
  std::string heard;  // language of the audio that will play
  if (int id = idOf(wantA); id > 0) {
    p.audioLanguage = wantA;
    if (id <= int(audio.size())) heard = audio[id - 1].lang;
  } else if (!wantA.empty() && (!known || pickAudio(audio, wantA) >= 0)) {
    p.audioLanguage = normLang(wantA);
    heard = p.audioLanguage;
  }
  if (p.audioLanguage.empty()) {
    for (auto& t : audio)
      if (t.isDefault && heard.empty()) heard = t.lang;
    if (heard.empty() && !audio.empty()) heard = audio[0].lang;
  }

  // Subtitles in `lang`: the best track of the kind asked for, embedded or
  // external. False if the file has none in that language.
  auto useLang = [&](const std::string& lang, bool signs) {
    int i = pickSubtitle(subs, lang, signs);
    if (i < 0 && known) return false;
    p.subtitlesOff = false;
    p.subtitleLanguage.clear();
    p.selectSubtitle = -1;
    if (i >= 0 && subs[i].external) {
      p.selectSubtitle = subs[i].id;
    } else {
      p.subtitleTrack = normLang(lang);
      p.subtitleSigns = signs;
      p.subtitleLanguage = p.subtitleTrack;  // mpv's own pick if the plan finds nothing
    }
    return true;
  };
  const std::string& wantS = !own.subtitles.empty() ? own.subtitles : lib.subtitles;
  if (wantS == "off") {
    p.subtitlesOff = true;
    p.selectSubtitle = -1;
    p.subtitleLanguage.clear();
  } else if (idOf(wantS) > 0) {
    p.subtitlesOff = false;
    p.subtitleLanguage.clear();
    p.selectSubtitle = -1;
    p.subtitleTrack = wantS;
  } else if (!wantS.empty()) {
    // A pick by hand keeps its kind; a library language shows signs only
    // when the audio is already in that language.
    size_t slash = wantS.find('/');
    std::string lang = wantS.substr(0, slash);
    bool signs = !own.subtitles.empty() ? slash != std::string::npos : sameLang(heard, lang);
    useLang(lang, signs);
  } else if (server.mode != "None") {
    // Auto: foreign audio gets full subtitles in the user's language.
    std::string mine = server.language.empty() ? "eng" : server.language;
    if (!normLang(heard).empty() && !sameLang(heard, mine)) useLang(mine, false);
  }
}

int resolveAudio(const std::vector<TrackInfo>& audio, const std::string& want) {
  if (int id = idOf(want); id > 0) {
    for (auto& t : audio)
      if (t.id == id) return id;
    return -1;
  }
  if (want.empty()) return -1;
  int i = pickAudio(audio, want);
  return i < 0 ? -1 : audio[i].id;
}

int resolveSubtitle(const std::vector<TrackInfo>& subs, const std::string& want, bool signs) {
  if (int id = idOf(want); id > 0) {
    for (auto& t : subs)
      if (t.id == id) return id;
    return -1;
  }
  if (want.empty()) return -1;
  int i = pickSubtitle(subs, want, signs);
  return i < 0 ? -1 : subs[i].id;
}

std::string audioPickValue(const TrackInfo& t) {
  std::string l = normLang(t.lang);
  return l.empty() ? "#" + std::to_string(t.id) : l;
}

std::string subtitlePickValue(const TrackInfo* t) {
  if (!t) return "off";
  std::string l = normLang(t->lang);
  if (l.empty()) return "#" + std::to_string(t->id);
  return isSignsTrack(*t) ? l + "/signs" : l;
}

std::string libraryScope(const std::string& libraryId) { return libraryId.empty() ? "" : "lib/" + libraryId; }

std::string ownScope(const Item& item) {
  if (item.kind == ItemKind::Episode && !item.seriesId.empty()) return "show/" + item.seriesId;
  if (item.kind == ItemKind::Movie || item.kind == ItemKind::Video) return "movie/" + item.id;
  return "";
}

std::string fileScope(const Item& item) { return item.id.empty() ? std::string() : "file/" + item.id; }

}  // namespace mt::media
