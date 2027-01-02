// Backing up: the truck from above, what its own rear sensors feel, where the wheels are taking it, and who is crossing.
#include <algorithm>
#include <cmath>
#include <vector>

#include "views.h"

static const int LEFT_EDGE = 454, CX = 950, TAIL = 136;  // the bumper's middle
static const float METRE = 62;                           // bake.py draws the truck at this size too
static const float FROM_Y = TAIL - 70, FIRST = 92, RING = 25;
static const int RINGS = 6;
static const float SIDES[5] = {146, 113, 90, 67, 34};    // the four sensors' slices, in degrees

struct Cell { short x, y; uint8_t ring, cover; };

// Every pixel of the 24 blocks behind the bumper, so that only lit ones need work.
static const std::vector<Cell>* cells() {
  static std::vector<Cell> of[4];
  if (!of[0].empty()) return of;
  for (int x = CX - 260; x < CX + 260; x++) {
    for (int y = TAIL - 40; y < 320; y++) {
      const float dx = x + 0.5f - CX, dy = y + 0.5f - FROM_Y, r = sqrtf(dx * dx + dy * dy);
      const int ring = (int)floorf((r - FIRST + 18) / RING);
      if (ring < 0 || ring >= RINGS) continue;
      const float in = std::min(r - (FIRST - 18 + ring * RING), FIRST + ring * RING - r);
      const float at = atan2f(dy, dx) * 57.29578f;
      for (int z = 0; z < 4; z++) {
        const float side = std::min(SIDES[z] - at, at - SIDES[z + 1]) / 57.29578f * r - 2.5f;
        const float k = std::clamp(std::min(in, side) + 0.5f, 0.0f, 1.0f);
        if (k > 0) of[z].push_back({(short)x, (short)y, (uint8_t)ring, (uint8_t)(k * 255)});
      }
    }
  }
  return of;
}

static Rgb toneOf(int near) { return near <= 3 ? RED : near <= 8 ? AMBER : Rgb{250, 214, 80}; }

// Where the bumper's two corners go. Backing up with the wheel to the left swings the tail to the left.
static void drawPath(Canvas& c, float steer) {
  const float turn = tanf(steer / 17.0f / 57.29578f) / 3.076f;  // 1 / radius at the rear axle; the truck's own ratio and wheelbase
  float edge[2][320];
  for (int s = 0; s < 2; s++) {
    const float off = s ? 0.95f : -0.95f;
    float px = 0, py = 0; int row = TAIL;
    for (int i = 0; i < 160 && row < 320; i++) {
      const float d = 1.05f + i * 0.04f, a = turn * d;
      if (fabsf(a) > 1.45f) break;
      const float x = fabsf(turn) < 1e-4f ? d : sinf(a) / turn, side = fabsf(turn) < 1e-4f ? 0 : (1 - cosf(a)) / turn;
      const float qx = CX - side * METRE + off * METRE * cosf(a), qy = TAIL + (x - 1.05f) * METRE + off * METRE * sinf(a);
      if (i) for (; row < 320 && row <= qy; row++) edge[s][row] = px + (qx - px) * std::clamp((row - py) / std::max(0.01f, qy - py), 0.0f, 1.0f);
      px = qx; py = qy;
    }
    for (; row < 320; row++) edge[s][row] = turn > 0 ? -1e4f : 1e4f;  // it has turned away before the screen ends
  }
  const uint32_t teal = pack(ACCENT);
  for (int y = TAIL + 2; y < 320; y++) {
    const int a = std::max(c.x0, (int)lroundf(edge[0][y])), b = std::min(c.x1, (int)lroundf(edge[1][y]));
    for (int x = a; x < b; x++) { uint32_t& p = c.column(x)[y]; p = over(p, teal, 36); }
  }
  for (const auto& e : edge) {
    for (int y = TAIL + 2; y + 4 < 324; y += 4) {
      const int to = std::min(319, y + 4);
      if (fabsf(e[y]) < 5000 && fabsf(e[to]) < 5000) c.line(e[y], y, e[to], to, 4, ACCENT);
    }
  }
}

