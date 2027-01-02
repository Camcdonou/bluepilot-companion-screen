#include "alerts.h"

#include <cstdio>

#include "panel.h"

static const Rgb HOT{224, 22, 38}, EDGE_RED{255, 59, 71};
static const float LEAST = 1;  // seconds that one stays, however short it was

// Never more than two flashes a second: from three on they can set off a seizure.
static float pulse(float age, float times) { return 0.5f + 0.5f * cosf(age * times * 6.28318f); }
static float fits(const std::string& s, float want, float room, bool bold = true) {
  const float w = Canvas::width(s.c_str(), want, bold);
  return w > room ? floorf(want * room / w) : want;
}

// ===== which one it is =====
void Drive::hearAlert(const std::string& title, const std::string& detail, const std::string& status, const std::string& size, const std::string& event) {
  alert = {};
  laneBlocked = false;
  const auto is = [&](const char* s) { return event.rfind(s, 0) == 0; };
  if ((title.empty() && detail.empty()) || is("reverseGear") || is("silentReverseGear")) return;  // the reverse picture says that
  if ((is("preLaneChange") || event == "laneChange") && laneTo) return;  // the arrows do
  if (event == "laneChangeBlocked") {  // only said while you are trying to
    if (!laneTo && besideLeft != besideRight) { laneTo = besideLeft ? -1 : 1; laneWaits = true; }
    if (laneTo) { laneBlocked = true; return; }
  }
  Alert a;
  a.title = title.empty() ? detail : title;
  if (!title.empty()) a.detail = detail;
  const bool eyes = is("driverDistracted") || is("sleepWarning") || is("tooDistracted"), hands = is("driverUnresponsive");
  const bool prompt = status == "prompt", now = a.title.find("IMMEDIATELY") != std::string::npos;
  a.icon = is("fcw") || is("aeb") || is("stockAeb") ? Alert::BRAKE : eyes ? Alert::EYE
         : hands || is("steer") || a.title.find("TAKE CONTROL") != std::string::npos || a.title.find("Take Control") != std::string::npos ? Alert::WHEEL : Alert::SIGN;
  if (status == "critical" || now) a.level = eyes || hands ? Alert::FIRM : Alert::ALL;
  // Big only for what matters: you aren't watching, or it lets go of the truck. Others, as a turn that is too tight, come all the time.
  else if (prompt && !is("startup") && (eyes || hands || size == "full" || is("manualRestart"))) a.level = Alert::LOUD;
  else a.level = Alert::CARD;
  a.amber = prompt || a.level > Alert::CARD || eyes || hands;
  if (a.level == Alert::CARD && a.detail.empty() && eyes) a.detail = "Look at the road";
  if (const size_t at = a.title.find(" IMMEDIATELY"); at != std::string::npos) {  // the word that matters gets the room
    a.title.resize(at);
    a.detail = a.detail.empty() ? "Immediately" : "Immediately. " + a.detail;
  }
  alert = a;
}

void AlertShow::step(const Drive& d, float dt) {
  age += dt;
  Drive::Alert next = d.numbers() ? d.alert : Drive::Alert();
  if (next.level < Drive::Alert::LOUD || (d.reverse && next.level != Drive::Alert::ALL)) next = {};
  if (next.level == shown.level && next.title == shown.title) { shown = next; return; }
  if (d.numbers() && next.level < shown.level && age < LEAST) return;
  shown = next; age = 0;
}

