#include "settings.h"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

#include <utility>

static const Rgb PANEL{17, 22, 29}, FAINT{150, 162, 176}, TAB{28, 35, 44}, STAR{255, 176, 32};
static const float LEFT_ = 584, RIGHT_ = 1472, WIDTH = RIGHT_ - LEFT_;

// The first favorites, and what they were called when Tina had names of its own for them.
static const char* const WERE[7][2] = {{"car", "AicbmPrebrakeFeel"}, {"curves", "AicbmCurveFeel"}, {"gap", "AicbmGapProfile"}, {"rain", "AicbmGapRain"},
                                       {"after", "AicbmAntiSurge"}, {"stop", "AicbmAutoResume"}, {"limit", "SpeedLimitPolicy"}};

Settings::Settings() {
  all = {
      {"bright", "Brightness", {}, 10},
      {"volume", "Volume", {}, 6},
      {"when", "Day and night", {"Auto", "Always day", "Always night", "Manual"}, 0},
      {"map", "Map", {"Auto", "Dark", "Light"}, 0},
      {"sounds", "Sounds", {"All", "Warnings only", "None"}, 0},
      {"clicks", "Button clicks", {"Off", "On"}, 1},
      {"demo", "Demo drive", {"Off", "On"}, 0},
      {"updates", "Updates", {"Stable", "Dev"}, 0},
      {"flip", "Flip screen", {"Upright", "Upside down"}, 0},
      {"wake", "Startup screen", {"Off", "On"}, 1},
  };
  for (const auto& w : WERE) stars.push_back({w[1], w[1]});
  readSavedWifi();
}

const Setting& Settings::at(const char* key) const {
  for (const Setting& s : all) if (!strcmp(s.key, key)) return s;
  fprintf(stderr, "no setting called %s\n", key); abort();
}
Setting& Settings::at(const char* key) { return const_cast<Setting&>(std::as_const(*this).at(key)); }
int Settings::get(const char* key) const { return at(key).value; }

float Settings::bright(float outside, bool itself) const {
  const int when = itself ? (int)AUTO : get("when");
  if (when == MANUAL) return get("bright") / 10.0f;
  if (when == AUTO && outside < 0) return 1;  // no sensor to go by: all the lamp has
  static constexpr float LEVELS[] = {0.30f, 0.42f, 0.55f, 0.75f, 0.95f, 1.2f, 1.2f};  // night, dusk (the third) and day as asked for; the rest are best guesses
  const float at = when == DAY ? 5 : when == NIGHT ? 0 : std::min(outside, 5.0f);
  const int i = (int)at;
  return LEVELS[i] + (LEVELS[i + 1] - LEVELS[i]) * (at - i);
}
float Settings::light(float outside, bool itself) const { return 0.38f + 0.62f * bright(outside, itself); }  // any less can't be read, so that is what 0% is
float Settings::lift(float light) { return std::clamp((light - 1) / (0.62f * 0.2f), 0.0f, 1.0f); }

static int highest(const Setting& s) {
  if (!strcmp(s.key, "bright")) return 12;
  return s.options.empty() ? 10 : (int)s.options.size() - 1;
}
void Settings::open(const std::string& file) {
  path = file;
  if (FILE* f = fopen((path + ".pin").c_str(), "r")) {
    char t[16] = "";
    if (fscanf(f, "%8[0-9]", t) == 1) { pin = t; pinTyped = true; }
    fclose(f);
  }
  FILE* f = fopen(path.c_str(), "r");
  if (!f) return;
  char line[256], key[64]; int value, starred;
  while (fgets(line, sizeof line, f)) {
    if (sscanf(line, "favorites %d", &value) == 1) { stars.clear(); continue; }  // they follow, one on a line
    if (int at = 0; sscanf(line, "favorite %63s %n", key, &at) == 1) {
      std::string name = line + at;
      while (!name.empty() && name.back() == '\n') name.pop_back();
      stars.push_back({key, name.empty() ? key : name});
      continue;
    }
    if (sscanf(line, "preset %d", &value) == 1) { if (value >= -2 && value < 4) preset = value; continue; }
    if (sscanf(line, "tank %d", &value) == 1) { if (value == 0 || (value >= 80 && value <= 360)) tankTenths = value; continue; }
    if (strncmp(line, "name ", 5) == 0) {
      std::string n = line + 5;
      while (!n.empty() && (n.back() == '\n' || n.back() == '\r')) n.pop_back();
      if (!n.empty()) deviceName = n.substr(0, 20);
      continue;
    }
    if (sscanf(line, "%63s %d %d", key, &value, &starred) != 3) continue;
    for (Setting& s : all) if (!strcmp(s.key, key) && value >= 0 && value <= highest(s)) s.value = value;
    if (!starred) for (const auto& w : WERE) if (!strcmp(w[0], key)) std::erase_if(stars, [&](const Star& s) { return s.key == w[1]; });
  }
  fclose(f);
  readSavedWifi();
}
void Settings::keepPin(bool keep) const {
  if (path.empty()) return;
  const std::string file = path + ".pin", next = file + ".new";
  if (!keep || pin.empty()) { remove(file.c_str()); return; }
  const mode_t was = umask(077);  // for the app's eyes only
  FILE* f = fopen(next.c_str(), "w");
  umask(was);
  if (!f) return;
  const bool ok = fprintf(f, "%s\n", pin.c_str()) > 0 && !fflush(f) && !fsync(fileno(f));
  if (!fclose(f) && ok) rename(next.c_str(), file.c_str());
}
void Settings::save() const {  // beside it first: the power can go at any moment
  if (path.empty()) return;
  const std::string next = path + ".new";
  FILE* f = fopen(next.c_str(), "w");
  if (!f) return;
  for (const Setting& s : all) fprintf(f, "%s %d 0\n", s.key, s.value);
  fprintf(f, "preset %d 0\n", preset);
  fprintf(f, "tank %d\n", tankTenths);
  fprintf(f, "name %s\n", deviceName.c_str());
  fprintf(f, "favorites %d 0\n", (int)stars.size());
  for (const Star& s : stars) fprintf(f, "favorite %s %s\n", s.key.c_str(), s.name.c_str());
  const bool ok = !fflush(f) && !fsync(fileno(f));
  if (!fclose(f) && ok) rename(next.c_str(), path.c_str());
}

