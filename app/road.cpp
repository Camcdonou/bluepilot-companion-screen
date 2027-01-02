#include "road.h"
#include "team.h"
#include "views.h"

#include <cstdio>

#include <functional>
#include <mutex>

// The camera: 3.4 m up and 8 m behind, looking down 14 degrees. x is metres ahead, l metres to the left.
static const float UP = 3.4f, BACK = 8, COS = 0.970296f, SIN = 0.241922f;
static const float K = 1.16f, F = 360 * K, CX = 872, CY = 138 * K;
static const int HORIZON = (int)(48 * K), FAR = Drive::FAR;

// The car ahead is drawn closer than it is: at its real distance it is a dot. Closer still means closer.
static float shown(float lead) { return 6 + lead * 0.3f; }
static float depth(float x) { return (x + BACK) * COS + UP * SIN; }
static float smooth(float v, float a, float b) { v = std::clamp((v - a) / (b - a), 0.0f, 1.0f); return v * v * (3 - 2 * v); }

// ===== the ground =====
struct Texture { const Picture* p; int n; float per, gain, mean[3]; };
static Texture texture(const char* name, float metres, float gain) {
  Texture t{&picture(name), picture(name).w(), picture(name).w() / metres, gain, {}};
  const auto& px = t.p->level[0].px;
  for (const uint32_t p : px) for (int c = 0; c < 3; c++) t.mean[c] += (p >> (16 - 8 * c) & 255);
  for (float& v : t.mean) v *= gain / px.size();
  return t;
}

struct Row {  // everything that is the same along one line of the picture
  float x, scale, shift, fog, light, beam, near;
  bool dash, highway;
  float middle, right, left;  // metres to my left: where my side ends, the right edge, the left edge
  float slabL, slabR, gravelL, gravelR;  // where the asphalt ends, and what is beside it
  float tone[3], ribbon;
};

struct Way {  // where the road ahead runs, a metre at a time
  float side[FAR + 2];
  float at(float x) const {
    if (x <= 0) return 0;
    x = std::min(x, (float)FAR); const int i = (int)x;
    return side[i] + (side[i + 1] - side[i]) * (x - i);
  }
};
static const float LANE = 3.7f, MINE = 1.85f;  // metres: a lane, and half of my own
struct Edges { float middle, right, left; };
static Edges edgesOf(const Drive& d, double at) {
  const Drive::Shape s = d.shape(at);
  const float middle = MINE + LANE * s.left;
  return {middle, -MINE - LANE * s.right, middle + LANE * s.coming};
}
static Way wayAhead(const Drive& d) { Way w; d.wayAhead(w.side); return w; }

struct View {
  const Way& way;
  void at(float x, float l, float up, float& px, float& py) const {
    l += way.at(x);
    const float z = depth(x) - up * SIN;
    px = CX - l * F / z; py = CY + F * (UP * COS - (x + BACK) * SIN - up * COS) / z;
  }
};

