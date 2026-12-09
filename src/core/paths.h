// XDG base directories and the asset folder.
#pragma once

#include <string>
#include <vector>

namespace mt {

// Each folder is resolved once. Where only the folder of the app's old
// name (matinee) is there, it is moved to the new name first (see
// migrateOldDirs).
std::string configDir();  // $XDG_CONFIG_HOME/manatee
std::string stateDir();   // $XDG_STATE_HOME/manatee
std::string cacheDir();   // $XDG_CACHE_HOME/manatee
std::string dataDir();    // $XDG_DATA_HOME/manatee
std::string assetDir();   // $MANATEE_ASSETS, <exe>/../share/manatee, or the source tree
std::string assetPath(const std::string& rel);
// The folder the running program is in.
std::string exeDir();

bool ensureDir(const std::string& path);

// The app was called matinee. Its folders keep everything (settings,
// sign-ins, the Jellyfin device id, the download store, downloads).
constexpr const char* kOldName = "matinee";
// The data folder under the old name, without moving anything.
std::string oldDataDir();

// When `newPath` is missing and `oldPath` is there, renames the old one
// (rename(2), so the same file system only). Returns the folder to use:
// `newPath`, or `oldPath` when it was not moved: the rename failed, or
// `move` is false. `note` gets a line for the log when the old folder was
// moved or kept.
std::string adoptOldDir(const std::string& oldPath, const std::string& newPath, bool move, std::string& note);

// Resolves the four folders now, moving old ones (or, with `move` false,
// using the old ones where only they exist, while an old app still runs).
// Returns lines for the log; the folders stay as resolved for the process.
std::vector<std::string> migrateOldDirs(bool move);

}  // namespace mt