// ===== drawing =====
void star(Canvas& c, float x, float y, float size, bool full, Rgb under) {
  for (int i = 0; i < 5; i++) {
    const auto at = [&](int k, float r, float& px, float& py) { px = x + size * r * sinf(k * (float)M_PI / 5); py = y - size * r * cosf(k * (float)M_PI / 5); };
    float q[4][2]; at(i * 2 - 1, 0.46f, q[0][0], q[0][1]); at(i * 2, 1, q[1][0], q[1][1]); at(i * 2 + 1, 0.46f, q[2][0], q[2][1]); q[3][0] = x; q[3][1] = y;
    c.quad(q, full ? STAR : Rgb{92, 104, 120});
  }
  if (!full) for (int i = 0; i < 5; i++) {
    const auto at = [&](int k, float r, float& px, float& py) { px = x + (size - 2.2f) * r * sinf(k * (float)M_PI / 5); py = y - (size - 2.2f) * r * cosf(k * (float)M_PI / 5); };
    float q[4][2]; at(i * 2 - 1, 0.46f, q[0][0], q[0][1]); at(i * 2, 1, q[1][0], q[1][1]); at(i * 2 + 1, 0.46f, q[2][0], q[2][1]); q[3][0] = x; q[3][1] = y;
    c.quad(q, under);
  }
}

void numbersColumn(Canvas& c, const Drive& d) {
  char t[12];
  c.box(464, 8, 112, 288, 14, {20, 25, 32});
  if (d.numbers()) snprintf(t, sizeof t, "%.0f", d.mph); else snprintf(t, sizeof t, "\u2013");
  c.text(520, 52, t, 66, WHITE); c.text(520, 91, "mph", 18, FAINT, false);
  c.box(483, 108, 73.6f, 92, 8, WHITE); c.box(486, 111, 67.6f, 86, 5.5f, WHITE, 1, 2, BLACK);
  c.text(519.8f, 125.5f, "SPEED", 12.4f, BLACK); c.text(519.8f, 139.3f, "LIMIT", 12.4f, BLACK);
  if (d.limit > 0) snprintf(t, sizeof t, "%.0f", d.limit); else snprintf(t, sizeof t, "\u2013");
  c.text(519.8f, 170.6f, t, 48, BLACK);
  if (!d.cruising()) snprintf(t, sizeof t, "\u2013"); else snprintf(t, sizeof t, "%.0f", d.target);
  c.text(520, 232, t, 52, d.why != Drive::STEADY ? AMBER : d.automatic ? TEAL : WHITE);
  c.text(520, 266, "A-ICBM", 17, WHITE); c.text(520, 284, !d.numbers() ? "no comma" : d.off ? "is off" : d.paused ? "paused" : !d.engaged ? "cruise off" : "target", 14, d.paused || d.off ? RED : FAINT, false);
  if (d.mode == Drive::DEMO) c.text(520, 308, "DEMO", 15, AMBER);
}

static const char* const BESIDE[3] = {"map", "sounds", "clicks"};
static Box besideBox(int k) { return {LEFT_ + 448 + k * 149.4f, 188, 141.2f, 118, 12}; }
static int besideAt(float x) { return std::clamp((int)((x - LEFT_ - 444) / 149.4f), 0, 2); }
void dots(Canvas& c, float mid, float y, int n, int on) {
  for (int k = 0; k < n; k++) c.dot(mid + (k - (n - 1) / 2.0f) * 16, y, k == on ? 4.5f : 3.5f, k == on ? TEAL : Rgb{86, 100, 118});
}
void Settings::tile(Canvas& c, const Box& b, const char* name, const char* value, Rgb colour, bool plain, int choices, int on) const {
  const float mid = b.x + b.w / 2;
  if (plain) c.box(b.x, b.y, b.w, b.h, b.r, PANEL, 1, 2, {50, 62, 76}); else c.box(b.x, b.y, b.w, b.h, b.r, KEY);
  c.text(mid, b.y + 29, name, 17, SOFT, false);
  fit(c, mid, b.y + 69, value, 26, b.w - 14, colour, true, MIDDLE, 0.6f);
  dots(c, mid, b.y + 99, choices, on);  // a tap goes to the next one
}

static Rgb valueColour(const char* v) {
  return !strcmp(v, "Off") || !strcmp(v, "None") ? Rgb{160, 172, 184} : !strcmp(v, "On") || !strcmp(v, "All") ? GREEN : WHITE;
}
static const char* shown(const Setting& s) { return s.options[(size_t)s.value]; }