static void drawGround(Canvas& c, const Drive& d, const Way& way, int x0, const std::function<void(Canvas&)>& onTop) {
  static const Texture grass = texture("grass", 12, 1.25f), asphalt = texture("asphalt", 6, 1.25f), gravel = texture("gravel", 6, 1);
  static Row rows[400];
  const float n = d.night;
  const float haze[3] = {176 - 164 * n, 192 - 158 * n, 202 - 156 * n};
  const Rgb calm = d.automatic ? ACCENT : YOURS;
  const float slowFrom = d.why == Drive::CURVE ? std::max(0.0f, (std::isfinite(d.curveIn) ? d.curveIn * d.mph * 0.447f : 0) - 25) : d.why != Drive::STEADY ? 0 : 1e9f;
  const float ribbonEnd = d.lead > 0 ? std::min(95.0f, shown(d.lead) - 1) : 95;
  for (int y = HORIZON + 1; y < c.h; y++) {
    Row& r = rows[y];
    const float v = (y + 0.5f - CY) / F;
    r.x = UP * (COS - v * SIN) / (v * COS + SIN) - BACK;
    r.scale = F / depth(r.x);
    r.shift = way.at(r.x);
    r.fog = powf(std::clamp((r.x - 25) / 190, 0.0f, 1.0f), 0.8f);
    r.light = 1.2f;
    r.beam = n * smooth(r.x, 1, 7) * (1 - smooth(r.x, 50, 120));
    r.near = 2.4f + std::max(0.0f, r.x) * 0.13f;
    const double s = d.along + r.x;
    r.dash = fmod(s + 1200, 12) < 4;
    r.highway = d.highway(s);
    const Edges e = edgesOf(d, s);
    r.middle = e.middle; r.right = e.right; r.left = e.left;
    r.slabL = e.left + (r.highway ? 2.85f : 0.55f); r.slabR = e.right - (r.highway ? 2.15f : 0.55f);
    r.gravelL = r.slabL + (r.highway ? 0 : 0.9f); r.gravelR = r.slabR - (r.highway ? 1.2f : 0.9f);
    const Rgb t = mix(calm, AMBER, smooth(r.x, slowFrom, slowFrom + 8));
    r.tone[0] = t.r; r.tone[1] = t.g; r.tone[2] = t.b;
    r.ribbon = !d.cruising() ? 0 : smooth(r.x, 1.8f, 2.6f) * (1 - smooth(r.x, ribbonEnd - std::min(28.0f, ribbonEnd * 0.2f), ribbonEnd)) * 0.62f;
  }
  // Which line of which texture each row reads. Far rows read a smaller copy, which is also easier on the memory.
  struct Line { const uint32_t* px; int mask; float per, keep, mean[3]; };
  static Line lines[400][3];
  const Texture* const kinds[3] = {&grass, &asphalt, &gravel};
  static const float highwayTint[3][3] = {{1.72f, 1.16f, 1.62f}, {1.42f, 1.38f, 1.30f}, {1, 1, 1}};
  for (int y = HORIZON + 1; y < c.h; y++) for (int k = 0; k < 3; k++) {
    const Row& r = rows[y]; const Texture& t = *kinds[k]; Line& q = lines[y][k];
    int l = 0;
    while (l < 6 && t.per / (1 << (l + 1)) > r.scale) l++;
    const Picture::Level& lv = t.p->level[l];
    const int ty = (int)((int64_t)floor((r.x + d.along) * t.per / (1 << l)) & (lv.h - 1));
    q.px = &lv.px[(size_t)ty * lv.w]; q.mask = lv.w - 1; q.per = t.per / (1 << l);
    const float blur = std::min(1.0f, t.per / r.scale / 6);
    for (int j = 0; j < 3; j++) q.mean[j] = t.mean[j] * blur;
    q.keep = (1 - blur) * t.gain;
  }
  const auto paintBlock = [&](int a, int b) {  // a few columns at a time, row by row
    for (int y = HORIZON + 1; y < c.h; y++) {
      const Row& r = rows[y];
      const bool hw = r.highway;
      const float clear = 1 - r.fog, day = r.light * clear, add[3] = {haze[0] * r.fog, haze[1] * r.fog, haze[2] * r.fog};
      const float rim = 0.6f / r.scale, half = std::max(0.075f, rim), step = 1 / r.scale, nearer = 1 / r.near;
      uint32_t* out = c.column(a) + y;
      float l = (CX - a - 0.5f) * step - r.shift;
      for (int i = a; i < b; i++, out += c.h, l -= step) {
        const float A = fabsf(l);
        const int kind = l < r.slabL && l > r.slabR ? 1 : l < r.gravelL && l > r.gravelR ? 2 : 0;
        const Line& t = lines[y][kind];
        const uint32_t s = t.px[(int)floorf(-l * t.per) & t.mask];
        float p[3] = {(s >> 16 & 255) * t.keep + t.mean[0], (s >> 8 & 255) * t.keep + t.mean[1], (s & 255) * t.keep + t.mean[2]};
        if (hw) for (int k = 0; k < 3; k++) p[k] *= highwayTint[kind][k];
        if (kind == 1) {
          const auto paint = [&](float at, float R, float G, float B) {
            const float m = (half - fabsf(l - at)) * r.scale + 0.5f;
            if (m <= 0) return;
            const float k = std::min(m, 1.0f);
            p[0] += (R - p[0]) * k; p[1] += (G - p[1]) * k; p[2] += (B - p[2]) * k;
          };
          if (r.left > r.middle + 1) {  // cars come the other way: two yellow lines between us
            if (fabsf(l - r.middle) < 0.6f) { paint(r.middle + 0.14f, 232, 178, 50); paint(r.middle - 0.14f, 232, 178, 50); }
            paint(r.left, 238, 238, 232);
          } else paint(r.middle, 232, 178, 50);
          paint(r.right, 238, 238, 232);
          if (r.dash) {  // the nearest line between two lanes, if there is one
            const float at = MINE + LANE * roundf((l - MINE) / LANE);
            if (at > r.right + 1.2f && at < r.left - 1.2f && fabsf(at - r.middle) > 1.2f) paint(at, 238, 238, 232);
          }
        }
        if (n > 0) {  // the headlights in the dark
          static const float dark[3] = {0.36f, 0.46f, 0.56f};
          const float q = l * nearer, q2 = q * q, beam = r.beam / (1 + q2 * q2) * 0.8f;
          for (int k = 0; k < 3; k++) p[k] = p[k] * clear * (r.light + (dark[k] + (1.02f - dark[k]) * beam - r.light) * n) + add[k];
        } else for (int k = 0; k < 3; k++) p[k] = p[k] * day + add[k];
        if (r.ribbon > 0 && A < 0.95f + rim) {
          const float k = std::clamp((0.95f - A) * r.scale + 0.5f, 0.0f, 1.0f) * r.ribbon;
          for (int q = 0; q < 3; q++) p[q] += (r.tone[q] - p[q]) * k;
        }
        *out = (uint32_t)std::min(p[0], 255.0f) << 16 | (uint32_t)std::min(p[1], 255.0f) << 8 | (uint32_t)std::min(p[2], 255.0f);
      }
    }
  };
  team().run(x0, c.w, [&](int a, int b) { 
    for (int i = a; i < b; i += 16) paintBlock(i, std::min(i + 16, b));
    Canvas mine = c;
    mine.x0 = a; mine.x1 = b;
    onTop(mine);
  });
}

