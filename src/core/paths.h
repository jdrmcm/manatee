// XDG base directories and the asset folder.
#pragma once

#include <string>

namespace mt {

std::string configDir();  // $XDG_CONFIG_HOME/matinee
std::string stateDir();   // $XDG_STATE_HOME/matinee
std::string cacheDir();   // $XDG_CACHE_HOME/matinee
std::string dataDir();    // $XDG_DATA_HOME/matinee
std::string assetDir();   // $MATINEE_ASSETS, <exe>/../share/matinee, or the source tree
std::string assetPath(const std::string& rel);
// The folder the running program is in.
std::string exeDir();

bool ensureDir(const std::string& path);

}  // namespace mt