static int quarter(float x, float y) { return (y < 184 ? 0 : 4) + std::min(3, (int)((x - LEFT_) / 224)); }  // of the Screen page
static int whenAt(float x) { return std::clamp((int)((x - LEFT_ - 6) / 143.3f), 0, 2); }
static Box whenBox(int k) { return {LEFT_ + 8 + k * 142.7f, 230, 138.7f, 68, 10}; }

static void meter(Canvas& c, float x, const char* name, float v, Rgb from, Rgb to, int bars = 10) {
  const float y = 62, h = 122, w = 440;
  c.box(x, y, w, h, 12, PANEL);
  for (int k = 0; k < 2; k++) {
    const float a = k ? x + w - 84 : x + 8, mid = a + 38, m = y + h / 2;
    c.box(a, y + 8, 76, h - 16, 10, KEY); c.box(mid - 19, m - 4, 38, 8, 3, WHITE);
    if (k) c.box(mid - 4, m - 19, 8, 38, 3, WHITE);
  }
  const float a = x + 96, b = x + w - 92, st = (b - a) / bars;
  char t[8]; snprintf(t, sizeof t, "%d%%", (int)lroundf(v * 10));
  c.text(a, y + 26, name, 21, WHITE, true, LEFT); c.text(b - 4, y + 26, t, 23, WHITE, true, RIGHT);
  for (int i = 0; i < bars; i++) { const float hh = 12 + i * 45.0f / (bars - 1); c.box(a + i * st, y + h - 12 - hh, st - 4, hh, 3, mix({30, 36, 44}, i < 10 ? mix(from, to, (i + 3) / 12.0f) : Rgb{255, 250, 235}, std::clamp(v - i, 0.0f, 1.0f))); }
}

static void clockText(char (&t)[40], float at) { snprintf(t, sizeof t, "%d:%02d:%02d", (int)at / 3600, (int)at / 60 % 60, (int)at % 60); }

static Box partBox(int k) { return {LEFT_ + k * 224, 62, 216, 38, 9}; }  // of Debug
static int partAt(float x) { return std::clamp((int)((x - LEFT_) / 224), 0, 3); }

static const char* signalWord(int dbm) { return dbm >= -60 ? "Strong" : dbm >= -70 ? "Good" : dbm >= -80 ? "Weak" : "Very weak"; }

void Settings::drawPi(Canvas& c, const Health& hp) const {
  char t[40], b[40];
  const auto card = [&](int k, const char* name, const char* big, const char* small, Rgb colour) {
    const float x = LEFT_ + k * 224;
    c.box(x, 108, 216, 132, 12, PANEL);
    c.text(x + 14, 126, name, 17, SOFT, false, LEFT); c.text(x + 14, 156, big, 34, colour, true, LEFT); c.text(x + 14, 184, small, 15, FAINT, false, LEFT);
    return x + 14;
  };
  static const float ALONG = 188, LOW = 230, TALL_ = 32;
  const auto past = [&](float x, const std::vector<float>& v, float lo, float hi, auto colour) {  // the last minute, now at the right
    const float each = ALONG / Pi::KEEPS;
    c.box(x, LOW - 1, ALONG, 1, 0, TAB);
    for (size_t i = 0; i < v.size(); i++) { const float tall = std::max(1.5f, TALL_ * std::clamp((v[i] - lo) / (hi - lo), 0.0f, 1.0f)); c.box(x + (Pi::KEEPS - (float)v.size() + (float)i) * each, LOW - tall, each - 0.6f, tall, 0, colour(v[i])); }
  };
  const auto bar = [&](float x, float part) { c.box(x, 210, ALONG, 14, 7, TAB); if (part >= 0) c.box(x, 210, std::max(14.0f, ALONG * std::min(1.0f, part)), 14, 7, part > 0.9f ? RED : part > 0.75f ? AMBER : TEAL); };
  const auto load = [](float v) { return v > 90 ? RED : v > 70 ? AMBER : TEAL; };
  const auto heat = [](float v) { return v > 80 ? RED : v > 70 ? AMBER : GREEN; };  // it slows itself down from 80

  if (hp.busy < 0) snprintf(t, sizeof t, "\u2013"); else snprintf(t, sizeof t, "%d%%", hp.busy);
  if (!hp.mhz) snprintf(b, sizeof b, "\u2013"); else snprintf(b, sizeof b, hp.slowed() ? "Slowed to %.1f GHz" : "%.1f GHz, 4 cores", hp.mhz / 1000.0f);
  float x = card(0, "Processor", t, b, hp.slowed() ? AMBER : WHITE);
  for (int i = 0; i < 4; i++) {
    const float at = x + 124 + i * 17;
    c.box(at, 120, 12, 50, 3, TAB);
    if (hp.cores[i] >= 0) { const float tall = std::max(3.0f, hp.cores[i] * 0.5f); c.box(at, 170 - tall, 12, tall, std::min(3.0f, tall / 2), load((float)hp.cores[i])); }
  }
  past(x, hp.busyWas, 0, 100, load);

  if (hp.hot <= 0) { snprintf(t, sizeof t, "\u2013"); b[0] = 0; } else { snprintf(t, sizeof t, "%.0f\u00b0C", hp.hot); snprintf(b, sizeof b, hp.hot > 80 ? "Too hot: it slows down" : hp.hot > 70 ? "Hot, slows down at 80\u00b0C" : "Fine, slows down at 80\u00b0C"); }
  past(card(1, "Temperature", t, b, hp.hot > 70 ? heat(hp.hot) : WHITE), hp.hotWas, 25, 85, heat);

  if (hp.memoryUsed < 0) { snprintf(t, sizeof t, "\u2013"); b[0] = 0; } else { snprintf(t, sizeof t, "%d MB", hp.memoryUsed); snprintf(b, sizeof b, "of %.1f GB, %.0f%% used", hp.memoryAll / 1024.0f, hp.memoryUsed * 100.0f / (float)hp.memoryAll); }
  bar(card(2, "Memory", t, b, WHITE), hp.memoryUsed < 0 ? -1 : (float)hp.memoryUsed / (float)hp.memoryAll);

  if (hp.filesUsed < 0) { snprintf(t, sizeof t, "\u2013"); b[0] = 0; } else { snprintf(t, sizeof t, hp.filesUsed < 10 ? "%.1f MB" : "%.0f MB", hp.filesUsed); snprintf(b, sizeof b, "of %.0f MB, on a %.0f GB card", hp.filesAll, hp.card); }
  bar(card(3, "Storage", t, b, WHITE), hp.filesUsed < 0 ? -1 : hp.filesUsed / hp.filesAll);

  const auto fact = [&](int k, const char* name, const char* says, Rgb colour) {
    const float w = (WIDTH - 5 * 8) / 6, at = LEFT_ + k * (w + 8);
    c.box(at, 248, w, 62, 12, PANEL); c.text(at + w / 2, 266, name, 15, FAINT, false); fit(c, at + w / 2, 290, says, 19, w - 12, colour, true, MIDDLE, 0.6f);
  };
  fact(0, "Power", hp.power < 0 ? "\u2013" : hp.lowNow() ? "Too low" : hp.lowBefore() ? "Dipped earlier" : "Good", hp.power < 0 ? FAINT : hp.lowNow() ? RED : hp.lowBefore() ? AMBER : GREEN);
  snprintf(t, sizeof t, "%d h %02d m", hp.minutes / 60, hp.minutes % 60); fact(1, "On for", t, WHITE);
  snprintf(t, sizeof t, "%.0f a second", hp.fps); fact(2, "Pictures", t, WHITE);
  if (hp.wifi == "hotspot") fact(3, "Wi-Fi", "Hotspot", WHITE);
  else fact(3, "Wi-Fi signal", hp.signal ? signalWord(hp.signal) : "\u2013", !hp.signal ? FAINT : hp.signal >= -70 ? GREEN : AMBER);
  fact(4, "Address", hp.address.empty() ? "\u2013" : hp.address.c_str(), WHITE);
  fact(5, "Version", hp.version.c_str(), WHITE);
}