static void drawCrossing(Canvas& c, int side, float k, float clock) {  // side: -1 from the left, 1 from the right
  const Rgb orange{255, 122, 20};
  for (int i = 0; i < 230; i++) {
    uint32_t* p = c.column(side < 0 ? LEFT_EDGE + i : c.w - 1 - i);
    const float a = (1 - i / 230.0f), v = a * a * 0.62f * k;
    for (int y = 0; y < c.h; y++) p[y] = plus(p[y], {255, 150, 24}, v);
  }
  const float x = CX + side * (262 + 40 * (1 - k)), y = 236, f = (float)-side;
  c.glow(x, y, 86, orange, 0.45f * k);
  c.box(x - 46, y - 21, 92, 42, 13, orange, k);
  const Rgb glass{96, 40, 4};
  const auto pane = [&](float a, float b, float ha, float hb) {
    const float q[4][2] = {{x + f * a, y - ha}, {x + f * b, y - hb}, {x + f * b, y + hb}, {x + f * a, y + ha}};
    c.quad(q, glass, k);
  };
  pane(22, 9, 15, 13); pane(-32, -22, 13, 12);
  for (int i = 0; i < 3; i++) {  // running towards you
    const float tip = x + f * (76 + i * 22), a = k * (0.35f + 0.65f * std::max(0.0f, sinf(clock * 7 - i * 0.9f)));
    c.line(tip - f * 12, y - 14, tip, y, 6, orange, a); c.line(tip - f * 12, y + 14, tip, y, 6, orange, a);
  }
}

void Reversing::step(const Drive& d, float dt) {
  if (d.reverse && was) { for (int z = 0; z < 4; z++) if (d.sensed && d.near[z] < near[z]) closer = 1.5f; }
  else if (d.reverse) { closer = 0; steer = std::isfinite(d.steer) ? d.steer : 0; }
  std::copy_n(d.near, 4, near);
  was = d.reverse;
  closer = std::max(0.0f, closer - dt);
  if (std::isfinite(d.steer)) steer += (d.steer - steer) * std::min(1.0f, dt * 9);
  const float k = 1 - expf(-dt * 10);
  left += ((d.reverse && d.crossLeft ? 1 : 0) - left) * k; right += ((d.reverse && d.crossRight ? 1 : 0) - right) * k;
}

// The floor with its squares, a metre each.
static void drawFloor(Canvas& c) {
  for (int x = c.x0; x < c.x1; x++) {
    uint32_t* p = c.column(x);
    const bool up = (x - CX + 1240) % 62 == 0;
    for (int y = 0; y < c.h; y++) {
      const int t = y * 14 / c.h, l = up || (y - TAIL + 620) % 62 == 0 ? 7 : 0;
      p[y] = pack({(uint8_t)(30 + t + l), (uint8_t)(34 + t + l), (uint8_t)(41 + t + l)});
    }
  }
}

// The four sensors' slices. Gives the closest.
static int drawSensors(Canvas& c, const int (&near)[4], bool sensed) {
  const std::vector<Cell>* of = cells();
  int close = 15;
  for (int z = 0; z < 4; z++) {
    const int n = sensed ? near[z] : 15, at = n < 15 ? std::min(RINGS - 1, n / 2) : RINGS;
    close = std::min(close, n);
    const uint32_t tone = pack(toneOf(n)), white = 0xffffff;
    if (n < 15) {
      const float mid = (SIDES[z] + SIDES[z + 1]) / 2 / 57.29578f, r = FIRST - 9 + at * RING;
      c.glow(CX + cosf(mid) * r, FROM_Y + sinf(mid) * r, 62, toneOf(n), 0.4f);
    }
    for (const Cell& q : of[z]) {
      uint32_t& p = c.column(q.x)[q.y];
      p = q.ring < at ? over(p, white, q.cover * (sensed ? 21 : 9) >> 8) : over(p, tone, q.cover * (q.ring == at ? 256 : 50) >> 8);
    }
  }
  return close;
}

static void drawTruck(Canvas& c, const char* name = "top") {
  const float one[3] = {1, 1, 1};
  const Picture& truck = picture(name);
  c.sprite(truck, CX - truck.w() / 2, 0, truck.w(), truck.h(), one);
}

