#include "views.h"

#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

#include "settings.h"

static const Rgb PANEL{17, 22, 29}, FAINT{150, 162, 176}, WANT{55, 235, 150}, CYAN{70, 200, 255};

int viewAt(int group, int row, bool drove) { return group == 2 ? (drove == (row == 0) ? AFTER : BEFORE) : group == 1 ? TRUCK + row : row; }

void viewDots(Canvas& c, int view, bool drove) {
  const Rgb rest{120, 130, 140};
  const int group = view >= BEFORE ? 2 : view >= TRUCK ? 1 : 0;
  for (int i = 0; i < GROUPS; i++) c.dot(967 + (i - 1) * 20, 309, i == group ? 5 : 3.5f, i == group ? WHITE : rest, i == group ? 1 : 0.8f);
  for (int i = 0; i < ROWS[group]; i++) {
    const float y = 152 + (i - (ROWS[group] - 1) / 2.0f) * 24;
    if (viewAt(group, i, drove) == view) c.box(1473, y - 10, 6, 20, 3, WHITE); else c.dot(1476, y, 3, rest, 0.8f);
  }
}

// A number, or a dash when it isn't known.
static std::string said(const char* format, float v) {
  if (!std::isfinite(v)) return "\u2013";
  char t[32]; snprintf(t, sizeof t, format, v);
  return !strcmp(t, "-0") ? "0" : t;
}
static void words(Canvas& c, float x, float y, const std::string& s, float size, Rgb k = WHITE, bool bold = true, Align a = LEFT) { c.text(x, y, s.c_str(), size, k, bold, a); }