void Settings::debug(Canvas& c, const Drive& d, const History& h, const Health& hp) const {
  static const char* const names[4] = {"The Pi", "Connection", "What happened", "Button presses"};
  for (int i = 0; i < 4; i++) { const Box p = partBox(i); c.box(p.x, p.y, p.w, p.h, p.r, i == panel ? TEAL : TAB); c.text(p.x + p.w / 2, p.y + 19, names[i], 18, i == panel ? BLACK : SOFT); }
  if (panel == 0) { drawPi(c, hp); return; }
  char t[40], b[32];
  if (panel >= 2) {
    const std::deque<History::Line>& all = panel == 2 ? h.lines : h.presses;
    c.box(LEFT_, 108, WIDTH, 202, 12, PANEL);
    if (all.empty()) c.text(LEFT_ + 14, 129, panel == 2 ? "Nothing yet" : "No presses yet", 18, FAINT, false, LEFT);
    for (size_t i = 0; i < std::min<size_t>(12, all.size()); i++) {
      const float x = LEFT_ + 14 + i / 6 * 444, y = 128 + i % 6 * 32.5f;
      clockText(t, all[i].at); c.text(x, y, t, 16, FAINT, false, LEFT);
      if (panel == 2) { c.text(x + 76, y, all[i].text.c_str(), 18, all[i].colour, false, LEFT); continue; }
      std::string s = all[i].text; float at = 76;
      for (size_t p; !s.empty(); at += 118) { p = s.find('|'); c.text(x + at, y, s.substr(0, p).c_str(), 17, WHITE, at < 80, LEFT); s = p == std::string::npos ? "" : s.substr(p + 1); }
    }
    return;
  }
  const float w = (WIDTH - 5 * 22) / 6;
  char hot[16]; if (hp.lowNow()) snprintf(hot, sizeof hot, "Low power"); else if (hp.hot <= 0) snprintf(hot, sizeof hot, "\u2013"); else snprintf(hot, sizeof hot, "%.0f\u00b0C", hp.hot);
  const std::string net = (hp.wifi == "home" ? "Home: " : hp.wifi == "hotspot" ? "Hotspot: " : "") + hp.wifiSays;
  const bool demo = d.mode == Drive::DEMO, live = d.mode == Drive::LIVE;
  const bool bleConn = hp.comma.rfind("BLE", 0) == 0, rfConn = hp.comma.rfind("RFCOMM", 0) == 0;
  const char* none = demo ? "Demo" : "\u2013";
  const std::string btText = hp.bt == "paired" ? ("Paired: " + hp.btSays) : hp.bt == "ready" ? "Ready" : hp.btSays;
  const struct { const char *name, *says; Rgb c; } link[6] = {
      {"Truck", live ? "Talking" : none, live ? GREEN : FAINT},
      {"Adapter", live && !d.nativeOnly ? "Plugged in" : live && d.nativeOnly ? "BLE native" : d.answers && !demo ? "Check it" : none, live ? (d.nativeOnly ? TEAL : GREEN) : d.answers && !demo ? RED : FAINT},
      {"A-ICBM", live && d.nativeOnly ? "Add-on off" : live ? (d.off ? "Turned off" : d.paused ? "Paused" : "Running") : d.answers && !demo ? "Not running" : none, live && d.nativeOnly ? FAINT : live ? (d.off || d.paused ? AMBER : GREEN) : d.answers && !demo ? RED : FAINT},
      {"Comma", demo ? "Demo" : d.answers || bleConn || rfConn ? hp.comma.c_str() : "Not found", demo ? FAINT : (d.answers || bleConn || rfConn) ? GREEN : AMBER},
      {hp.bt == "paired" ? "Bluetooth" : "Wi-Fi", hp.bt == "paired" ? btText.c_str() : net.c_str(), hp.bt == "paired" ? GREEN : hp.wifi == "off" ? RED : hp.wifiSays == "Ready" || hp.wifiSays == "Connected" ? GREEN : AMBER},
      {deviceName.c_str(), hot, hp.hot > 80 || hp.lowNow() ? RED : hp.hot > 70 ? AMBER : GREEN}};
  for (int i = 0; i < 6; i++) {
    const float x = LEFT_ + i * (w + 22);
    c.box(x, 108, w, 70, 11, PANEL); c.dot(x + 18, 129, 5, link[i].c);
    c.text(x + 31, 129, link[i].name, 18, WHITE, true, LEFT); c.text(x + 13, 157, link[i].says, strlen(link[i].says) > 14 ? 13 : 16, {200, 210, 220}, false, LEFT);
    if (i < 5) c.text(x + w + 11, 143, "\u203a", 26, FAINT);
  }
  c.box(LEFT_, 186, WIDTH, 124, 12, PANEL);
  const auto say = [&](int i, const char* name, const char* v, Rgb k = WHITE) {
    const float x = LEFT_ + 14 + i / 4 * 296, y = 203 + i % 4 * 30;
    c.text(x, y, name, 17, FAINT, false, LEFT); c.text(x + 264, y, v, 17, k, true, RIGHT);
  };
  const auto num = [&](int i, const char* name, const char* f, auto... v) { snprintf(b, sizeof b, f, v...); say(i, name, b); };
  say(0, "Device address", hp.address.empty() ? "\u2013" : hp.address.c_str());
  say(1, "Comma's address", hp.comma.empty() ? "\u2013" : hp.comma.c_str());
  if (hp.signal) num(2, "Wi-Fi signal", "%s, %d dBm", signalWord(hp.signal), hp.signal); else say(2, "Wi-Fi signal", "\u2013");
  static const char* const pins[] = {"Not entered", "Saved", "Correct", "Wrong", "Try in a minute", "Off on comma"};
  if (bleConn) say(3, "Control PIN", "Bonded (BLE)", GREEN);
  else say(3, "Control PIN", pins[hp.pin], hp.pin == Link::RIGHT ? GREEN : hp.pin == Link::WRONG ? RED : WHITE);
  num(4, "Driven", "%.1f miles", h.miles); num(5, "Curves slowed for", "%d", h.curves); num(6, "Cars slowed for", "%d", h.cars); num(7, "Night", "%.0f%%", d.night * 100);
  num(8, "Pictures", "%.0f a second", hp.fps); num(9, "Drawing one takes", "%.1f ms", hp.drawMs);
  if (hp.touchX < 0) say(10, "Last touch", "\u2013"); else num(10, "Last touch", "%d across, %d down", hp.touchX, hp.touchY);
  say(11, "Version", hp.version.c_str());
}

