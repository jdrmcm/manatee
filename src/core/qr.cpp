#include "core/qr.h"

#include <algorithm>
#include <climits>
#include <cstdlib>

namespace mt::qr {

namespace {

// Level M, versions 1 to 6: blocks, data and error correction bytes per
// block (all blocks the same size at these versions).
struct VersionInfo {
  int blocks, data, ec, align;  // align: the second alignment center, 0 for none
};
const VersionInfo kVersions[7] = {
    {0, 0, 0, 0}, {1, 16, 10, 0}, {1, 28, 16, 18}, {1, 44, 26, 22}, {2, 32, 18, 26}, {2, 43, 24, 30}, {4, 27, 16, 34},
};

uint8_t gfMul(uint8_t x, uint8_t y) {
  int z = 0;
  for (int i = 7; i >= 0; --i) {
    z = (z << 1) ^ ((z >> 7) * 0x11D);
    z ^= ((y >> i) & 1) * x;
  }
  return uint8_t(z);
}

std::vector<uint8_t> rsDivisor(int degree) {
  std::vector<uint8_t> r(size_t(degree), 0);
  r[size_t(degree) - 1] = 1;
  uint8_t root = 1;
  for (int i = 0; i < degree; ++i) {
    for (size_t j = 0; j < r.size(); ++j) {
      r[j] = gfMul(r[j], root);
      if (j + 1 < r.size()) r[j] ^= r[j + 1];
    }
    root = gfMul(root, 0x02);
  }
  return r;
}

std::vector<uint8_t> rsRemainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& div) {
  std::vector<uint8_t> r(div.size(), 0);
  for (uint8_t b : data) {
    uint8_t f = b ^ r[0];
    r.erase(r.begin());
    r.push_back(0);
    for (size_t i = 0; i < r.size(); ++i) r[i] ^= gfMul(div[i], f);
  }
  return r;
}

struct Grid {
  int n;
  std::vector<uint8_t> dark, fixed;
  explicit Grid(int size) : n(size), dark(size_t(size) * size, 0), fixed(size_t(size) * size, 0) {}
  void set(int x, int y, bool d) {
    dark[size_t(y) * n + x] = d;
    fixed[size_t(y) * n + x] = 1;
  }
  bool isFixed(int x, int y) const { return fixed[size_t(y) * n + x] != 0; }
  bool get(int x, int y) const { return dark[size_t(y) * n + x] != 0; }
};

void finder(Grid& g, int cx, int cy) {
  for (int dy = -4; dy <= 4; ++dy)
    for (int dx = -4; dx <= 4; ++dx) {
      int x = cx + dx, y = cy + dy;
      if (x < 0 || y < 0 || x >= g.n || y >= g.n) continue;
      int d = std::max(std::abs(dx), std::abs(dy));
      g.set(x, y, d != 2 && d != 4);
    }
}

void alignment(Grid& g, int cx, int cy) {
  for (int dy = -2; dy <= 2; ++dy)
    for (int dx = -2; dx <= 2; ++dx) g.set(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
}

void drawFormat(Grid& g, int mask) {
  int bits = formatBits(mask);
  auto bit = [&](int i) { return ((bits >> i) & 1) != 0; };
  int n = g.n;
  for (int i = 0; i <= 5; ++i) g.set(8, i, bit(i));
  g.set(8, 7, bit(6));
  g.set(8, 8, bit(7));
  g.set(7, 8, bit(8));
  for (int i = 9; i < 15; ++i) g.set(14 - i, 8, bit(i));
  for (int i = 0; i < 8; ++i) g.set(n - 1 - i, 8, bit(i));
  for (int i = 8; i < 15; ++i) g.set(8, n - 15 + i, bit(i));
  g.set(8, n - 8, true);  // the dark module
}

bool maskBit(int mask, int x, int y) {
  switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
  }
}

// The standard's penalty: runs, 2x2 blocks, finder-like patterns, balance.
int penalty(const Grid& g) {
  int n = g.n, score = 0, darkCount = 0;
  for (int pass = 0; pass < 2; ++pass)
    for (int a = 0; a < n; ++a) {
      int run = 1;
      for (int b = 1; b <= n; ++b) {
        bool same = b < n && (pass == 0 ? g.get(b, a) == g.get(b - 1, a) : g.get(a, b) == g.get(a, b - 1));
        if (same) {
          ++run;
        } else {
          if (run >= 5) score += 3 + (run - 5);
          run = 1;
        }
      }
      // 1:1:3:1:1 with four light modules on one side.
      for (int b = 0; b + 11 <= n; ++b) {
        static const bool p1[11] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0};
        static const bool p2[11] = {0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1};
        bool m1 = true, m2 = true;
        for (int k = 0; k < 11; ++k) {
          bool v = pass == 0 ? g.get(b + k, a) : g.get(a, b + k);
          m1 &= v == p1[k];
          m2 &= v == p2[k];
        }
        score += (m1 ? 40 : 0) + (m2 ? 40 : 0);
      }
    }
  for (int y = 0; y + 1 < n; ++y)
    for (int x = 0; x + 1 < n; ++x) {
      bool c = g.get(x, y);
      if (c == g.get(x + 1, y) && c == g.get(x, y + 1) && c == g.get(x + 1, y + 1)) score += 3;
    }
  for (uint8_t d : g.dark) darkCount += d;
  int total = n * n;
  int k = (std::abs(darkCount * 20 - total * 10) + total - 1) / total - 1;
  score += std::max(0, k) * 10;
  return score;
}

}  // namespace