// ===== everything that stands beside it =====
static void drawSky(Canvas& c, const Drive& d, int x0) {
  static const Picture &day = picture("sky_day"), &dark = picture("sky_night");
  const uint32_t n = (uint32_t)(d.night * 256);
  const int w = day.w(), off = (int)lroundf(d.turned * F);
  for (int i = x0; i < c.w; i++) {
    const int s = ((i + off) % w + w) % w;
    uint32_t* p = c.column(i);
    for (int y = 0; y <= HORIZON; y++) p[y] = over(day.level[0].px[(size_t)y * w + s] & 0xffffff, dark.level[0].px[(size_t)y * w + s], n);
  }
}

static void drawBeside(Canvas& c, const Drive& d, const View& v) {
  const float n = d.night;
  const Rgb haze = mix({176, 192, 202}, {12, 34, 46}, n);
  const auto fogged = [&](Rgb k, float x) {
    const Rgb dark{(uint8_t)(k.r * 0.34f), (uint8_t)(k.g * 0.43f), (uint8_t)(k.b * 0.52f)};
    return mix(mix(k, dark, n), haze, powf(std::clamp((x - 20) / 150, 0.0f, 1.0f), 0.8f));
  };
  const auto side = [&](float x, float x1, float l, float up, float l1, float up1, Rgb k) {  // a strip along the road
    float q[4][2];
    v.at(x, l, up, q[0][0], q[0][1]); v.at(x1, l, up, q[1][0], q[1][1]);
    v.at(x1, l1, up1, q[2][0], q[2][1]); v.at(x, l1, up1, q[3][0], q[3][1]);
    c.quad(q, fogged(k, x1));
  };
  // far to near, in steps that stay with the world
  for (int64_t i = (int64_t)floor((d.along + 150) / 4.5); i * 4.5 > d.along - 3; i--) {
    const double s = i * 4.5;
    const float x = (float)(s - d.along);
    const bool hw = d.highway(s);
    const Edges e = edgesOf(d, s);
    if (hw && x < 150) {
      const float wall = e.left + 2.85f, rail = e.right - 2.55f;
      const float a = std::max(x, -2.5f), b = x + 4.5f;
      side(a, b, wall, 0, wall + 0.22f, 0.35f, {150, 150, 144}); side(a, b, wall + 0.22f, 0.35f, wall + 0.3f, 0.95f, {186, 186, 178}); side(a, b, wall + 0.3f, 0.95f, wall + 0.55f, 0.95f, {214, 214, 206});
      side(a, b, rail, 0.42f, rail, 0.58f, {142, 150, 156}); side(a, b, rail, 0.58f, rail, 0.76f, {196, 202, 206});
      side(a, a + 0.18f, rail, 0, rail, 0.42f, {96, 102, 106});
      if (i % 9 == 0 && x > -1) {  // a lamp with two arms
        float x0, y0, x1, y1; v.at(x, wall + 0.45f, 0.95f, x0, y0); v.at(x, wall + 0.45f, 9.5f, x1, y1);
        const float w = std::max(0.7f, 0.08f * F / depth(x));
        const float post[4][2] = {{x0 - w, y0}, {x0 + w, y0}, {x1 + w * 0.7f, y1}, {x1 - w * 0.7f, y1}};
        c.quad(post, fogged({120, 126, 130}, x));
        for (int k = -1; k <= 1; k += 2) {
          float ex, ey; v.at(x, wall + 0.45f + k * 2.4f, 9.7f, ex, ey);
          const float arm[4][2] = {{x1, y1 - w * 0.6f}, {ex, ey - w * 0.6f}, {ex, ey + w * 0.6f}, {x1, y1 + w * 0.6f}};
          c.quad(arm, fogged({120, 126, 130}, x));
          if (n > 0) { const float r = std::max(5.0f, 1.0f * F / depth(x)); c.glow(ex, ey, r * 2.2f, {255, 190, 110}, n * 0.9f); c.dot(ex, ey, std::max(1.2f, r * 0.2f), {255, 228, 186}, n); }
        }
      }
    }
    if (d.nextLimit && x <= d.nextLimitIn && d.nextLimitIn < x + 4.5f && d.nextLimitIn < 118) {  // the sign itself, where the limit changes
      const float at = d.nextLimitIn, m = F / depth(at), w = std::clamp(2 * m, 32.0f, 62.0f), h = w * 1.25f, l = e.right - (hw ? 4.4f : 2.6f);
      float X, Y, bx, by; v.at(at, l, 3.5f, X, Y); v.at(at, l, 0, bx, by);
      const float far_ = std::clamp((118 - at) / 16, 0.0f, 1.0f), seen = far_ * std::clamp((1128 - X - w / 2) / 45, 0.0f, 1.0f);  // not behind the message
      if (seen > 0) {
        static std::mutex letters;  // four draw at once, and the letters are made only once
        std::lock_guard<std::mutex> one(letters);
        const float thin = std::max(0.8f, 0.055f * m), post[4][2] = {{bx - thin, by}, {bx + thin, by}, {X + thin, Y}, {X - thin, Y}};
        c.quad(post, fogged({150, 156, 162}, at), far_);
        char t[8]; snprintf(t, sizeof t, "%d", d.nextLimit);
        c.box(X - w / 2, Y - h / 2, w, h, w * 0.1f, mix(WHITE, {214, 220, 224}, n), seen, std::max(1.0f, w * 0.045f), BLACK);
        const float size = roundf(w * 0.2f), big = roundf(w * 0.58f);
        c.text(X, Y - h * 0.32f, "SPEED", size, BLACK, true, MIDDLE, seen); c.text(X, Y - h * 0.15f, "LIMIT", size, BLACK, true, MIDDLE, seen);
        c.text(X, Y + h * 0.2f, t, big, BLACK, true, MIDDLE, seen);
      }
    }
    const uint32_t dice = (uint32_t)(i * 2654435761u) >> 8;
    const int sort = (int)((dice >> 4) % 4);
    const float l = i & 1 ? e.left + (hw ? 21.5f : 4.3f) + dice % 5 : e.right - (hw ? 9.8f : 4.3f) - dice % 5;
    if (x < -2.8f) continue;
    float px, py; v.at(x, l, 0, px, py);
    const float size = (sort == 3 ? 1.8f : 5.5f) * F / depth(x);
    if (px + size / 2 < c.x0 || px - size / 2 > c.x1) continue;
    static const char* const names[4] = {"plant0", "plant1", "plant2", "plant3"};
    const float lit[3] = {1.25f - 0.98f * n, 1.25f - 0.9f * n, 1.25f - 0.85f * n};
    c.sprite(picture(names[sort]), px - size / 2, py - size * 0.93f, size, size, lit, haze, std::clamp((x - 25) / 170, 0.0f, 1.0f), std::clamp((150 - x) / 25, 0.0f, 1.0f));
  }
}

