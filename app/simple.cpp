// The simple screen: what there is to see while sunnypilot is off. Speed, the time, the weather and the gas, with the cats on the clock.
#include <cstdio>

#include "views.h"

static const Rgb PANEL = PLAINLY, FAINT{160, 176, 165}, TRACK{50, 68, 56}, CYAN{70, 200, 255};
static const float PLAIN[3] = {1, 1, 1};
static const char* const DASH = "\u2013";

static void words(Canvas& c, float x, float y, const char* s, float size, Rgb k = WHITE, bool bold = true) { c.text(x, y, s, size, k, bold, LEFT); }
static float fitted(const char* s, float size, float room, bool bold = true) { return std::min(size, size * room / std::max(1.0f, Canvas::width(s, size, bold))); }

static void drawSpeed(Canvas& c, const Drive& d) {
  char t[8];
  c.box(8, 8, 560, 304, 34, PANEL);
  if (d.numbers()) snprintf(t, sizeof t, "%.0f", d.mph); else snprintf(t, sizeof t, "%s", DASH);
  c.text(200, 138, t, fitted(t, 190, 296), WHITE); c.text(200, 268, "mph", 30, FAINT, false);
  const float x = 446, y = 160, k = 1.55f;
  c.box(x - 56 * k, y - 72 * k, 112 * k, 144 * k, 14 * k, WHITE); c.box(x - 51 * k, y - 67 * k, 102 * k, 134 * k, 11 * k, WHITE, 1, 3 * k, BLACK);
  c.text(x, y - 44 * k, "SPEED", 19 * k, BLACK); c.text(x, y - 23 * k, "LIMIT", 19 * k, BLACK);
  if (d.limit > 0) snprintf(t, sizeof t, "%.0f", d.limit); else snprintf(t, sizeof t, "%s", DASH);
  c.text(x, y + 25 * k, t, 62 * k, BLACK);
}

std::string clockText(const Truck& t) {
  if (t.hour < 0) return DASH;
  char s[16]; snprintf(s, sizeof s, "%d:%02d", (t.hour + 11) % 12 + 1, t.minute);
  return s;
}

static void drawClock(Canvas& c, const Drive& d, float cats) {
  const int x = 703, y = 6, rail = 89;  // the top of the clock, which hides the rest of them
  c.glow(791, 78, 190, {255, 190, 110}, 0.3f);
  drawCat(c, "cat_black_big", x, y, rail, cats - 0.9f); drawCat(c, "cat_white_big", x, y, rail, cats - 0.5f);  // Kitty first here too
  c.box(576, rail, 440, 312 - rail, 34, PANEL);
  const std::string t = clockText(d.truck);
  words(c, 600, 176, t.c_str(), 112);
  if (d.truck.hour >= 0) words(c, 614 + Canvas::width(t.c_str(), 112), 204, d.truck.hour < 12 ? "am" : "pm", 32, FAINT, false);
  const char* const under = d.mode == Drive::LIVE ? d.street.c_str() : "The comma isn't answering";
  words(c, 600, 276, under, fitted(under, 25, 392, false), SOFT, false);
}

static void drawDegrees(Canvas& c, float x, const char* name, float f, bool cold) {
  char t[16];
  c.box(x, 8, 220, 148, 30, PANEL); words(c, x + 24, 38, name, 21, FAINT, false);
  if (std::isfinite(f)) snprintf(t, sizeof t, "%d\u00b0", (int)lroundf(f)); else snprintf(t, sizeof t, "%s", DASH);
  words(c, x + 24, 100, t, 70, cold && f <= 37 ? CYAN : WHITE);
}

static void drawGas(Canvas& c, float gas) {
  c.box(1024, 164, 332, 148, 30, PANEL); words(c, 1048, 194, "Gas", 21, FAINT, false);
  const char* const says = !std::isfinite(gas) ? DASH : gas < 10 ? "Fill up soon" : gas < 25 ? "Getting low" : gas < 40 ? "Under half" : gas < 60 ? "About half" : gas < 95 ? "Plenty left" : "Full";
  words(c, 1048, 238, says, 42, gas < 25 ? AMBER : WHITE);
  c.box(1048, 274, 284, 16, 8, TRACK);
  if (gas > 0) c.box(1048, 274, std::max(16.0f, 2.84f * std::min(gas, 100.0f)), 16, 8, gas < 25 ? AMBER : ACCENT);
  c.box(MORE.x, MORE.y, MORE.w, MORE.h, MORE.r, KEY); c.text(MORE.x + MORE.w / 2, MORE.y + MORE.h / 2, "More", 26, WHITE);
}

static void drawWarning(Canvas& c, const Drive& d, const History::Warning& w) {
  c.box(576, 8, 896, 304, 34, PANEL, 1, 3, AMBER);
  c.sprite(picture("truck_above"), 606, 58, 455, 204, PLAIN);  // its nose is to the right
  float psi, others;
  static const float at[4][2] = {{968, 84}, {968, 236}, {696, 84}, {696, 236}};
  if (const int low = d.truck.lowTire(psi, others); low >= 0 && w.id == 1 << low) { c.glow(at[low][0], at[low][1], 60, AMBER, 0.8f); c.dot(at[low][0], at[low][1], 13, AMBER); }
  words(c, 1090, 96, w.title.c_str(), fitted(w.title.c_str(), 46, 360), AMBER);
  words(c, 1090, 160, w.text.c_str(), fitted(w.text.c_str(), 28, 360, false), WHITE, false);
  c.box(GOT_IT.x, GOT_IT.y, GOT_IT.w, GOT_IT.h, GOT_IT.r, AMBER); c.text(GOT_IT.x + GOT_IT.w / 2, GOT_IT.y + GOT_IT.h / 2, "OK", 28, BLACK);
}

void drawSimple(Canvas& c, const Drive& d, const History& h, float cats) {
  c.fill(0, c.w, PAPER);
  drawSpeed(c, d);
  if (h.warning().id) { drawWarning(c, d, h.warning()); return; }
  drawClock(c, d, cats);
  drawDegrees(c, 1024, "Outside", d.truck.outside, true); drawDegrees(c, 1252, "Inside", d.truck.inside, false);
  drawGas(c, d.truck.gas);
}