// ===== what the model is thinking =====
static void drawModel(Canvas& c, const Drive& d, const History& h) {
  char t[32];
  // what it sees: the lines themselves, in empty space
  const float ax = 584, bx = 976;
  c.box(ax, 8, bx - ax, 288, 14, PANEL);
  const int left = c.x0, right = c.x1;
  c.x0 = (int)ax + 4; c.x1 = (int)bx - 4;
  const auto point = [&](float x, float l, float& px, float& py) { const float z = x + 6; px = 780 - l * 270 / z; py = 84 + 270 * 1.7f / z; };
  for (float x = -4; x < 75; x += 5) { float a, b, e, f; const float w = x + 5 - fmodf((float)d.along, 5); point(std::max(-4.0f, w), 14, a, b); point(std::max(-4.0f, w), -14, e, f); if (b < 292) c.line(a, b, e, f, 1, {26, 36, 46}); }
  // the points it sent, joined; the first one reaches back to the truck
  const auto each = [&](const Drive::Line& l, const auto& f) {
    if (l.at.size() < 2) return;
    float x0 = -4, y0 = l.at[0].second;
    for (const auto& [x, y] : l.at) {
      if (x - x0 < 0.5f) continue;
      const int n = std::max(1, (int)((x - x0) / 3));  // short pieces, as the picture bends straight ones
      for (int i = 0; i < n; i++) {
        const float a = x0 + (x - x0) * i / n, b = x0 + (x - x0) * (i + 1) / n;
        f(a, y0 + (y - y0) * i / n, b, y0 + (y - y0) * (i + 1) / n);
      }
      x0 = x; y0 = y;
    }
  };
  each(d.path, [&](float x0, float l0, float x1, float l1) {
    float q[4][2];
    point(x0, l0 + 0.9f, q[0][0], q[0][1]); point(x1, l1 + 0.9f, q[1][0], q[1][1]); point(x1, l1 - 0.9f, q[2][0], q[2][1]); point(x0, l0 - 0.9f, q[3][0], q[3][1]);
    q[0][1] += 1.2f; q[3][1] += 1.2f;
    for (auto& v : q) v[1] = std::min(v[1], 291.0f);
    c.quad(q, mix(PANEL, d.braking ? AMBER : WANT, 0.64f - 0.3f * std::min(1.0f, x1 / 66)));
  });
  const auto draw = [&](const Drive::Line& l, Rgb k, float wide) {
    if (l.sure < 0.08f) return;
    each(l, [&](float x0, float l0, float x1, float l1) {
      float a, b, e, f; point(x0, l0, a, b); point(x1, l1, e, f);
      if (f < 292) c.line(a, std::min(b, 300.0f), e, f, std::max(1.3f, wide * 270 / (x0 + 7)), k, std::max(0.25f, 1 - x0 / 100) * (0.25f + 0.75f * l.sure));
    });
  };
  for (const auto& l : d.edges) draw(l, RED, 0.1f);
  for (const auto& l : d.lanes) draw(l, WHITE, 0.12f);
  if (d.lead > 0) {
    float a, b; const float x = std::min(72.0f, 6 + d.lead * 0.45f); point(x, 0, a, b);
    const float s = std::max(9.0f, 420 / (x + 6)), q[4][2] = {{a, b - s * 1.5f}, {a, b - s * 1.5f}, {a + s, b}, {a - s, b}};
    c.quad(q, CYAN); snprintf(t, sizeof t, "Car, %.0f ft", d.lead * 3.281f); c.text(a - s - 6, b - s * 0.7f, t, 17, CYAN, true, RIGHT);
  }
  c.x0 = left; c.x1 = right;
  c.text(598, 28, "What it sees", 19, FAINT, false, LEFT);

  // how fast: the truck, what the model wants two seconds later, and what A-ICBM asks for
  c.box(984, 8, 372, 288, 14, PANEL); c.text(998, 28, "Last 20 sec", 19, FAINT, false, LEFT);
  const int all = 41, have = std::min(all, (int)h.moments.size()), first = (int)h.moments.size() - have;
  float lo = 1e9f, hi = 0;
  for (int i = first; i < first + have; i++) for (const float v : {h.moments[i].mph, h.moments[i].model, h.moments[i].target}) if (v > 0) { lo = std::min(lo, v); hi = std::max(hi, v); }
  if (hi <= 0) { lo = 0; hi = 10; }
  const int low = std::max(0, (int)floorf((lo - 3) / 10) * 10), high = std::max(low + 20, (int)ceilf((hi + 2) / 10) * 10);
  const auto X = [&](int i) { return 1032 + (all - have + i - first) * 308.0f / (all - 1); };
  const auto Y = [&](float v) { return 258 - (std::max(v, (float)low) - low) / (high - low) * 190; };
  const int step = high - low > 50 ? 20 : 10;
  for (int v = low; v <= high; v += step) { c.box(1032, Y(v), 308, 1, 0, {38, 48, 60}); snprintf(t, sizeof t, "%d", v); c.text(1024, Y(v), t, 16, FAINT, false, RIGHT); }
  const auto curve = [&](float History::Moment::* what, float w, Rgb k) {
    for (int i = first; i + 1 < first + have; i++) {
      const float p = h.moments[i].*what, q = h.moments[i + 1].*what;
      if (what == &History::Moment::mph || (p > 0 && q > 0)) c.line(X(i), Y(p), X(i + 1), Y(q), w, k);
    }
  };
  curve(&History::Moment::target, 3, AMBER); curve(&History::Moment::model, 4, WANT); curve(&History::Moment::mph, 5, WHITE);
  for (int q = 0; q <= 20; q += 5) { if (q < 20) snprintf(t, sizeof t, "-%ds", 20 - q); else snprintf(t, sizeof t, "now"); c.text(1032 + q * 15.4f, 276, t, 15, FAINT, false); }
  c.box(1108, 24, 18, 5, 2, WHITE); c.text(1131, 27, "You", 16, WHITE, true, LEFT);
  c.box(1172, 24, 18, 5, 2, WANT); c.text(1195, 27, "Model", 16, WANT, true, LEFT);
  c.box(1256, 24, 18, 5, 2, AMBER); c.text(1279, 27, "A-ICBM", 16, AMBER, true, LEFT);

  // gas and brake: asked for, and what the truck does
  c.box(1364, 8, 108, 288, 14, PANEL); c.text(1418, 28, "Gas", 18, FAINT, false); c.text(1418, 262, "Brake", 18, FAINT, false);
  const struct { float x, v; Rgb c; const char* t; } bar[2] = {{1391, d.wants, WANT, "wants"}, {1445, d.does, WHITE, "does"}};
  for (const auto& b : bar) {
    c.box(b.x - 15, 46, 30, 198, 8, {32, 40, 50});
    const float up = std::isfinite(b.v) ? std::clamp(b.v / 2.6f, -1.0f, 1.0f) * 97 : 0;
    if (fabsf(up) > 1) c.box(b.x - 15, up > 0 ? 145 - up : 145, 30, fabsf(up), 4, b.c);
    c.text(b.x, 283, b.t, 15, b.c);
  }
  c.box(1370, 144, 96, 2, 0, FAINT);
}

