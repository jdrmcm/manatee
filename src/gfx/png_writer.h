#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mt {

// Writes RGBA8 rows, top row first.
bool writePng(const std::string& path, int w, int h, const std::vector<uint8_t>& rgba);

}  // namespace mt