static const int TAB_OF[Settings::PAGES] = {0, 1, 2, 3, 4, 4};
int Settings::tabOf(int page) { return TAB_OF[page]; }
int Settings::tabPage(int tab) { return tab; }
int Settings::tabAt(float x, float y) { return y < 58 && x >= LEFT_ - 4 ? std::min(4, (int)((x - LEFT_ + 4) / 179.2f)) : -1; }

void Settings::drawTabs(Canvas& c, float lit, float page) {
  static const char* const tabs[5] = {"Favorites", "A-ICBM", "Comma", "Screen", "Setup"};
  for (int i = 0; i < 5; i++) {
    c.box(LEFT_ + i * 179.2f, 8, 171.2f, 46, 11, TAB);
  }
  c.box(LEFT_ + lit * 179.2f, 8, 171.2f, 46, 11, TEAL);
  for (int i = 0; i < 5; i++) {
    const float x = LEFT_ + i * 179.2f, on = std::max(0.0f, 1 - fabsf(i - lit)), two = i == 4 ? on : 0;
    c.text(x + 85.6f, 31 - 4 * two, tabs[i], 22, on > 0.5f ? BLACK : SOFT);
    if (two > 0.02f) for (int k = 0; k < 2; k++) { const bool here = k == (int)lroundf(page) - tabPage(i); c.dot(x + 85.6f + (k * 2 - 1) * 7, 46, here ? 4 : 3, here ? BLACK : Rgb{20, 130, 118}, two); }
  }
}