// ===== what happened and why =====
static std::string ago(float s) {
  char t[32];
  if (s < 10) return "Just now";
  if (s < 60) { snprintf(t, sizeof t, "%d sec ago", (int)(s / 10) * 10); return t; }
  if (s < 3600) snprintf(t, sizeof t, "%d min ago", (int)(s / 60)); else snprintf(t, sizeof t, "%d h %d min ago", (int)(s / 3600), (int)(s / 60) % 60);
  return t;
}
static void drawHistory(Canvas& c, const Drive& d, const History& h, float scroll) {
  const float x = 584, w = 876, top = 8;
  if (h.entries.empty()) {
    c.box(x, top, w, LIST, 14, PANEL);
    words(c, x + w / 2, 130, "Nothing yet", 32, WHITE, true, MIDDLE);
    words(c, x + w / 2, 172, "What A-ICBM does on this drive, and why, shows up here", 21, FAINT, false, MIDDLE);
    return;
  }
  for (size_t i = (size_t)std::max(0.0f, scroll / ENTRY); i < h.entries.size(); i++) {
    const float y = top + i * ENTRY - scroll;
    if (y > top + LIST) break;
    const History::Entry& e = h.entries[i];
    c.box(x, y, w, ENTRY - 6, 11, e.open ? mix(PANEL, e.colour, 0.2f) : Rgb{22, 28, 37});
    c.box(x + 10, y + 11, 6, ENTRY - 28, 3, e.colour);
    const bool alone = e.why.empty();
    words(c, x + 32, y + (alone ? 32 : 21), e.title, 27, e.colour);
    if (!alone) words(c, x + 32, y + 48, e.why, 20, SOFT, false);
    if (e.from > 0 && e.to > 0 && lroundf(e.from) != lroundf(e.to)) {
      const std::string to = said("%.0f", e.to); const float r = x + 690, a = r - 52;
      words(c, r, y + 32, to, 35, WHITE, true, RIGHT);
      c.line(a - 26, y + 32, a, y + 32, 3, FAINT); c.line(a - 9, y + 24, a, y + 32, 3, FAINT); c.line(a - 9, y + 40, a, y + 32, 3, FAINT);
      words(c, a - 38, y + 32, said("%.0f", e.from), 35, SOFT, true, RIGHT);
    }
    words(c, x + w - 16, y + 32, e.open ? "Now" : ago(d.clock - e.until), e.open ? 24 : 20, e.open ? e.colour : FAINT, e.open, RIGHT);
  }
  c.box(x, 0, w, top, 0, PAPER); c.box(x, top + LIST, w, 320 - top - LIST, 0, PAPER);
  if (const float all = h.entries.size() * ENTRY - 6; all > LIST) {  // how far down it is
    const float part = std::max(26.0f, LIST * LIST / all);
    c.box(1464, top + (LIST - part) * std::clamp(scroll / (all - LIST), 0.0f, 1.0f), 4, part, 2, {70, 84, 100});
  }
}

// ===== the truck =====
static const Rgb GAS{255, 140, 66}, TAB{38, 48, 60};
static const float PLAIN[3] = {1, 1, 1};
static Rgb coldOr(float f, Rgb k) { return f <= 37 ? CYAN : k; }  // when the truck's own dash warns of ice
static Rgb modeColour(const std::string& m) { return m.empty() ? FAINT : m == "Eco" ? GREEN : m == "Sport" ? AMBER : m == "Normal" ? WHITE : CYAN; }
static Rgb runColour(Drive::Power p) { return p == Drive::GAS ? GAS : p == Drive::CHARGING ? CYAN : p == Drive::ELECTRIC ? GREEN : FAINT; }

static void drawTruck(Canvas& c, const Drive& d) {
  const Truck& t = d.truck;
  c.box(584, 8, 600, 288, 14, PANEL);
  c.glow(884, 152, 260, {70, 90, 110}, 0.2f);
  c.sprite(picture("truck_above"), 634, 44, 500, 224, PLAIN);
  const auto pill = [&](float x, const std::string& a, const char* b, Rgb k) {
    const float w = std::max(Canvas::width(a.c_str(), 28), Canvas::width(b, 15, false)) + 28;
    c.box(x - w / 2, 121, w, 62, 13, {10, 14, 20}, 0.88f);
    words(c, x, 143, a, 28, k, true, MIDDLE); words(c, x, 169, b, 15, SOFT, false, MIDDLE);
  };
  pill(718, said("%.0f%%", t.battery), "hybrid battery", t.battery >= 0 ? GREEN : WHITE);
  pill(866, said("%.0f\u00b0F", t.inside), "inside", WHITE);
  pill(1050, said("%.0f\u00b0F", t.engine), "engine", WHITE);
  float psi, others;
  const int low = t.lowTire(psi, others);
  const struct { float x, y; } at[4] = {{1036, 27}, {1036, 279}, {734, 27}, {734, 279}};  // its nose is to the right
  for (int i = 0; i < 4; i++) words(c, at[i].x, at[i].y, said("%.0f psi", t.tire[i]), 25, i == low ? AMBER : WHITE, true, MIDDLE);
  if (const char* open = t.opened()) { const std::string s = std::string(open) + " open"; const float w = Canvas::width(s.c_str(), 19) + 26; c.box(884 - w / 2, 12, w, 32, 9, AMBER); words(c, 884, 28, s, 19, BLACK, true, MIDDLE); }

  c.box(1192, 8, 280, 92, 14, PANEL);
  words(c, 1206, 28, "Engine", 17, FAINT, false);
  if (const int rpm = std::isfinite(t.rpm) ? (int)lroundf(t.rpm / 10) * 10 : -1; rpm > 0) {
    char n[16]; if (rpm >= 1000) snprintf(n, sizeof n, "%d,%03d", rpm / 1000, rpm % 1000); else snprintf(n, sizeof n, "%d", rpm);
    words(c, 1206, 68, n, 42); words(c, 1212 + Canvas::width(n, 42), 74, "rpm", 18, FAINT, false);
  } else words(c, 1206, 68, rpm < 0 ? "\u2013" : "Off", 42, rpm < 0 ? WHITE : GREEN);
  for (int i = 0; i < 12; i++) { const float h = 10 + i * 2.6f; c.box(1366 + i * 8, 86 - h, 5.5f, h, 2, t.rpm > i * 500 + 100 ? i > 9 ? RED : TEAL : i > 9 ? Rgb{70, 34, 38} : TAB); }
  const auto card = [&](float x, float y, const char* name, const std::string& v, const char* unit, Rgb k) {
    c.box(x, y, 136, 90, 14, PANEL); words(c, x + 14, y + 20, name, 17, FAINT, false);
    fit(c, x + 14, y + 60, v, 38, 112, k);
    if (*unit) words(c, x + 20 + Canvas::width(v.c_str(), 38), y + 66, unit, 18, FAINT, false);
  };
  card(1192, 108, "Average", (d.mpg > 0 ? "~" : "") + said("%.0f", d.mpg), d.mpg > 0 ? "mpg" : "", WHITE);
  card(1336, 108, "Gas", said("%.0f%%", std::clamp(t.gas, 0.0f, 100.0f)), "", t.gas < 15 ? RED : t.gas >= 0 ? AMBER : WHITE);
  card(1192, 206, "Outside", said("%.0f\u00b0F", t.outside), "", coldOr(t.outside, WHITE));
  card(1336, 206, "Mode", t.mode.empty() ? "\u2013" : t.mode, "", t.mode.empty() ? WHITE : modeColour(t.mode));
}