int formatBits(int mask) {
  int data = (0 << 3) | mask;  // level M is 00
  int rem = data;
  for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
  return ((data << 10) | rem) ^ 0x5412;
}

Code encode(const std::string& text) {
  Code out;
  int version = 0;
  for (int v = 1; v <= 6; ++v)
    if (int(text.size()) + 2 <= kVersions[v].blocks * kVersions[v].data) {
      version = v;
      break;
    }
  if (!version || text.size() > 255) return out;
  const VersionInfo& vi = kVersions[version];
  size_t capacity = size_t(vi.blocks) * vi.data;

  // Byte mode, an 8-bit count, the bytes, a terminator, then padding.
  std::vector<bool> bits;
  auto put = [&](uint32_t v, int n) {
    for (int i = n - 1; i >= 0; --i) bits.push_back((v >> i) & 1);
  };
  put(0x4, 4);
  put(uint32_t(text.size()), 8);
  for (unsigned char c : text) put(c, 8);
  put(0, int(std::min<size_t>(4, capacity * 8 - bits.size())));
  while (bits.size() % 8) bits.push_back(false);
  std::vector<uint8_t> data;
  for (size_t i = 0; i < bits.size(); i += 8) {
    uint8_t b = 0;
    for (int k = 0; k < 8; ++k) b = uint8_t((b << 1) | bits[i + k]);
    data.push_back(b);
  }
  for (uint8_t pad = 0xEC; data.size() < capacity; pad ^= 0xEC ^ 0x11) data.push_back(pad);

  // Error correction per block, then the blocks interleaved.
  std::vector<uint8_t> div = rsDivisor(vi.ec);
  std::vector<std::vector<uint8_t>> blocks, ecc;
  for (int b = 0; b < vi.blocks; ++b) {
    blocks.emplace_back(data.begin() + b * vi.data, data.begin() + (b + 1) * vi.data);
    ecc.push_back(rsRemainder(blocks.back(), div));
  }
  std::vector<uint8_t> words;
  for (int i = 0; i < vi.data; ++i)
    for (auto& b : blocks) words.push_back(b[size_t(i)]);
  for (int i = 0; i < vi.ec; ++i)
    for (auto& e : ecc) words.push_back(e[size_t(i)]);

  int n = version * 4 + 17;
  Grid base(n);
  for (int i = 0; i < n; ++i) {
    base.set(6, i, i % 2 == 0);
    base.set(i, 6, i % 2 == 0);
  }
  finder(base, 3, 3);
  finder(base, n - 4, 3);
  finder(base, 3, n - 4);
  if (vi.align) alignment(base, vi.align, vi.align);
  drawFormat(base, 0);  // reserves the format areas

  // Codewords in the zigzag from the bottom right, skipping column 6.
  size_t i = 0;
  for (int right = n - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;
    for (int vert = 0; vert < n; ++vert)
      for (int j = 0; j < 2; ++j) {
        int x = right - j;
        bool upward = ((right + 1) & 2) == 0;
        int y = upward ? n - 1 - vert : vert;
        if (base.isFixed(x, y) || i >= words.size() * 8) continue;
        base.dark[size_t(y) * n + x] = (words[i >> 3] >> (7 - (i & 7))) & 1;
        ++i;
      }
  }

  int best = INT_MAX;
  for (int mask = 0; mask < 8; ++mask) {
    Grid g = base;
    for (int y = 0; y < n; ++y)
      for (int x = 0; x < n; ++x)
        if (!g.isFixed(x, y) && maskBit(mask, x, y)) g.dark[size_t(y) * n + x] ^= 1;
    drawFormat(g, mask);
    int p = penalty(g);
    if (p < best) {
      best = p;
      out.size = n;
      out.version = version;
      out.mask = mask;
      out.modules = g.dark;
    }
  }
  return out;
}

}  // namespace mt::qr
