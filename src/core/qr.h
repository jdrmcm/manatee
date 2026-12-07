// A small QR code encoder for short text (the sign-in address): byte mode,
// error correction level M, versions 1 to 6 (up to 106 bytes), the mask
// with the lowest penalty. Pure; the sign-in page draws the modules.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mt::qr {

struct Code {
  int size = 0;                  // modules per side, 0 when the text did not fit
  int version = 0, mask = -1;
  std::vector<uint8_t> modules;  // size * size, row by row, 1 = dark
  bool dark(int x, int y) const { return modules[size_t(y) * size + x] != 0; }
};

Code encode(const std::string& text);

// The 15 format bits for level M and `mask`, as written next to the
// finders (exposed for tests).
int formatBits(int mask);

}  // namespace mt::qr
