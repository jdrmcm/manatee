// Typed access to the offline tables in the local store (schema version 4):
//
//   downloads      one row per movie, episode or web video asked for:
//                  state, where the files are, byte counts, the item as
//                  downloaded, and its source (Jellyfin, a URL, yt-dlp)
//   offline_items  show and season metadata for the offline pages
//   user_state     playback position and played state made on this device,
//                  `dirty` until the server has it
//   track_prefs    audio and subtitle choice per library, show or movie
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "media/cache_store.h"
#include "media/model.h"

namespace mt::media {

// Side files of one download, relative to its folder.
struct DownloadFiles {
  struct Subtitle {
    std::string file, title, language, codec;
    bool isDefault = false, forced = false;
  };
  std::vector<Subtitle> subtitles;
  std::string trickplayDir;  // empty: none
  bool extrasDone = false;   // artwork, subtitles and trickplay fetched
  std::string audioFile;     // sound in a file of its own (yt-dlp), else empty
};

struct DownloadRow {
  std::string itemId;
  ItemKind kind = ItemKind::Movie;
  std::string seriesId, seasonId;
  DownloadState state = DownloadState::Queued;
  std::string error;
  std::string volume;  // volume id
  std::string folder;  // relative to the volume's downloads folder
  std::string file;    // media file name in the folder
  int64_t total = 0, done = 0;
  int64_t synced = 0;  // bytes of the partial file known to be on disk
  int64_t extra = 0;   // bytes of side files
  int64_t added = 0, completed = 0;  // Unix seconds
  int64_t order = 0;   // queue order (row id)
  Item item;
  DownloadFiles files;
  // Where it comes from: empty for the Jellyfin server, "direct" for a
  // media file address, "ytdlp" for a page yt-dlp reads.
  std::string source;
  std::string sourceUrl;
};

// Position and played state saved on this device. `updated` in Unix
// milliseconds.
struct LocalState {
  std::string itemId;
  double position = 0;
  bool played = false;
  int64_t updated = 0;
  bool dirty = false;
};

namespace offline_store {

std::vector<DownloadRow> loadDownloads(CacheStore& s);
void saveDownload(CacheStore& s, const DownloadRow& r);
void saveProgress(CacheStore& s, const std::string& id, int64_t done, int64_t synced);
void eraseDownload(CacheStore& s, const std::string& id);

std::vector<Item> loadMeta(CacheStore& s);
void saveMeta(CacheStore& s, const Item& item);
void eraseMeta(CacheStore& s, const std::string& id);

std::vector<LocalState> loadStates(CacheStore& s);
// Written with a full sync, so it survives power loss.
void saveState(CacheStore& s, const LocalState& st);
// Clears `dirty` if the row has not changed since `updated`.
void markSynced(CacheStore& s, const std::string& id, int64_t updated);
void eraseState(CacheStore& s, const std::string& id);

// Empty prefs when none are stored.
TrackPrefs loadTrackPrefs(CacheStore& s, const std::string& scope);
// Both values empty removes the row.
void saveTrackPrefs(CacheStore& s, const std::string& scope, const TrackPrefs& p);

std::string serialize(const DownloadFiles& f);
bool deserialize(const std::string& text, DownloadFiles& f);

}  // namespace offline_store

}  // namespace mt::media