void Settings::draw(Canvas& c, int page, const Drive& d, const History& h, const Health& hp) {
  c.fill(454, c.w, PAPER);
  where = d.mode == Drive::DEMO ? DEMO : where == DEMO ? AWAY : where;
  syncUpdate(hp, d);
  syncWifi(hp);
  syncBt(hp);
  numbersColumn(c, d);
  drawTabs(c, (float)TAB_OF[page], (float)page);
  if (page <= 2) {
    drawComma(c, page);
  } else if (page == 3) {
    level = bright(d.outside);
    meter(c, LEFT_, "Brightness", level * 10, {150, 86, 10}, {255, 208, 96}, 12); meter(c, LEFT_ + 448, "Volume", get("volume"), {15, 106, 96}, {64, 240, 216});
    const Setting& w = at("when");
    c.box(LEFT_, 188, 440, 118, 12, PANEL);
    c.text(LEFT_ + 14, 210, w.name, 20, SOFT, false, LEFT);
    if (w.value == MANUAL) c.text(LEFT_ + 426, 210, "Manual", 20, TEAL, true, RIGHT);  // plus or minus did that; any of these ends it
    for (int k = 0; k < 3; k++) {
      const Box b = whenBox(k);
      c.box(b.x, b.y, b.w, b.h, b.r, w.value == k ? TEAL : KEY);
      c.text(b.x + b.w / 2, b.y + b.h / 2 + 1, w.options[k], 20, w.value == k ? Rgb{0, 0, 0} : WHITE);
    }
    for (int i = 0; i < 3; i++) { const Setting& s = at(BESIDE[i]); tile(c, besideBox(i), s.name, shown(s), valueColour(shown(s)), false, (int)s.options.size(), s.value); }
  } else if (page == 4) {
    const std::string wifiLabel = hp.wifi == "home" ? (!hp.wifiSsid.empty() ? hp.wifiSsid : "Home") : hp.wifi == "hotspot" ? "Hotspot" : "Off";
    tile(c, cellBox(0), "Wi-Fi", wifiLabel.c_str(), hp.wifi == "off" ? RED : TEAL, false, 2, hp.wifi == "home" ? 1 : 0);
    const std::string btLabel = hp.bt == "paired" ? hp.btSays : hp.bt == "ready" ? "Ready" : hp.btSays;
    const Rgb btColor = hp.bt == "paired" ? GREEN : hp.bt == "ready" ? TEAL : FAINT;
    tile(c, cellBox(1), "Bluetooth", btLabel.c_str(), btColor);
    updateTile(c);
    tile(c, cellBox(3), "Device", deviceName.c_str(), WHITE);
    static const struct { const char* says; Rgb colour; } pins[] = {{"Tap to enter", WHITE}, {"Saved", WHITE}, {"Correct", GREEN}, {"Wrong", RED}, {"Try in a minute", AMBER}, {"Off on comma", FAINT}};
    tile(c, cellBox(4), "Control PIN", pins[hp.pin].says, pins[hp.pin].colour);
    const bool heard = d.answers && !hp.comma.empty();
    const bool bleParked = !d.answers && hp.comma.rfind("BLE", 0) == 0;
    truck = d.mode == Drive::DEMO ? "The demo is playing: turn it off to see the vehicle" : d.mode == Drive::LIVE ? "The comma is sending live vehicle data"
          : bleParked ? "Connected to BluePilot over Bluetooth (ignition off)"
          : heard ? "A-ICBM isn't running: is the vehicle on, and its USB adapter in?" : hp.wifi == "home" ? "No comma here: pair over Bluetooth or switch Wi-Fi to Hotspot" : "Waiting for the comma to connect";
    if (d.mode == Drive::DEMO) tile(c, cellBox(5), "Comma link", "Demo", AMBER);
    else if (d.mode == Drive::LIVE) tile(c, cellBox(5), "Comma link", "Connected", GREEN);
    else if (bleParked) tile(c, cellBox(5), "Comma link", "Parked", TEAL);
    else tile(c, cellBox(5), "Comma link", heard ? "Comma only" : "No comma", heard ? AMBER : FAINT);

    tile(c, cellBox(6), at("flip").name, shown(at("flip")), WHITE, false, 2, get("flip"));
    tile(c, cellBox(7), at("demo").name, shown(at("demo")), get("demo") ? AMBER : WHITE, false, 2, get("demo"));
    tile(c, cellBox(8), "Debug", hp.lowNow() ? "Low power" : hp.wifi == "off" ? "No Wi-Fi" : hp.hot > 80 ? "Too hot" : "All good", hp.lowNow() || hp.wifi == "off" || hp.hot > 80 ? RED : GREEN);
    tile(c, cellBox(9), "Restart", deviceName.c_str(), WHITE);
  } else debug(c, d, h, hp);
  if (asking()) ask(c);
}