static void drawPower(Canvas& c, const Drive& d, const History& h) {
  const Truck& t = d.truck;
  const Drive::Power p = d.power();
  const Rgb k = runColour(p);
  const bool engine = t.rpm > 300;
  c.box(584, 8, 888, 288, 14, PANEL);
  words(c, 600, 30, "Where the power goes", 19, FAINT, false);
  c.sprite(picture("truck_beside"), 604, 44, 560, 200, PLAIN);
  const float ex = 682, ey = 132, bx = 902, by = 180, fx = 689, fy = 204;  // the engine, the battery and the front wheel
  const float run = d.clock * 60 - floorf(d.clock * 60 / 30) * 30;
  if (p == Drive::ELECTRIC || p == Drive::CHARGING || p == Drive::GAS) c.glow(fx, fy, 70, k, 0.5f);
  if (p == Drive::ELECTRIC || p == Drive::CHARGING) {  // out of the battery, or back into it
    const bool back = p == Drive::CHARGING;
    c.glow(bx, by, 90, k, 0.45f);
    c.line(bx - 50, by, fx + 52, by, 16, k, 0.22f);
    for (float x = fx + 56 + (back ? run : 30 - run); x < bx - 54; x += 30) { const float s = back ? 9 : -9; c.line(x, by - 9, x + s, by, 5, k, 0.9f); c.line(x + s, by, x, by + 9, 5, k, 0.9f); }
  }
  if (engine) {  // down to the wheel
    c.glow(ex, ey, 70, GAS, 0.4f);
    if (d.mph >= 1 && p == Drive::GAS) for (float y = ey + 24 + run * 0.8f; y < fy - 14; y += 24) { c.line(fx - 9, y, fx, y + 8, 5, GAS, 0.9f); c.line(fx, y + 8, fx + 9, y, 5, GAS, 0.9f); }
  }
  const Rgb cell = t.battery >= 0 ? GREEN : FAINT;
  c.box(bx - 46, by - 24, 92, 48, 10, {10, 20, 16}, 0.95f, 3, cell); c.box(bx + 46, by - 9, 6, 18, 2, cell);
  words(c, bx, by, said("%.0f%%", t.battery), 27, cell, true, MIDDLE);
  c.box(ex - 54, ey - 19, 108, 38, 10, {10, 14, 20}, 0.88f, 2, engine ? GAS : Rgb{90, 100, 112});
  words(c, ex, ey, !std::isfinite(t.rpm) ? "Engine \u2013" : engine ? "Engine on" : "Engine off", 17, engine ? GAS : SOFT, true, MIDDLE);

  // the last five minutes, the same ones joined
  const int n = (int)h.power.size(); const float wide = 560.0f / History::SECONDS;
  c.box(604, 254, 560, 13, 3, TAB);
  for (int i = 0, j; i < n; i = j) {
    for (j = i + 1; j < n && h.power[(size_t)j] == h.power[(size_t)i]; j++) {}
    if (const auto was = (Drive::Power)h.power[(size_t)i]; was != Drive::UNKNOWN && was != Drive::STILL) c.box(1164 - (n - i) * wide, 254, (j - i) * wide + 0.4f, 13, 0, runColour(was));
  }
  words(c, 604, 281, "5 min ago", 15, FAINT, false); words(c, 1164, 281, "now", 15, FAINT, false, RIGHT);
  float x = 742;
  for (const auto& [name, of] : {std::pair<const char*, Rgb>{"Gas", GAS}, {"Electric", GREEN}, {"Charging", CYAN}}) { c.dot(x, 281, 5, of); words(c, x + 11, 281, name, 15, SOFT, false); x += 36 + Canvas::width(name, 15, false); }

  c.box(1184, 24, 1, 256, 0, TAB);
  words(c, 1204, 40, "Running on", 18, FAINT, false);
  words(c, 1204, 76, p == Drive::GAS ? "Gas" : p == Drive::ELECTRIC ? "Electric" : p == Drive::CHARGING ? "Charging" : p == Drive::STILL ? "Resting" : "\u2013", 44, p == Drive::UNKNOWN ? WHITE : k);
  const bool back = t.wheelKw < -0.5f;
  words(c, 1204, 122, back ? "Back from the wheels" : "To the wheels", 18, FAINT, false);
  const std::string kw = said("%.0f", fabsf(t.wheelKw));
  words(c, 1204, 154, kw, 38, back ? CYAN : WHITE); if (std::isfinite(t.wheelKw)) words(c, 1212 + Canvas::width(kw.c_str(), 38), 160, "kW", 18, FAINT, false);
  words(c, 1204, 196, "This drive", 18, FAINT, false);
  words(c, 1204, 226, h.milesKnown > 0.1 ? said("%.0f%% electric", (float)(h.milesElectric / h.milesKnown * 100)) : "\u2013", 24);
  if (h.slowingKnown) words(c, 1204, 260, said("~%.1f kWh won back slowing", (float)h.wonBack), 17, CYAN);
}

