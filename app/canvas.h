// Drawing for a strip that is mounted sideways: memory runs down the picture's columns, as the screen reads it.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct Rgb { uint8_t r, g, b; };
constexpr Rgb WHITE{255, 255, 255}, BLACK{0, 0, 0}, ACCENT{99, 207, 107}, TEAL{45, 212, 191}, YOURS{232, 238, 234}, BLUE{90, 169, 255}, AMBER{255, 176, 32}, RED{255, 77, 77},
    GREEN = ACCENT, KEY{41, 57, 46}, DARK{10, 14, 20}, EDGE{98, 112, 130}, SOFT{206, 214, 222}, PAPER{5, 7, 10};
inline uint32_t pack(Rgb c) { return (uint32_t)c.r << 16 | (uint32_t)c.g << 8 | c.b; }
inline Rgb mix(Rgb a, Rgb b, float k) {
  return {(uint8_t)(a.r + (b.r - a.r) * k), (uint8_t)(a.g + (b.g - a.g) * k), (uint8_t)(a.b + (b.b - a.b) * k)};
}
// a: 0 to 256
inline uint32_t over(uint32_t under, uint32_t c, uint32_t a) {
  const uint32_t rb = (under & 0xff00ff) * (256 - a) + (c & 0xff00ff) * a, g = (under & 0xff00) * (256 - a) + (c & 0xff00) * a;
  return (rb >> 8 & 0xff00ff) | (g >> 8 & 0xff00);
}
inline uint32_t plus(uint32_t under, Rgb c, float k) {  // light added to what is there
  const int r = (under >> 16 & 255) + (int)(c.r * k), g = (under >> 8 & 255) + (int)(c.g * k), b = (under & 255) + (int)(c.b * k);
  return (uint32_t)std::min(r, 255) << 16 | (uint32_t)std::min(g, 255) << 8 | (uint32_t)std::min(b, 255);
}

struct Box {
  float x = 0, y = 0, w = 0, h = 0, r = 12;
  bool holds(float px, float py) const { return px >= x - 4 && px <= x + w + 4 && py >= y - 4 && py <= y + h + 4; }  // a little around it too
};

// Makes a colour look brighter than the lamp can: dark ones the most, white not at all, and all keep their hue. much: 0 to 256.
inline uint32_t lifted(uint32_t p, uint32_t much) {
  const uint32_t r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255, top = r > g ? (r > b ? r : b) : (g > b ? g : b);
  const uint32_t by = 256 + (much * (255 - top) >> 8);
  return ((p & 0xff00ff) * by >> 8 & 0xff00ff) | ((p & 0xff00) * by >> 8 & 0xff00);
}

struct Picture {  // with smaller copies of itself, for drawing it far away
  struct Level { int w, h; std::vector<uint32_t> px; };
  std::vector<Level> level;
  int w() const { return level[0].w; }
  int h() const { return level[0].h; }
};
bool loadPictures(const std::string& path);
const Picture& picture(const char* name);
bool loadFonts(const std::string& folder);

enum Align { LEFT, MIDDLE, RIGHT };

struct Canvas {  // a copy draws on the same picture, so that several can work on it side by side
  int w, h;
  std::shared_ptr<uint32_t[]> px;
  int x0 = 0, x1;  // nothing is drawn outside these columns
  Canvas(int w, int h) : w(w), h(h), px(new uint32_t[(size_t)w * h]()), x1(w) {}
  uint32_t* column(int x) { return &px[(size_t)x * h]; }

  void fill(int ax, int bx, Rgb c);
  // A rounded box. `line` draws an edge inside it; `corner` rounds one left corner more: 't' or 'b'.
  void box(float x, float y, float w, float h, float r, Rgb c, float alpha = 1, float line = 0, Rgb edge = WHITE, char corner = 0);
  void text(float x, float y, const char* s, float size, Rgb c, bool bold = true, Align a = MIDDLE, float alpha = 1);
  static float width(const char* s, float size, bool bold = true);
  void dot(float x, float y, float r, Rgb c, float alpha = 1);
  void glow(float x, float y, float r, Rgb c, float k);  // soft light, brightest in the middle
  void quad(const float (&p)[4][2], Rgb c, float alpha = 1);
  void shape(const std::array<float, 2>* p, int n, Rgb c, float alpha = 1);  // any outline, with smooth edges
  void line(float ax, float ay, float bx, float by, float wide, Rgb c, float alpha = 1);
  // times: what the light does to its colours; haze: how much of `far` it has turned into
  void sprite(const Picture& p, float x, float y, float w, float h, const float (&times)[3], Rgb far = BLACK, float haze = 0, float alpha = 1);
};