void Reversing::draw(Canvas& c, const Drive& d) const {
  c.x0 = LEFT_EDGE;
  drawFloor(c);
  if (left > 0.02f) drawCrossing(c, -1, left, d.clock);
  if (right > 0.02f) drawCrossing(c, 1, right, d.clock);
  const int close = drawSensors(c, d.near, d.sensed);
  if (std::isfinite(d.steer)) drawPath(c, steer);
  drawTruck(c);

  const Rgb card{12, 16, 22};
  char t[16];
  c.box(464, 150, 136, 146, 14, card, 0.84f);
  snprintf(t, sizeof t, "%.0f", d.mph);
  c.text(532, 206, t, d.mph < 99.5f ? 104 : 72, WHITE); c.text(532, 273, "mph", 23, SOFT, false);
  c.box(486, 14, 92, 46, 12, WHITE); c.text(532, 38, "R", 36, BLACK);
  c.text(594, 38, "Reverse", 23, {156, 163, 175}, false, LEFT);

  // one thing to say, the most urgent
  const char* title = "Nothing close"; char say[48] = "All 4 sensors see nothing"; Rgb tone = ACCENT;
  const bool crossing = d.crossLeft || d.crossRight;
  if (!d.sensed && !crossing) { title = "No sensors"; snprintf(say, sizeof say, "The truck isn't sending them"); tone = SOFT; }
  if (d.sensed && close < 15 && (close <= 3 || !crossing)) {
    int count = 0, first = 0, last = 0;
    for (int z = 0; z < 4; z++) if (d.near[z] <= std::max(3, close + 1)) { if (!count++) first = z; last = z; }
    const char* where = count >= 3 ? "All across the back" : first == 1 && last == 2 ? "Right in the middle" : count == 2 && first == 0 && last == 3 ? "Both corners"
        : count == 2 ? (first == 0 ? "Left side" : "Right side")
        : first == 0 ? "Left corner" : first == 1 ? "Left side" : first == 2 ? "Right side" : "Right corner";
    title = close <= 3 ? "Very close" : "Something behind"; tone = toneOf(close);
    snprintf(say, sizeof say, closer > 0 ? "%s, getting closer" : "%s", where);
  } else if (crossing) {
    title = "Car coming"; tone = AMBER;
    snprintf(say, sizeof say, d.crossLeft && d.crossRight ? "From both sides" : d.crossLeft ? "From the left" : "From the right");
  }
  const float w = std::max({250.0f, Canvas::width(title, 35), Canvas::width(say, 24, false)}) + 36, x = 1468 - w;
  c.box(x, 8, w, 102, 14, card, 0.84f);
  c.box(x, 24, 5, 70, 2.5f, tone);
  c.text(x + 20, 38, title, 35, tone, true, LEFT);
  c.text(x + 20, 80, say, 24, WHITE, false, LEFT);
  c.x0 = 0;
}

// ===== someone behind while driving =====
void Behind::step(const Drive& d, float dt) {
  clock += dt;
  const bool may = d.numbers() && !d.parked && !d.reverse;  // when parked there is always something, and reverse has its own picture
  bool any = false; int close = 15;
  for (int z = 0; z < 4; z++) {
    if (may && d.sensed && d.near[z] < 15) { near[z] = d.near[z]; held[z] = 0.6f; }
    else held[z] = may ? std::max(0.0f, held[z] - dt) : 0;
    if (!held[z]) near[z] = 15;
    any |= held[z] > 0; close = std::min(close, near[z]);
  }
  seen = any ? seen + dt : 0;
  const bool show = any && (on > 0.3f || close <= 3 || seen > 0.9f);  // one stray reading, with the time it is held, is gone before that
  on += ((show ? 1 : 0) - on) * (1 - expf(-dt * 5));
  if (fabsf((show ? 1 : 0) - on) < 0.01f) on = show;
  for (int s = 0; s < 2; s++) {
    Side& q = side[s];
    const int n = std::min(near[s ? 2 : 0], near[s ? 3 : 1]);
    if (n < 15) { if (q.on < 0.05f) q.near = n; q.near += (n - q.near) * (1 - expf(-dt * 8)); }
    q.on += ((show && n < 15 ? 1 : 0) - q.on) * (1 - expf(-dt * 7));
  }
}

