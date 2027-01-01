#include "waking.h"

#include <cctype>

static float smooth(float v, float a, float b) { v = std::clamp((v - a) / (b - a), 0.0f, 1.0f); return v * v * (3 - 2 * v); }

// A tube that catches: on, off, on, and then it stays.
static float neon(float t) {
  static const float at[][2] = {{0, 0}, {0.04f, 0.8f}, {0.10f, 0.1f}, {0.17f, 0.9f}, {0.22f, 0.25f}, {0.34f, 1}, {9, 1}};
  for (int i = 0; i < 6; i++) if (t < at[i + 1][0]) return t < 0 ? 0 : at[i][1] + (at[i + 1][1] - at[i][1]) * (t - at[i][0]) / (at[i + 1][0] - at[i][0]);
  return 1;
}

static bool isTina(const std::string& s) {
  std::string l;
  for (char ch : s) l += (char)tolower((unsigned char)ch);
  return l == "tiny tina";
}

void drawWaking(Canvas& c, float t, const std::string& name) {
  static const Picture &dark = picture("wake_dark"), &lit = picture("wake_lit"), &sign = picture("wake_sign");
  const float appear = smooth(t, 0, 0.25f), tail = smooth(t, 0.35f, 0.5f), head = smooth(t, 0.75f, 1.05f), out = smooth(t, WAKE_LASTS - WAKE_FADES, WAKE_LASTS);
  const float tube = neon(t - 1.15f), near_ = 1 - out;
  const uint32_t show = (uint32_t)(near_ * 256), up = (uint32_t)(appear * 256);
  for (int x = 0; x < c.w; x++) {
    uint32_t* p = c.column(x);
    // the tail lights light the back of the truck, the headlights everything from the front on
    const float back = tail * (1 - smooth((float)x, 800, 930)) * smooth((float)x, 560, 660), front = head * smooth((float)x, 700, 1010);
    const uint32_t k = (uint32_t)(std::max({back, front, head * 0.85f}) * 256);
    for (int y = 0; y < c.h; y++) {
      const size_t i = (size_t)y * dark.w() + x;
      const uint32_t v = over(0, over(dark.level[0].px[i] & 0xffffff, lit.level[0].px[i] & 0xffffff, k), up);
      p[y] = over(p[y], v, show);
    }
  }
  if (tube > 0.01f) {
    const float a = tube * near_;
    if (isTina(name)) {
      const float one[3] = {1, 1, 1};
      const float w = sign.w() * 1.3f, h = sign.h() * 1.3f;
      c.glow(330, 150, 300, {40, 190, 90}, 0.16f * a);
      c.sprite(sign, 330 - w / 2, 150 - h / 2, w, h, one, BLACK, 0, a);
    } else {
      const std::string label = name.empty() ? "BluePilot" : name;
      const float size = std::min(74.0f, 74.0f * 520.0f / std::max(1.0f, Canvas::width(label.c_str(), 74.0f, true)));
      c.glow(330, 148, 280, TEAL, 0.20f * a);
      c.text(330, 142, label.c_str(), size, mix(TEAL, WHITE, 0.65f), true, MIDDLE, a);
      c.text(330, 196, "COMPANION SCREEN", 18, SOFT, false, MIDDLE, a * 0.85f);
    }
  }
}