// ===== are you sure =====
static const float ASK_X = 644, ASK_Y = 30, ASK_W = 768, ASK_H = 260, YES_Y = ASK_Y + 158, YES_W = 360;  // two wide buttons
// The number pad: 1 to 5 and back, 6 to 0 and save, and cancel at the top.
static Box padKey(int k) { return k == 12 ? Box{1324, 14, 140, 70, 12} : Box{592 + k % 6 * 146.0f, 94 + k / 6 * 110.0f, 138, 102, 14}; }
static int padAt(float x, float y) {
  for (int k = 0; k < 13; k++) if (const Box b = padKey(k); x >= b.x - 4 && x <= b.x + b.w + 4 && y >= b.y - 4 && y <= b.y + b.h + 4) return k;
  return -1;
}
void Settings::pad(Canvas& c) const {
  c.box(LEFT_, 4, WIDTH, 312, 18, {24, 30, 38});
  c.text(604, 34, "The comma's PIN", 24, WHITE, true, LEFT);
  c.text(604, 66, "4 to 8 numbers", 18, SOFT, false, LEFT);
  for (int i = 0; i < std::max(4, (int)typed.size()); i++) {
    const float x = 880 + i * 50.0f;
    if (i + 1 == (int)typed.size()) { const char last[2] = {typed.back(), 0}; c.text(x, 50, last, 40, WHITE); }
    else if (i < (int)typed.size()) c.box(x - 9, 41, 18, 18, 9, WHITE);
    else c.box(x - 14, 64, 28, 4, 2, {92, 106, 124});
  }
  static const char* const names[13] = {"1", "2", "3", "4", "5", "Back", "6", "7", "8", "9", "0", "Save", "Cancel"};
  const bool enough = typed.size() >= 4;
  for (int k = 0; k < 13; k++) {
    const Box b = padKey(k);
    const bool save = k == 11;
    c.box(b.x, b.y, b.w, b.h, b.r, save && enough ? TEAL : KEY);
    c.text(b.x + b.w / 2, b.y + b.h / 2, names[k], names[k][1] ? 25 : 42, save ? (enough ? BLACK : FAINT) : WHITE);
  }
}

void Settings::ask(Canvas& c) const {
  if (question == PIN) { pad(c); return; }
  if (question == KEYBOARD) { drawKeyboard(c); return; }
  if (question == PICK) { drawPick(c); return; }
  if (question == UPDATES) { drawUpdates(c); return; }
  if (question == CONFIRM_UPDATE) { drawUpdateConfirm(c); return; }
  if (question == WIFI) { drawWifiHub(c); return; }
  if (question == BLUETOOTH) { drawBtHub(c); return; }
  if (question == BT_CODE) { drawBtCode(c); return; }
  if (question == DEVICE) { drawDeviceHub(c); return; }
  const std::string restartTitle = "Restart " + deviceName + "?";
  const struct { const char *title, *one, *two, *yes; Rgb colour; } say[4] = {
      {}, {"Switch to Hotspot?", "The comma can join this hotspot for a drive.", "Leaves your home Wi-Fi, so updates have to wait.", "Hotspot", TEAL},
      {"Switch to Home?", "Joins your home Wi-Fi, for updates.", "The comma can't join until you switch back.", "Home", TEAL},
      {restartTitle.c_str(), "It's back in about 11 seconds,", "and reconnects automatically.", "Restart", AMBER}};
  const auto& s = say[question];
  for (int x = 454; x < c.w; x++) { uint32_t* p = c.column(x); for (int y = 0; y < c.h; y++) p[y] = over(p[y], 0, 178); }
  c.box(ASK_X, ASK_Y, ASK_W, ASK_H, 18, {24, 30, 38}, 1, 2, {92, 106, 124});
  const float mid = ASK_X + ASK_W / 2;
  c.text(mid, ASK_Y + 40, s.title, 31, WHITE);
  c.text(mid, ASK_Y + 86, s.one, 21, SOFT, false); c.text(mid, ASK_Y + 116, s.two, 21, SOFT, false);
  c.box(ASK_X + 16, YES_Y, YES_W, 86, 14, KEY); c.text(ASK_X + 16 + YES_W / 2, YES_Y + 43, "Cancel", 27, WHITE);
  c.box(ASK_X + ASK_W - 16 - YES_W, YES_Y, YES_W, 86, 14, s.colour); c.text(ASK_X + ASK_W - 16 - YES_W / 2, YES_Y + 43, s.yes, 27, BLACK);
}

// ===== taps =====
bool Settings::buttonAt(int page, float x, float y, Box& b) const {
  if (question == PIN) { const int k = padAt(x, y); if (k >= 0) b = padKey(k); return k >= 0 && (k != 11 || typed.size() >= 4); }
  if (question == KEYBOARD) return keyboardButton(x, y, b);
  if (question == PICK) return pickAt(x, y, b) != -2;
  if (question == UPDATES) return updateButton(x, y, b);
  if (question == CONFIRM_UPDATE) return updateConfirmButton(x, y, b);
  if (question == WIFI) return wifiHubButton(x, y, b);
  if (question == BLUETOOTH) return btHubButton(x, y, b);
  if (question == BT_CODE) return btCodeButton(x, y, b);
  if (question == DEVICE) return deviceHubButton(x, y, b);
  if (asking()) {
    if (y < YES_Y || y > YES_Y + 86) return false;
    const float no = ASK_X + 16, yes = ASK_X + ASK_W - 16 - YES_W;
    if (x >= no && x <= no + YES_W) b = {no, YES_Y, YES_W, 86, 14}; else if (x >= yes && x <= yes + YES_W) b = {yes, YES_Y, YES_W, 86, 14}; else return false;
    return true;
  }
  if (const int t = tabAt(x, y); t >= 0) { b = {LEFT_ + t * 179.2f, 8, 171.2f, 46, 11}; return true; }
  if (x < LEFT_ || x > RIGHT_ || y < 60) return false;
  if (page <= 2) return commaButton(page, x, y, b);
  if (page == 4) { const int k = cellAt(x, y); b = cellBox(k); return k >= 0 && k < 10; }
  const int cell = quarter(x, y);
  if (page == 3 && cell > 3 && cell < 6) {
    b = whenBox(whenAt(x));
    return y >= b.y - 8 && y < 306;
  }
  if (page == 3 && cell < 4) {
    const float left = x >= LEFT_ + 444 ? LEFT_ + 448 : LEFT_, a = x - left;
    b = {a < 92 ? left + 8 : left + 356, 70, 76, 106, 10};
    return a < 92 || a > 352;
  }
  if (page == 5) { b = partBox(partAt(x)); return y < 104; }
  b = besideBox(besideAt(x));
  return true;
}