// Each side as far from the bumper as its closest sensor says. They bend around the truck, and fade away from it.
void Behind::drawBands(Canvas& c, float foot) const {
  const float middle = 872;
  for (int s = 0; s < 2; s++) {
    const Side& q = side[s];
    if (q.on < 0.02f) continue;
    const float way = s ? 1 : -1, first = foot + 6 + 46 * std::clamp((q.near - 1) / 10, 0.0f, 1.0f);
    const bool red = q.near <= 3.5f;
    const Rgb tone = toneOf((int)lroundf(q.near));
    const float k = q.on * (red ? 0.88f + 0.12f * cosf(clock * 9.4f) : 1);  // it breathes, and doesn't flash
    c.glow(middle + way * 50, first + 14, 110, tone, 0.42f * k);
    static const float fade[2][4] = {{1, 0.58f, 0.34f, 0.2f}, {1, 0.72f, 0.5f, 0.2f}};
    for (int i = 3; i >= 0; i--) {
      const float y = first + i * (21 + i * 2.0f), half = 70 + (y - foot) * 0.82f, thick = 13 + (y - foot) * 0.09f;
      std::array<float, 2> edge[22];
      for (int j = 0; j <= 10; j++) {
        const float u = 0.03f + j * 0.097f, bow = half * 0.13f * (1 - u * u), t = thick * (1 - 0.25f * u * u) / 2;
        edge[j] = {middle + way * u * half, y + bow - t}; edge[21 - j] = {middle + way * u * (half + thick * 0.5f), y + bow + t};
      }
      c.shape(edge, 22, tone, k * fade[red][i]);
    }
  }
}

// A picture on the screen, with round corners.
static void lay(Canvas& c, Canvas& from, const Box& at, float alpha) {
  const int w = from.w, h = from.h;
  for (int x = 0; x < w; x++) {
    uint32_t* p = c.column((int)at.x + x) + (int)at.y;
    for (int y = 0; y < h; y++) {
      const float qx = fabsf(x + 0.5f - w / 2.0f) - w / 2.0f + at.r, qy = fabsf(y + 0.5f - h / 2.0f) - h / 2.0f + at.r;
      const float d = (qx > 0 && qy > 0 ? sqrtf(qx * qx + qy * qy) : std::max(qx, qy)) - at.r;
      p[y] = over(p[y], from.column(x)[y], (uint32_t)(std::clamp(0.5f - d, 0.0f, 1.0f) * alpha * 256));
    }
  }
}

void Behind::drawCard(Canvas& c, float alpha) {
  alpha *= on;
  if (alpha < 0.02f) return;
  const int w = card.w, h = card.h;
  bool same = true;
  for (int z = 0; z < 4; z++) same &= small[z] == near[z];
  const bool going = near[0] + near[1] + near[2] + near[3] == 60 && small[0];  // it fades away as it was
  if (!same && !going) {  // only when a sensor says something new
    std::copy_n(near, 4, small);
    const float scale = 2.06f;  // of the reverse picture, from the tail of the truck to the last ring
    const int from = CX - (int)(w * scale / 2) - 2, to = CX + (int)(w * scale / 2) + 3;
    full.x0 = from; full.x1 = to;
    drawFloor(full); drawSensors(full, near, true); drawTruck(full, "top_going");
    for (int x = 0; x < w; x++) for (int y = 0; y < h; y++) {
      uint32_t sum[3] = {};
      for (int i = 0; i < 16; i++) {
        const int fx = CX + (int)floorf((x - w / 2 + (i % 4 + 0.5f) / 4) * scale), fy = std::min(319, 40 + (int)((y + (i / 4 + 0.5f) / 4) * scale));
        const uint32_t p = full.column(fx)[fy];
        for (int k = 0; k < 3; k++) sum[k] += p >> (16 - 8 * k) & 255;
      }
      card.column(x)[y] = sum[0] / 16 << 16 | sum[1] / 16 << 8 | sum[2] / 16;
    }
  }
  lay(c, card, CARD, alpha);
}

// The reverse picture where the simple screen has its clock.
void Behind::drawPlain(Canvas& c, float alpha) {
  alpha *= on;
  if (alpha < 0.02f) return;
  const int w = plain.w, h = plain.h, from = CX - w / 2;
  const int close = *std::min_element(near, near + 4);
  if (close < 15 && !std::equal(near, near + 4, large)) {  // it fades away as it was
    std::copy_n(near, 4, large);
    full.x0 = from; full.x1 = from + w;
    full.fill(from, from + w, PLAINLY);
    drawSensors(full, near, true); drawTruck(full, "top_going");
    full.text(from + 24, 38, "Behind you", 21, {160, 176, 165}, false, LEFT);
    if (close <= 3) full.text(from + w - 24, 38, "Very close", 25, RED, true, RIGHT);
    for (int x = 0; x < w; x++) std::copy_n(full.column(from + x) + 8, h, plain.column(x));
  }
  for (int x = 576; x < 576 + w; x++) for (int y = 0; y < 8; y++) c.column(x)[y] = over(c.column(x)[y], pack(PAPER), (uint32_t)(alpha * 256));  // the cats and their lamp
  lay(c, plain, {576, 8, (float)w, (float)h, 34}, alpha);
}