// ===== the pictures on them =====
static void drawIcon(Canvas& c, Drive::Alert::Icon icon, float x, float y, float r, Rgb k, Rgb in) {
  if (icon == Drive::Alert::EYE) {
    std::array<float, 2> a[32];
    for (int i = 0; i < 32; i++) { const float t = i / 32.0f * 6.28318f; a[i] = {x + r * 1.15f * cosf(t), y + r * 0.62f * sinf(t) * (0.55f + 0.45f * fabsf(sinf(t)))}; }
    c.shape(a, 32, k); c.dot(x, y, r * 0.36f, in); c.dot(x + r * 0.1f, y - r * 0.1f, r * 0.1f, k);
  } else if (icon == Drive::Alert::WHEEL) {  // with two hands on it
    c.dot(x, y, r, k); c.dot(x, y, r * 0.76f, in);
    c.line(x - r * 0.8f, y, x + r * 0.8f, y, r * 0.2f, k); c.line(x, y, x, y + r * 0.8f, r * 0.2f, k); c.dot(x, y, r * 0.24f, k);
    for (int i = -1; i <= 1; i += 2) c.box(x + i * r * 0.93f - r * 0.2f, y - r * 0.36f, r * 0.4f, r * 0.66f, r * 0.19f, k, 1, r * 0.05f, in);
  } else {
    const std::array<float, 2> a[3] = {{x, y - r}, {x + r * 1.1f, y + r * 0.85f}, {x - r * 1.1f, y + r * 0.85f}};
    c.shape(a, 3, k); c.box(x - r * 0.1f, y - r * 0.38f, r * 0.2f, r * 0.66f, r * 0.08f, in); c.dot(x, y + r * 0.55f, r * 0.13f, in);
  }
}

static void demo(Canvas& c, const Drive& d, float x, float y) {  // a pretend one must never pass for real
  if (d.mode != Drive::DEMO) return;
  c.box(x, y, 92, 34, 10, BLACK, 1, 2, AMBER); c.text(x + 46, y + 17, "DEMO", 21, AMBER);
}
static void speed(Canvas& c, const Drive& d, Rgb k, Rgb unit) {  // where it always is
  char t[8]; snprintf(t, sizeof t, "%.0f", d.mph);
  c.text(532, 206, t, d.mph < 99.5f ? 104 : 72, k); c.text(532, 273, "mph", 23, unit, false);
}
static void frame(Canvas& c, float wide, Rgb k) {
  c.fill(KEYS, KEYS + (int)wide, k); c.fill(WIDE - (int)wide, WIDE, k);
  c.box(KEYS, 0, WIDE - KEYS, wide, 0, k); c.box(KEYS, TALL - wide, WIDE - KEYS, wide, 0, k);
}

// As large as the words allow, on one line or two.
static void words(Canvas& c, const std::string& s, float left, float right, Rgb k) {
  std::string one = s, two;
  float size = fits(s, 150, right - left), even = 1e9f;
  for (size_t i = s.find(' '); i != std::string::npos; i = s.find(' ', i + 1)) {
    const std::string a = s.substr(0, i), b = s.substr(i + 1);
    const float q = std::min(fits(a, 124, right - left), fits(b, 124, right - left)), off = fabsf(Canvas::width(a.c_str(), q) - Canvas::width(b.c_str(), q));
    if (q > size || (q == size && !two.empty() && off < even)) { size = q; even = off; one = a; two = b; }
  }
  if (two.empty()) { c.text(left, 160, one.c_str(), size, k, true, LEFT); return; }
  c.text(left, 160 - size * 0.53f, one.c_str(), size, k, true, LEFT); c.text(left, 160 + size * 0.53f, two.c_str(), size, k, true, LEFT);
}

