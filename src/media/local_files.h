// Video files on the headset itself: the Videos folder in the home folder
// and every card or USB drive in the mount table. The Files page lists
// them; a file plays as it is, with no server.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "media/model.h"

namespace mt::media {

struct LocalPlace {
  std::string name;  // "Videos", "microSD card", "USB drive · NAME"
  std::string path;
  bool removable = false;
  bool card = false;  // a microSD card (/dev/mmcblk*)
};

struct LocalEntry {
  std::string name, path;
  bool folder = false;
  int64_t size = 0;      // bytes, files only
  int64_t modified = 0;  // Unix seconds
};

// Video files by their extension (.mkv, .mp4, ...), any case.
bool isVideoFile(const std::string& name);

// The Videos folder under `home` (listed even before it exists), then each
// removable mount in `mounts` (/proc/mounts text) under one of `prefixes`.
std::vector<LocalPlace> localPlaces(const std::string& home, const std::string& mounts,
                                    const std::vector<std::string>& prefixes);

// The folders and video files in `path`, folders first, each by name
// without regard to case. Hidden entries are left out. False with `error`
// set when the folder cannot be read.
bool listFolder(const std::string& path, std::vector<LocalEntry>& out, std::string& error);

// The item for a file: an id of its own ("web:file:<hash>", so it never
// reaches the server and its position is kept like a pasted address's),
// its name without the extension, kind Video.
Item localFileItem(const std::string& path);

}  // namespace mt::media