static void drawMotion(Canvas& c, const Drive& d, const History& h) {
  const Truck& t = d.truck;
  c.box(584, 8, 300, 288, 14, PANEL); words(c, 600, 30, "G-force", 19, FAINT, false);
  const float x = 734, y = 164, much = 220;  // pixels for 1 g: a ring is 0.15
  for (int r = 3; r > 0; r--) { c.dot(x, y, r * 33 + 1.5f, {58, 72, 88}); c.dot(x, y, r * 33 - 0.5f, r % 2 ? Rgb{20, 27, 35} : PANEL); }
  c.box(x - 99, y - 0.5f, 198, 1, 0, {58, 72, 88}); c.box(x - 0.5f, y - 99, 1, 198, 0, {58, 72, 88});
  words(c, x, 52, "gas", 14, FAINT, false, MIDDLE); words(c, x, 278, "brake", 14, FAINT, false, MIDDLE);
  const auto spot = [&](float right, float faster, float& px, float& py) { const float k = much * std::min(1.0f, 0.44f / std::max(0.01f, sqrtf(right * right + faster * faster))); px = x + right * k; py = y - faster * k; };
  const bool known = std::isfinite(t.faster) && std::isfinite(t.left);
  if (known) {
    float ax = 0, ay = 0, bx, by; int i = 0;
    for (const auto& [right, faster] : h.pushes) { spot(right, faster, bx, by); if (i++) c.line(ax, ay, bx, by, 4, TEAL, 0.05f + 0.5f * i / h.pushes.size()); ax = bx; ay = by; }
    spot(-t.left, t.faster, bx, by);
    if (i) c.line(ax, ay, bx, by, 4, TEAL, 0.55f);
    c.glow(bx, by, 34, TEAL, 0.6f); c.dot(bx, by, 11, TEAL); c.dot(bx, by, 5, WHITE);
  }
  words(c, 868, 30, known ? said("%.2f g", sqrtf(t.left * t.left + t.faster * t.faster)) : "\u2013", 22, WHITE, true, RIGHT);

  c.box(892, 8, 276, 288, 14, PANEL); words(c, 908, 30, "Steering and pedals", 19, FAINT, false);
  const float wx = 984, wy = 150, a = std::isfinite(d.steer) ? -d.steer * (float)M_PI / 180 : 0;
  const Rgb rim = std::isfinite(d.steer) ? SOFT : Rgb{70, 80, 92};
  c.dot(wx, wy, 62, rim); c.dot(wx, wy, 49, PANEL);
  for (const float q : {a, a + (float)M_PI, a + (float)M_PI / 2}) c.line(wx, wy, wx + cosf(q) * 54, wy + sinf(q) * 54, 13, rim);
  c.dot(wx, wy, 18, rim);
  const float up = a - (float)M_PI / 2; c.line(wx + cosf(up) * 50, wy + sinf(up) * 50, wx + cosf(up) * 61, wy + sinf(up) * 61, 12, TEAL);
  words(c, wx, 246, !std::isfinite(d.steer) ? "\u2013" : fabsf(d.steer) < 3 ? "Straight" : said(d.steer > 0 ? "%.0f\u00b0 left" : "%.0f\u00b0 right", fabsf(d.steer)), 24, WHITE, true, MIDDLE);
  // the brakes have no 100% that is known, so theirs is only on or off beside the bar
  const struct { float x, part; Rgb k; const char* name; std::string v; } bar[2] = {{1084, t.pedal / 100, GREEN, "Gas", said("%.0f%%", t.pedal)}, {1134, t.brake / 3000, RED, "Brake", t.braking < 0 ? "\u2013" : t.braking ? "On" : "Off"}};
  for (const auto& b : bar) {
    c.box(b.x - 15, 62, 30, 160, 8, {32, 40, 50});
    if (const float tall = std::isfinite(b.part) ? 160 * std::min(1.0f, b.part) : 0; tall > 2) c.box(b.x - 15, 222 - tall, 30, tall, std::min(6.0f, tall / 2), b.k);
    words(c, b.x, 243, b.v, 18, WHITE, true, MIDDLE); words(c, b.x, 268, b.name, 16, FAINT, false, MIDDLE);
  }

  c.box(1176, 8, 296, 288, 14, PANEL); words(c, 1192, 30, "All-wheel drive", 19, FAINT, false);
  c.sprite(picture("truck_small"), 1198, 52, 104, 232, PLAIN);
  const bool drives = d.mph >= 1 && t.wheelKw > 0.5f, helps = t.rear >= 20;
  for (int i = 0; i < 4; i++) {
    const float qx = 1198 + (i % 2 ? 98 : 6), qy = 52 + 232 * (i < 2 ? 0.235f : 0.79f), k = i < 2 ? (drives ? 1 : 0) : helps ? std::clamp(0.35f + t.rear / 500, 0.0f, 1.0f) : 0;
    if (k > 0) c.glow(qx, qy, 30, TEAL, 0.6f * k);
    c.box(qx - 7, qy - 20, 14, 40, 5, mix(Rgb{66, 78, 92}, TEAL, k));
  }
  words(c, 1330, 76, "Rear wheels", 17, FAINT, false); words(c, 1330, 104, !std::isfinite(t.rear) ? "\u2013" : helps ? "Helping" : "Resting", 29, helps ? TEAL : WHITE);
  words(c, 1330, 152, "Grip", 17, FAINT, false); words(c, 1330, 180, t.grip < 0 ? "\u2013" : t.grip ? "Good" : "Slipping", 29, t.grip < 0 ? WHITE : t.grip ? GREEN : AMBER);
  words(c, 1330, 228, "Mode", 17, FAINT, false); fit(c, 1330, 256, t.mode.empty() ? "\u2013" : t.mode, 29, 132, t.mode.empty() ? WHITE : modeColour(t.mode));
}