static void drawOnTop(Canvas& c, const Drive& d, const Behind& behind, const View& v) {
  drawBeside(c, d, v);
  const float n = d.night, lit[3] = {1 - 0.3f * n, 1 - 0.22f * n, 1 - 0.17f * n};
  if (d.lead > 0) {
    float px, py; const float at = shown(d.lead); v.at(at, 0, 0, px, py);
    const float k = depth(10) / depth(at), w = 0.16255f * F * k, h = 0.1241f * F * k;
    c.sprite(picture("lead"), px - w / 2, py - h, w, h, lit, BLACK, 0, std::clamp((160 - d.lead) / 30, 0.0f, 1.0f));
    if (n > 0) for (int s = -1; s <= 1; s += 2) c.glow(px + s * w * 0.36f, py - h * 0.52f, w * 0.22f + 2, {255, 40, 30}, n * 0.8f);
  }
  const Picture& t = picture("tina");
  const float ground = 290, up = 62 * behind.lift(), size = 1 - 0.13f * behind.lift();  // further up the road it is smaller
  const auto x = [&](float at) { return CX + (at - CX) * size; };
  const auto y = [&](float at) { return ground + (at - ground) * size - up; };
  behind.drawBands(c, ground - up);
  c.sprite(t, x(CX - 0.27743f * F), y(CY - 0.10474f * F), t.w() * size, t.h() * size, lit);
  const float red = d.braking ? 1.25f : 0.34f * n;  // braking is bright, a tail light is not
  if (red > 0.02f) for (int s = -1; s <= 1; s += 2) { c.glow(x(CX + s * 44.5f * K), y(199 * K), d.braking ? 30 : 20, {255, 40, 30}, red); }
}

void drawRoad(Canvas& c, const Drive& d, const Behind& behind, int x0) {
  const int was = c.x0;
  c.x0 = x0;
  const Way way = wayAhead(d);
  const View v{way};
  drawSky(c, d, x0);
  drawGround(c, d, way, x0, [&](Canvas& part) { drawOnTop(part, d, behind, v); });
  c.x0 = was;
}
