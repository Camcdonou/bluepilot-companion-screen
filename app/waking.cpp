#include "waking.h"

#include <cmath>

static float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
static float smooth(float v, float a, float b) { v = clamp01((v - a) / (b - a)); return v * v * (3 - 2 * v); }
static float easeOut(float v, float a, float b) { v = 1.0f - clamp01((v - a) / (b - a)); return 1.0f - v * v * v; }

void drawWaking(Canvas& c, float t, const std::string&) {
  static const Picture& logo = picture("bp_logo");
  const int lw = logo.w(), lh = logo.h();
  const int split = lw * 158 / 880;  // clean gap between the curved road mark and "bluepilot"
  const int lx = (c.w - lw) / 2, ly = (c.h - lh) / 2;

  const float bgIn = smooth(t, 0.0f, 0.50f);
  const float markT = easeOut(t, 0.08f, 0.65f);
  const float wordT = easeOut(t, 0.38f, 1.12f);
  const float wordSlide = (1.0f - easeOut(t, 0.38f, 1.05f)) * 22.0f;
  const float sheenT = clamp01((t - 1.05f) / 0.70f);
  const float sheenOn = smooth(t, 1.05f, 1.18f) * (1.0f - smooth(t, 1.58f, 1.75f));
  const float breathe = 0.88f + 0.12f * sinf((t - 1.1f) * 3.0f);
  const float out = smooth(t, WAKE_LASTS - WAKE_FADES, WAKE_LASTS);
  const float master = 1.0f - out;
  const uint32_t bgAlpha = (uint32_t)(master * 256);

  // Subtle deep midnight-blue elliptical halo on pure black (matches boot_logo.png)
  const float halo = bgIn * (0.85f + 0.15f * wordT) * breathe;
  const float cx = c.w * 0.5f, cy = c.h * 0.5f;
  for (int x = 0; x < c.w; x++) {
    uint32_t* p = c.column(x);
    const float dx = (x - cx) / 560.0f;
    const float dx2 = dx * dx;
    if (dx2 >= 1.0f) {
      if (bgAlpha >= 256) std::fill_n(p, c.h, 0u);
      else for (int y = 0; y < c.h; y++) p[y] = over(p[y], 0, bgAlpha);
      continue;
    }
    for (int y = 0; y < c.h; y++) {
      const float dy = (y - cy) / 185.0f;
      const float r2 = dx2 + dy * dy;
      uint32_t v = 0;
      if (r2 < 1.0f) {
        const float q = (1.0f - r2) * (1.0f - r2) * halo;
        v = ((uint32_t)(q * 11) << 16) | ((uint32_t)(q * 32) << 8) | (uint32_t)(q * 66);
      }
      p[y] = bgAlpha >= 256 ? v : over(p[y], v, bgAlpha);
    }
  }

  // Soft ambient blue bloom behind the curved road mark as it ignites
  if (markT > 0.01f) c.glow(lx + split * 0.55f, cy + 4, 210, {36, 148, 255}, 0.22f * markT * breathe * master);
  if (wordT > 0.01f) c.glow(cx + 70, cy, 340, {42, 130, 235}, 0.11f * wordT * breathe * master);

  const uint32_t* src = logo.level[0].px.data();
  const float sheenPos = -140.0f + sheenT * (lw + 320.0f);

  // 1) Curved blue road mark: sweeps up-and-right along the curve with a crisp leading-edge highlight
  if (markT > 0.005f) {
    const float front = -0.18f + markT * 1.36f;  // normalized diagonal progress 0..1
    for (int sx = 0; sx < split; sx++) {
      const int dx = lx + sx;
      if (dx < 0 || dx >= c.w) continue;
      uint32_t* col = c.column(dx);
      const float nx = sx / (float)split;
      for (int sy = 0; sy < lh; sy++) {
        const uint32_t sp = src[(size_t)sy * lw + sx];
        const uint32_t sa = sp >> 24;
        if (!sa) continue;
        const int dy = ly + sy;
        if (dy < 0 || dy >= c.h) continue;
        const float prog = nx * 0.58f + (1.0f - sy / (float)lh) * 0.42f;
        const float vis = clamp01((front - prog) / 0.22f);
        if (vis <= 0.004f) continue;
        const float edge = vis * (1.0f - vis) * 3.2f * (1.0f - smooth(t, 0.55f, 0.78f));
        float lift = edge * 0.55f;
        if (sheenOn > 0.01f) {
          const float d = fabsf((sx - sy * 0.55f) - sheenPos) / 72.0f;
          if (d < 1.0f) lift += (1.0f - d * d) * 0.42f * sheenOn;
        }
        uint32_t rgb = sp & 0xffffff;
        if (lift > 0.01f) rgb = plus(rgb, {190, 235, 255}, lift);
        const uint32_t a = (uint32_t)(sa * vis * master) * 256 / 255;
        col[dy] = over(col[dy], rgb, std::min(256u, a));
      }
    }
  }

  // 2) "bluepilot" wordmark: glides cleanly into place with a smooth left-to-right light reveal + sheen
  if (wordT > 0.005f) {
    const float revealX = split - 90.0f + wordT * (lw - split + 180.0f);
    const int shift = (int)lroundf(-wordSlide);
    for (int sx = split; sx < lw; sx++) {
      const int dx = lx + sx + shift;
      if (dx < 0 || dx >= c.w) continue;
      const float vis = clamp01((revealX - sx) / 96.0f);
      if (vis <= 0.004f) continue;
      uint32_t* col = c.column(dx);
      const float alphaBase = vis * master;
      for (int sy = 0; sy < lh; sy++) {
        const uint32_t sp = src[(size_t)sy * lw + sx];
        const uint32_t sa = sp >> 24;
        if (!sa) continue;
        const int dy = ly + sy;
        if (dy < 0 || dy >= c.h) continue;
        uint32_t rgb = sp & 0xffffff;
        if (sheenOn > 0.01f) {
          const float d = fabsf((sx - sy * 0.55f) - sheenPos) / 76.0f;
          if (d < 1.0f) rgb = plus(rgb, {210, 238, 255}, (1.0f - d * d) * 0.38f * sheenOn);
        }
        const uint32_t a = (uint32_t)(sa * alphaBase) * 256 / 255;
        col[dy] = over(col[dy], rgb, std::min(256u, a));
      }
    }
  }
}