void drawAlert(Canvas& c, const Drive& d, const Drive::Alert& a, float age) {
  const bool dark = d.night > 0.5f;
  if (a.level == Drive::Alert::LOUD) {
    const float v = pulse(age, 1.25f);
    const Rgb back = dark ? Rgb{14, 11, 6} : mix({226, 142, 0}, {255, 186, 36}, v), front = dark ? mix({190, 124, 10}, AMBER, v) : BLACK;
    c.fill(KEYS, WIDE, back);
    if (dark) frame(c, 8, front);
    drawIcon(c, a.icon, 532, 80, 52, front, back);
    speed(c, d, dark ? WHITE : BLACK, dark ? SOFT : BLACK);
    words(c, a.title, 640, 1450, front);
    demo(c, d, 1374, 274);
  } else if (a.level == Drive::Alert::FIRM) {  // too long without looking: a red card beside the speed
    const float v = pulse(age, 1.25f);
    Rgb back = mix({110, 14, 26}, {200, 30, 46}, v);
    if (dark) back = mix(back, BLACK, 0.25f);
    c.fill(KEYS, WIDE, {8, 10, 14});
    frame(c, 9, mix({70, 16, 22}, EDGE_RED, 0.35f + 0.65f * v));
    speed(c, d, WHITE, SOFT);
    c.box(618, 22, WIDE - 618 - 24, 276, 18, back); c.box(640, 50, 9, 220, 4.5f, WHITE);
    c.text(676, 136, a.title.c_str(), fits(a.title, 170, WIDE - 48 - 676), WHITE, true, LEFT);
    c.text(676, 232, a.detail.c_str(), fits(a.detail, 40, WIDE - 48 - 676, false), WHITE, false, LEFT);
    demo(c, d, 486, 60);
  } else if (a.level == Drive::Alert::ALL) {
    const bool on = fmodf(age * 2, 1) < 0.5f;
    const Rgb back = on ? HOT : dark ? Rgb{22, 0, 4} : WHITE, front = on ? WHITE : dark ? Rgb{255, 70, 80} : HOT;  // white would blind at night
    c.fill(0, WIDE, back);
    float left = 300, right = 1440, big = 200;
    if (a.icon == Drive::Alert::BRAKE) {
      for (int side = 0; side < 2; side++) for (int i = -1; i < 4; i++) {  // closing in on the word
        const float in = (i + fmodf(age * 1.6f, 1)) * 58, x = side ? WIDE - in : in, t = side ? -1 : 1;
        if (in >= 190) continue;
        const std::array<float, 2> q[6] = {{x, 0}, {x + t * 30, 0}, {x + t * 88, 160}, {x + t * 30, 320}, {x, 320}, {x + t * 58, 160}};
        c.shape(q, 6, front, 0.92f);
      }
      right = 1180; big = 250;
    } else drawIcon(c, a.icon, 150, 160, 104, front, back);
    const float mid = (left + right) / 2;
    c.text(mid, a.detail.empty() ? 160 : 134, a.title.c_str(), fits(a.title, big, right - left), front);
    if (!a.detail.empty()) c.text(mid, 268, a.detail.c_str(), fits(a.detail, 48, right - left), front);
    demo(c, d, a.icon == Drive::Alert::BRAKE ? 694 : 104, 8);
  }
}

// ===== changing lanes =====
void drawBlocked(Canvas& c, int side, float much, float age) {
  const float v = much * (0.5f + 0.5f * pulse(age, 1.5f));
  for (int i = 0; i < 430; i++) {
    uint32_t* p = c.column(side > 0 ? WIDE - 1 - i : KEYS + i);
    const float a = i / 430.0f;
    for (int y = 0; y < c.h; y++) {
      const float b = (y - 160) / 420.0f, r = sqrtf(a * a + b * b), k = i < 14 ? 1 : r < 1 ? std::min(1.0f, (1 - r) * (1 - r) * 1.25f) : 0;
      if (k > 0) p[y] = over(p[y], pack(EDGE_RED), (uint32_t)(256 * k * v));
    }
  }
  const float one[3] = {1, 1, 1}, w = 200, h = 225;
  c.sprite(picture(side > 0 ? "blind_right" : "blind_left"), side > 0 ? 1012 : 610, 130 - h / 2, w, h, one, WHITE, 1, much);
}

void drawLaneArrows(Canvas& c, int side, bool blocked, float age) {
  const float mid = 884, y = 44;
  c.box(mid - 70, 4, 140, 80, 16, {10, 14, 18}, 0.82f);
  for (int j = 0; j < 2; j++) {
    const float x = mid + side * (j * 40 - 46), much = blocked ? 0.5f + 0.5f * pulse(age, 1.5f) : 0.35f + 0.65f * (1 - fmodf(age * 1.3f - j * 0.35f + 2, 1));
    const std::array<float, 2> q[6] = {{x, y - 32}, {x + side * 20, y - 32}, {x + side * 52, y}, {x + side * 20, y + 32}, {x, y + 32}, {x + side * 32, y}};
    c.shape(q, 6, blocked ? EDGE_RED : ACCENT, much);
  }
}