bool Settings::tap(int page, float x, float y, int& go) {
  note = nullptr;
  if (question == PIN) {
    const int k = padAt(x, y);
    if (k == 12) forget();
    else if (k == 5) { if (!typed.empty()) typed.pop_back(); }
    else if (k == 11) {
      if (typed.size() < 4) { note = "It needs at least 4 numbers"; return true; }
      pin = typed; pinTyped = true; keepPin(true); forget();
    } else if (k >= 0 && typed.size() < 8) typed += (char)(k < 5 ? '1' + k : k == 10 ? '0' : '0' + k);
    return true;
  }
  if (question == KEYBOARD) { tapKeyboard(x, y); return true; }
  if (question == PICK) { tapPick(x, y); return true; }
  if (question == UPDATES) { tapUpdates(x, y); return true; }
  if (question == CONFIRM_UPDATE) { tapUpdateConfirm(x, y); return true; }
  if (question == WIFI) { tapWifiHub(x, y); return true; }
  if (question == BLUETOOTH) { tapBtHub(x, y); return true; }
  if (question == BT_CODE) { tapBtCode(x, y); return true; }
  if (question == DEVICE) { tapDeviceHub(x, y); return true; }
  if (asking()) {
    const Question q = question;
    const bool yes = y >= YES_Y - 4 && y <= YES_Y + 90 && x >= ASK_X + ASK_W - 20 - YES_W && x <= ASK_X + ASK_W;
    const bool no = x < ASK_X || x > ASK_X + ASK_W || (y >= YES_Y - 4 && x <= ASK_X + 20 + YES_W);
    if (yes) { if (q == RESTART) restartAsked = true; else wifiAsked = q == TO_HOME; }
    if (yes || no) question = NOTHING;  // a tap on the words does nothing
    return true;
  }
  const auto next = [&](Setting& s) { s.value = (s.value + 1) % (int)s.options.size(); };
  const int cell = x < LEFT_ || y < 60 ? -1 : page == 4 ? cellAt(x, y) : quarter(x, y);
  bool changed = false;
  if (cell < 0) return false;
  if (page <= 2) tapComma(page, x, y);
  else if (page == 3) {
    if (cell < 4) {
      const bool loud = x >= LEFT_ + 444; Setting& s = at(loud ? "volume" : "bright");
      const float a = x - (loud ? LEFT_ + 448 : LEFT_);
      if (!loud) {  // from where it is now, and only by plus and minus
        const int to = a < 92 ? std::max(0, (int)ceilf(level * 10 - 0.05f) - 1) : a > 352 ? std::min(12, (int)floorf(level * 10 + 0.05f) + 1) : -1;
        if (to < 0 || fabsf(to - level * 10) < 0.05f) return true;
        s.value = to; at("when").value = MANUAL; level = to / 10.0f;
      } else s.value = a < 92 ? std::max(0, s.value - 1) : a > 352 ? std::min(10, s.value + 1) : std::clamp((int)((a - 96) / 25.2f) + 1, 1, 10);
      if (loud) note = "There's no speaker yet";
    } else if (cell < 6) {
      if (y < whenBox(0).y - 8) return true;
      at("when").value = whenAt(x);
    } else { const int k = besideAt(x); next(at(BESIDE[k])); if (k) note = "There's no speaker yet"; }
    changed = true;
  } else if (page == 4) {
    if (cell == 0) {
      readSavedWifi(); wifiSub = 0; wifiPage = 0; question = WIFI;
      if (atHome && wifiScan.empty() && wifiScanState != "scanning") { wifiScanAsked = true; wifiScanState = "scanning"; }
    }
    else if (cell == 1) {
      btPage = 0; question = BLUETOOTH;
      if (btState == "ready" && btScan.empty() && btScanState != "scanning") { btScanAsked = true; btScanState = "scanning"; }
    }
    else if (cell == 2) question = UPDATES;
    else if (cell == 3) question = DEVICE;
    else if (cell == 4) { typed.clear(); question = PIN; }
    else if (cell == 5) note = truck;
    else if (cell == 6) { next(at("flip")); changed = true; }
    else if (cell == 7) { next(at("demo")); changed = true; }
    else if (cell == 8) go = 5;
    else if (cell == 9) question = RESTART;
  } else if (y < 104) panel = partAt(x);
  if (changed) save();
  return true;
}