// ===== parked =====
static const int BED_X = 454 + 364, BED_Y = 124, RAIL = BED_Y + 44;  // where bake.py cut them out; below the rail they are hidden

void drawCat(Canvas& c, const char* name, int x0, int y0, int rail, float t) {
  if (t <= 0) return;
  const float down = (rail - y0 + 2) * expf(-6.5f * t) * cosf(8.5f * t);  // up, a little too far, and back
  const Picture::Level& s = picture(name).level[0];
  const int whole = (int)floorf(down); const uint32_t part = (uint32_t)((down - whole) * 256);
  for (int x = 0; x < s.w; x++) {
    uint32_t* p = c.column(x0 + x);
    for (int y = std::max(0, y0 + whole); y < rail + 4; y++) {
      const int row = y - y0 - whole;  // between this row and the one above it
      const uint32_t a = row >= 0 && row < s.h ? s.px[(size_t)row * s.w + x] : 0, b = row >= 1 && row <= s.h ? s.px[(size_t)(row - 1) * s.w + x] : 0;
      const uint32_t aa = (a >> 24) * (256 - part), ab = (b >> 24) * part, all = aa + ab;
      if (all < 256) continue;
      const float dark = y > rail - 10 ? 1 - 0.45f * std::min(1.0f, (y - rail + 10) / 10.0f) : 1;  // it gets darker down in the bed
      uint32_t q = 0;
      for (int sh = 0; sh < 24; sh += 8) q |= (uint32_t)(((a >> sh & 255) * (uint64_t)aa + (b >> sh & 255) * (uint64_t)ab) / all * dark) << sh;
      p[y] = over(p[y], q, std::min(256u, all / 255));
    }
  }
}

static float lamp(float t) {  // how bright it is: two tries, then it catches
  static const float at[][2] = {{0.40f, 0}, {0.43f, 0.55f}, {0.50f, 0.45f}, {0.54f, 0.04f}, {0.74f, 0.04f}, {0.77f, 0.75f}, {0.85f, 0.6f}, {0.90f, 0.12f}, {1.06f, 0.12f}, {1.12f, 0.9f}, {1.22f, 0.8f}, {1.45f, 1}};
  if (t <= at[0][0]) return 0;
  for (size_t i = 1; i < std::size(at); i++) if (t < at[i][0]) return at[i - 1][1] + (at[i][1] - at[i - 1][1]) * (t - at[i - 1][0]) / (at[i][0] - at[i - 1][0]);
  return 1;
}

static void drawGarage(Canvas& c, float cats) {
  const Picture& g = picture("garage");
  const float one[3] = {1, 1, 1}, on = lamp(cats);
  const Picture::Level &lit = g.level[0], &dark = picture("garage_dark").level[0];
  for (int x = 0; x < lit.w; x++) {
    uint32_t* p = c.column(454 + x);
    const uint32_t k = (uint32_t)(on * 256);
    for (int y = 0; y < std::min(c.h, lit.h); y++) { const size_t i = (size_t)y * lit.w + x; p[y] = k == 256 ? lit.px[i] & 0xffffff : over(dark.px[i], lit.px[i], k); }
  }
  drawCat(c, "cat_black", BED_X, BED_Y, RAIL, cats - 1.85f); drawCat(c, "cat_white", BED_X, BED_Y, RAIL, cats - 1.45f);  // Kitty, the white one, goes first: she is the eldest
  if (cats > 1.45f) { const Picture& side = picture("bed_side"); c.sprite(side, BED_X, BED_Y, (float)side.w(), (float)side.h(), one); }
  const int r = 34, end = 454 + g.w();  // rounded like its left side, which the panel does
  for (int x = 0; x < r; x++) {
    uint32_t* p = c.column(end - 1 - x);
    for (int y = 0; y < r; y++) {
      const float dx = r - x - 0.5f, dy = r - y - 0.5f, out = std::clamp(sqrtf(dx * dx + dy * dy) - r + 0.5f, 0.0f, 1.0f);
      if (out <= 0) continue;
      const uint32_t k = (uint32_t)(out * 256);
      p[y] = over(p[y], pack(PAPER), k); p[c.h - 1 - y] = over(p[c.h - 1 - y], pack(PAPER), k);
    }
  }
}

static void drawBefore(Canvas& c, const Drive& d) {
  const Truck& t = d.truck;
  c.box(1048, 8, 424, 288, 14, PANEL); words(c, 1064, 34, "Before you go", 25);
  if (t.hour >= 0) { char n[16]; snprintf(n, sizeof n, "%d:%02d %s", (t.hour + 11) % 12 + 1, t.minute, t.hour < 12 ? "am" : "pm"); words(c, 1456, 34, n, 18, FAINT, false, RIGHT); }
  const bool ice = t.outside <= 35;
  bool even = true, tires = true; std::string each;
  for (int i = 0; i < 4; i++) { tires = tires && std::isfinite(t.tire[i]); even = even && t.tire[i] >= 26; each += said("%.0f", t.tire[i]) + (i < 3 ? "  " : " psi"); }  // 26: low for any of these trucks
  float psi, others; even = even && t.lowTire(psi, others) < 0;
  std::string open = t.opened() ? std::string(t.opened()) + " open" : t.doors ? "Closed" : "\u2013";
  if (t.open.size() > 1) { char n[24]; snprintf(n, sizeof n, "%d are open", (int)t.open.size()); open = n; }
  const struct { const char* name; std::string v; int well; } row[5] = {  // well: 1 yes, 0 no, -1 not known
      {"Outside", said("%.0f\u00b0F", t.outside) + (ice ? ", may be icy" : ""), std::isfinite(t.outside) ? !ice : -1},
      {"Tires", tires ? each : "\u2013", tires ? even : -1},
      {"Hybrid battery", said("%.0f%%", t.battery), std::isfinite(t.battery) ? 1 : -1},
      {"Gas", said("%.0f%%", std::clamp(t.gas, 0.0f, 100.0f)), std::isfinite(t.gas) ? t.gas >= 15 : -1},
      {"Doors and tailgate", open, t.doors ? t.open.empty() : -1}};
  for (int i = 0; i < 5; i++) {
    const float y = 80 + i * 46;
    if (i) c.box(1064, y - 23, 392, 1, 0, TAB);
    c.dot(1072, y, 6, row[i].well < 0 ? Rgb{70, 80, 92} : row[i].well ? GREEN : AMBER);
    words(c, 1090, y, row[i].name, 21, SOFT, false); words(c, 1456, y, row[i].v, 22, row[i].well == 0 ? AMBER : row[i].well < 0 ? FAINT : WHITE, true, RIGHT);
  }
}

static void drawAfter(Canvas& c, const Drive& d, const History& h) {
  char t[48];
  c.box(1048, 8, 424, 178, 14, PANEL); words(c, 1064, 34, h.seconds < 1 ? "No drive yet" : d.numbers() ? "This drive" : "Last drive", 24);
  if (h.seconds >= 1) { snprintf(t, sizeof t, "%.1f miles, %.0f min", h.miles, h.seconds / 60); words(c, 1456, 34, t, 18, FAINT, false, RIGHT); }
  const struct { std::string v; const char* name; Rgb k; } num[3] = {{(h.mpg > 0 ? "~" : "") + said("%.0f", h.mpg), "average mpg", WHITE},
      {h.milesKnown > 0.1 ? said("%.0f%%", (float)(h.milesElectric / h.milesKnown * 100)) : "\u2013", "electric", GREEN}, {h.slowingKnown ? said("~%.1f", (float)h.wonBack) : "\u2013", "kWh won back", CYAN}};
  for (int i = 0; i < 3; i++) { words(c, 1118 + i * 142, 82, num[i].v, 44, num[i].v == "\u2013" ? WHITE : num[i].k, true, MIDDLE); words(c, 1118 + i * 142, 114, num[i].name, 17, FAINT, false, MIDDLE); }
  const float part = h.seconds > 1 ? (float)(h.driven / h.seconds) : 0;
  c.box(1064, 138, 392, 16, 8, {38, 48, 60}); if (part > 0.05f) c.box(1064, 138, 392 * part, 16, 8, TEAL);
  snprintf(t, sizeof t, "A-ICBM on %.0f%% of the time", part * 100); words(c, 1064, 170, t, 16, TEAL);
  const struct { const char* name; int v; } count[2] = {{"Curves slowed for", h.curves}, {"Slower cars", h.cars}};
  const char* open = d.truck.opened();
  for (int i = 0; i < 2; i++) {
    const float x = 1048 + i * 216;
    if (i && open) { c.box(x, 194, 208, 102, 14, mix(PANEL, AMBER, 0.16f), 1, 2, AMBER); fit(c, x + 104, 230, open, 24, 190, AMBER, true, MIDDLE); words(c, x + 104, 264, "is still open", 20, WHITE, false, MIDDLE); break; }
    c.box(x, 194, 208, 102, 14, PANEL); snprintf(t, sizeof t, "%d", count[i].v);
    words(c, x + 104, 232, t, 40, WHITE, true, MIDDLE); words(c, x + 104, 268, count[i].name, 18, FAINT, false, MIDDLE);
  }
}

// ===== nobody to talk to =====
void drawLooking(Canvas& c, const Drive& d, const Health& hp, float cats) {
  c.fill(454, c.w, PAPER);
  drawGarage(c, cats);
  char t[48];
  const bool home = hp.wifi == "home", spot = hp.wifi == "hotspot", wifi = home ? hp.wifiSays == "Connected" : spot && hp.wifiSays == "Ready";
  const bool btPaired = hp.bt == "paired", btParked = !d.answers && hp.comma.rfind("BLE", 0) == 0;
  c.box(1048, 8, 424, 178, 14, PANEL);
  const char *title, *a, *b;
  std::string btLine;
  Rgb titleC = WHITE, dotC = TEAL;
  if (d.answers) { title = "The comma is here"; a = "But A-ICBM isn't running."; b = "Is its USB adapter plugged in?"; titleC = dotC = AMBER; }
  else if (btParked) { title = "BluePilot parked"; a = "Connected over Bluetooth."; b = "Driving view starts at ignition"; titleC = GREEN; dotC = GREEN; }
  else if (btPaired) { title = "Looking for the comma"; btLine = "Bluetooth paired (" + hp.btSays + ")."; a = btLine.c_str(); b = "Connects when your comma wakes up"; }
  else if (!wifi) { title = "Getting on Wi-Fi"; a = home ? "Looking for your home Wi-Fi" : "The hotspot is starting"; b = home ? "It switches to Hotspot if it can't" : "It takes a few seconds"; }
  else if (home) { title = "Looking for the comma"; a = "Connected to your home Wi-Fi."; b = "It shows up when it's on there too"; }
  else { title = "Looking for the comma"; a = "It joins this hotspot soon after"; b = "you turn the vehicle on"; }
  c.text(1066, 38, title, 29, titleC, true, LEFT);
  c.text(1066, 82, a, 22, SOFT, false, LEFT); c.text(1066, 112, b, 22, SOFT, false, LEFT);
  snprintf(t, sizeof t, "%d:%02d", (int)d.away / 60, (int)d.away % 60);
  c.text(1066, 156, t, 26, FAINT, true, LEFT);
  for (int i = 0; i < 3; i++) c.dot(1424 + i * 16, 156, 4 + 1.6f * std::max(0.0f, sinf(d.clock * 4 - i * 0.9f)), dotC);
  // how far it gets
  const struct { const char* name; Rgb k; } step[3] = {
      {btPaired ? "Bluetooth" : "Wi-Fi", btPaired ? GREEN : wifi ? GREEN : AMBER},
      {"Comma", d.answers || btParked ? GREEN : (btPaired || wifi) ? AMBER : FAINT},
      {btPaired ? "Driving" : "A-ICBM", d.answers ? RED : btParked ? TEAL : FAINT}};
  c.box(1048, 194, 424, 102, 14, PANEL);
  for (int i = 0; i < 3; i++) { const float x = 1118 + i * 142; if (i) c.box(x - 116, 229, 90, 4, 2, {50, 62, 76}); c.dot(x, 231, 13, step[i].k); c.text(x, 270, step[i].name, 19, WHITE); }
  viewDots(c, ROAD);
}

void drawView(Canvas& c, int view, const Drive& d, const History& h, const Look& look) {
  c.fill(454, c.w, PAPER);
  if (view == BEFORE || view == AFTER) drawGarage(c, look.cats); else numbersColumn(c, d);
  switch (view) {
    case MODEL: drawModel(c, d, h); break;
    case WHY: drawHistory(c, d, h, look.scroll); break;
    case TRUCK: drawTruck(c, d); break;
    case POWER: drawPower(c, d, h); break;
    case MOTION: drawMotion(c, d, h); break;
    case BEFORE: drawBefore(c, d); break;
    default: drawAfter(c, d, h);
  }
  if (d.mode == Drive::LIVE && d.nativeOnly && (view == TRUCK || view == POWER || view == MOTION)) {
    const char* const tip = "Native BluePilot BLE  \u00b7  Optional add-on unlocks full vehicle gauges";
    const float w = Canvas::width(tip, 15, false) + 28;
    c.box(967 - w / 2, 264, w, 28, 8, {12, 17, 24}, 0.92f, 1, {42, 56, 72});
    c.text(967, 278, tip, 15, SOFT, false);
  }
  viewDots(c, view, look.drove);
}
