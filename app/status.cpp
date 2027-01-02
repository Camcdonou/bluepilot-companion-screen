// Status, under Setup: first whether it all works and what to do if not, then how far the truck's data gets; the lists and
// every technical number are a tap further.
#include <algorithm>
#include <cstdio>

#include "settings.h"

static const Rgb CARD{32, 40, 50}, FAINT{150, 162, 176}, TRACK{20, 26, 33};
static const float LEFT_ = 598, WIDTH = 860;  // inside the panel

const char* signalWord(int dbm) { return dbm >= -60 ? "Strong" : dbm >= -70 ? "Good" : dbm >= -80 ? "Weak" : "Very weak"; }

static bool starts(const std::string& s, const char* with) { return s.rfind(with, 0) == 0; }

// The link to the comma, and the whole screen, in a word and in a sentence.
void Settings::syncStatus(const Drive& d, const Health& hp) {
  const bool overBle = starts(hp.comma, "BLE"), addOn = starts(hp.comma, "BT+");
  const bool parked = d.mode != Drive::LIVE && ((overBle && !d.answers) || (addOn && !hp.btLive));
  conn = d.mode == Drive::DEMO ? Said{"Demo", AMBER, "The demo is playing", "Turn it off under Setup \u203a This screen to see your truck."}
       : d.mode == Drive::LIVE && d.nativeOnly ? Said{"Connected", GREEN, "Connected, without the add-on", "A-ICBM, the truck's gauges and the map need the add-on on the comma."}
       : d.mode == Drive::LIVE ? Said{"Connected", GREEN, "Everything is working", "Your comma is connected and sending live data."}
       : parked ? Said{"Parked", GREEN, "Ready to go", "Your comma is connected. Live data starts with the truck."}
       : d.answers && !hp.comma.empty() ? Said{"No truck data", RED, "No truck data", "Is the truck on, and the USB adapter plugged in?"}
       : hp.bt == "paired" ? Said{"No comma", AMBER, "Can't find your comma", "Is it on and close by? This screen keeps looking."}
       : hp.bt == "ready" ? Said{"Not paired", AMBER, "No comma paired yet", "Pair it under Setup \u203a Connection."}
       : hp.btSays == "Starting" ? Said{"Starting", SOFT, "Starting Bluetooth", "This takes a few seconds."}
       : Said{"No Bluetooth", RED, "Bluetooth isn't working", hp.btSays};
  health = hp.lowNow() ? Said{"Low power", RED, "This screen gets too little power", "Check its power cable and plug."}
         : hp.hot > 80 ? Said{"Too hot", RED, "This screen is too hot", "It slows itself down until it has cooled off."}
         : conn;
  if (health.colour.r == GREEN.r && health.colour.g == GREEN.g) health.word = "All good";
}

static const Box LISTS[4] = {{LEFT_, 208, 209, 88, 12}, {LEFT_ + 217, 208, 209, 88, 12}, {LEFT_ + 434, 208, 209, 88, 12}, {LEFT_ + 651, 208, 209, 88, 12}};

void Settings::drawStatus(Canvas& c, const Drive& d, const Health& hp) const {
  subPage(c, health.title, health.says);
  c.dot(1438, 41, 11, health.colour);
  const bool demo = d.mode == Drive::DEMO, live = d.mode == Drive::LIVE, full = live && !d.nativeOnly;
  const bool silent = conn.word == std::string("No truck data"), there = live || silent || conn.word == std::string("Parked");
  const char* none = demo ? "Demo" : "\u2013";
  const struct { const char *name, *says; Rgb c; } link[6] = {
      {"Truck", live ? "Talking" : none, live ? GREEN : FAINT},
      {"Adapter", full ? "Plugged in" : none, full ? GREEN : FAINT},
      {"A-ICBM", full ? (d.off ? "Turned off" : d.paused ? "Paused" : "Running") : silent ? "Not running" : live ? "No add-on" : none, full ? (d.off || d.paused ? AMBER : GREEN) : silent ? RED : FAINT},
      {"Comma", there ? "Found" : demo ? "Demo" : "Not found", there ? GREEN : demo ? FAINT : AMBER},
      {"Bluetooth", hp.bt == "paired" ? "Paired" : hp.bt == "ready" ? "Not paired" : "Off", hp.bt == "paired" ? GREEN : hp.bt == "ready" ? AMBER : RED},
      {"This screen", hp.lowNow() ? "Low power" : hp.hot > 80 ? "Too hot" : "Working", hp.lowNow() || hp.hot > 80 ? RED : GREEN}};
  const float w = (WIDTH - 5 * 22) / 6;
  for (int i = 0; i < 6; i++) {
    const float x = LEFT_ + i * (w + 22);
    const bool bad = link[i].c.r == RED.r && link[i].c.g == RED.g;
    c.box(x, 104, w, 70, 11, CARD, 1, bad ? 2 : 0, RED); c.dot(x + 17, 126, 5, link[i].c);
    c.text(x + 29, 126, link[i].name, 16, WHITE, true, LEFT); fit(c, x + 13, 154, link[i].says, 16, w - 20, bad ? RED : SOFT, false, LEFT);
    if (i < 5) chevron(c, x + w + 11, 139, FAINT);
  }
  static const char* const names[4] = {"Flags", "History", "Button presses", "Details"};
  for (int i = 0; i < 4; i++) { const Box& b = LISTS[i]; c.box(b.x, b.y, b.w, b.h, b.r, KEY); c.text(b.x + b.w / 2, b.y + b.h / 2, names[i], 24, WHITE); }
}

void Settings::drawLog(Canvas& c, const History& h, bool presses) const {
  subPage(c, presses ? "Button presses" : "History", presses ? "What you tapped and what it did, newest first" : "What happened since this screen started, newest first");
  const std::deque<History::Line>& all = presses ? h.presses : h.lines;
  c.box(LEFT_, 78, WIDTH, 226, 14, CARD);
  if (all.empty()) c.text(LEFT_ + 16, 102, presses ? "No presses yet" : "Nothing yet", 18, FAINT, false, LEFT);
  for (size_t i = 0; i < std::min<size_t>(14, all.size()); i++) {
    const float x = LEFT_ + 16 + i / 7 * 426, y = 98 + i % 7 * 31;
    char t[40]; snprintf(t, sizeof t, "%d:%02d:%02d", (int)all[i].at / 3600, (int)all[i].at / 60 % 60, (int)all[i].at % 60);
    c.text(x, y, t, 16, FAINT, false, LEFT);
    if (!presses) { fit(c, x + 72, y, all[i].text, 18, 340, all[i].colour, false, LEFT); continue; }
    std::string s = all[i].text; float at = 72;
    for (size_t p; !s.empty(); at += 118) { p = s.find('|'); c.text(x + at, y, s.substr(0, p).c_str(), 17, WHITE, at < 80, LEFT); s = p == std::string::npos ? "" : s.substr(p + 1); }
  }
}

// What both pages of Details are made of: a card with a number, and under it the past or a bar.
static const float ALONG = 181, LOW = 195, TALL_ = 30;
static float card(Canvas& c, int k, const char* name, const char* big, const char* small, Rgb colour) {
  const float x = LEFT_ + k * 217;
  c.box(x, 78, 209, 126, 12, CARD);
  c.text(x + 14, 95, name, 17, SOFT, false, LEFT); c.text(x + 14, 124, big, 32, colour, true, LEFT); fit(c, x + 14, 151, small, 15, 185, FAINT, false, LEFT);
  return x + 14;
}
static void past(Canvas& c, float x, const std::vector<float>& v, float lo, float hi, Rgb (*colour)(float)) {  // now at the right
  const float each = ALONG / Pi::KEEPS;
  c.box(x, LOW - 1, ALONG, 1, 0, TRACK);
  for (size_t i = 0; i < v.size(); i++) if (std::isfinite(v[i])) { const float tall = std::max(1.5f, TALL_ * std::clamp((v[i] - lo) / (hi - lo), 0.0f, 1.0f)); c.box(x + (Pi::KEEPS - (float)v.size() + (float)i) * each, LOW - tall, each - 0.6f, tall, 0, colour(v[i])); }
}
static void bar(Canvas& c, float x, float part, Rgb k) { c.box(x, 176, ALONG, 14, 7, TRACK); if (part >= 0) c.box(x, 176, std::max(14.0f, ALONG * std::min(1.0f, part)), 14, 7, k); }
static Rgb full(float part) { return part > 0.9f ? RED : part > 0.75f ? AMBER : ACCENT; }
static Rgb load(float v) { return v > 90 ? RED : v > 70 ? AMBER : ACCENT; }
static Rgb heat(float v) { return v > 80 ? RED : v > 70 ? AMBER : GREEN; }  // it slows itself down from 80
static Rgb commaHeat(float v) { return v > 95 ? RED : v > 88 ? AMBER : GREEN; }
static void say(Canvas& c, int i, const char* name, const std::string& v, Rgb k = WHITE) {  // nine lines under the cards
  const float at = LEFT_ + 14 + i / 3 * 284, y = 228 + i % 3 * 30;
  c.text(at, y, name, 16, FAINT, false, LEFT); fit(c, at + 262, y, v.empty() ? "\u2013" : v, 16, 250 - Canvas::width(name, 16, false), k, true, RIGHT, 0.6f);
}
static Box tabBox(int k) { return {1188 + k * 137.0f, 14, 133, 54, 12}; }  // this screen, or the comma

void Settings::drawDetails(Canvas& c, const Drive& d, const Health& hp) const {
  subPage(c, "Details", commaTab ? "The comma itself. Graphs: 10 minutes" : "This screen itself. Graphs: one minute");
  for (int k = 0; k < 2; k++) { const Box b = tabBox(k); const bool lit = k == (int)commaTab; c.box(b.x, b.y, b.w, b.h, b.r, lit ? ACCENT : KEY); c.text(b.x + b.w / 2, b.y + 27, k ? "Comma" : "This screen", 20, lit ? BLACK : WHITE); }
  if (commaTab) { drawMachine(c, d); return; }
  char t[48], b[48];
  if (hp.busy < 0) snprintf(t, sizeof t, "\u2013"); else snprintf(t, sizeof t, "%d%%", hp.busy);
  if (!hp.mhz) snprintf(b, sizeof b, "\u2013"); else snprintf(b, sizeof b, hp.slowed() ? "Slowed to %.1f GHz" : "%.1f GHz, 4 cores", hp.mhz / 1000.0f);
  const float x = card(c, 0, "Processor", t, b, hp.slowed() ? AMBER : WHITE);
  for (int i = 0; i < 4; i++) {
    const float at = x + 118 + i * 17;
    c.box(at, 90, 12, 46, 3, TRACK);
    if (hp.cores[i] >= 0) { const float tall = std::max(3.0f, hp.cores[i] * 0.46f); c.box(at, 136 - tall, 12, tall, std::min(3.0f, tall / 2), load((float)hp.cores[i])); }
  }
  past(c, x, hp.busyWas, 0, 100, load);

  if (hp.hot <= 0) { snprintf(t, sizeof t, "\u2013"); b[0] = 0; } else { snprintf(t, sizeof t, "%.0f\u00b0C", hp.hot); snprintf(b, sizeof b, hp.hot > 80 ? "Too hot: it slows down" : hp.hot > 70 ? "Hot, slows down at 80\u00b0C" : "Fine, slows down at 80\u00b0C"); }
  past(c, card(c, 1, "Temperature", t, b, hp.hot > 70 ? heat(hp.hot) : WHITE), hp.hotWas, 25, 85, heat);

  if (hp.memoryUsed < 0) { snprintf(t, sizeof t, "\u2013"); b[0] = 0; } else { snprintf(t, sizeof t, "%d MB", hp.memoryUsed); snprintf(b, sizeof b, "of %.1f GB, %.0f%% used", hp.memoryAll / 1024.0f, hp.memoryUsed * 100.0f / (float)hp.memoryAll); }
  const float held = hp.memoryUsed < 0 ? -1 : (float)hp.memoryUsed / (float)hp.memoryAll, kept = hp.filesUsed < 0 ? -1 : hp.filesUsed / hp.filesAll;
  bar(c, card(c, 2, "Memory", t, b, WHITE), held, full(held));

  if (hp.filesUsed < 0) { snprintf(t, sizeof t, "\u2013"); b[0] = 0; } else { snprintf(t, sizeof t, hp.filesUsed < 10 ? "%.1f MB" : "%.0f MB", hp.filesUsed); snprintf(b, sizeof b, "of %.0f MB, on a %.0f GB card", hp.filesAll, hp.card); }
  bar(c, card(c, 3, "Storage", t, b, WHITE), kept, full(kept));

  c.box(LEFT_, 212, WIDTH, 92, 12, CARD);
  say(c, 0, "Power", hp.power < 0 ? "" : hp.lowNow() ? "Too low" : hp.lowBefore() ? "Dipped earlier" : "Good", hp.power < 0 ? FAINT : hp.lowNow() ? RED : hp.lowBefore() ? AMBER : GREEN);
  snprintf(t, sizeof t, "%d h %02d m", hp.minutes / 60, hp.minutes % 60); say(c, 1, "On for", t);
  say(c, 2, "Version", hp.version);
  if (hp.signal) snprintf(t, sizeof t, "%s, %d dBm", signalWord(hp.signal), hp.signal); else t[0] = 0;
  say(c, 3, "Wi-Fi signal", t);
  say(c, 4, "Wi-Fi address", hp.address);
  say(c, 5, "Comma", hp.comma);
  snprintf(t, sizeof t, "%.0f fps, %.1f ms each", hp.fps, hp.drawMs); say(c, 6, "Frame rate", t);
  if (hp.touchX < 0) t[0] = 0; else snprintf(t, sizeof t, "%d across, %d down", hp.touchX, hp.touchY);
  say(c, 7, "Last touch", t);
  snprintf(t, sizeof t, "%.0f%%", d.night * 100); say(c, 8, "Night", t);
}

void Settings::drawMachine(Canvas& c, const Drive& d) const {
  const Machine& m = machine;
  char t[48], b[48];
  const auto number = [&](char (&to)[48], const char* format, float v) { if (std::isfinite(v)) snprintf(to, sizeof to, format, v); else snprintf(to, sizeof to, "\u2013"); };
  const auto line = [&](int i, const char* name, const char* format, float v) { char to[48]; number(to, format, v); say(c, i, name, to, std::isfinite(v) ? WHITE : FAINT); };

  number(t, "%.0f%%", m.busy);
  if (m.cores.empty()) b[0] = 0; else snprintf(b, sizeof b, "%d cores", (int)m.cores.size());
  const float x = card(c, 0, "Processor", t, b, WHITE);
  const int n = (int)std::min<size_t>(8, m.cores.size());
  for (int i = 0; i < n; i++) {
    const float at = x + ALONG - (n - i) * 11 + 2, tall = std::max(3.0f, std::clamp(m.cores[i], 0.0f, 100.0f) * 0.46f);
    c.box(at, 90, 8, 46, 2, TRACK); c.box(at, 136 - tall, 8, tall, 1.5f, load(m.cores[i]));
  }
  past(c, x, m.busyWas, 0, 100, load);

  number(t, "%.0f\u00b0C", m.hottest);
  if (std::isfinite(m.stops)) snprintf(b, sizeof b, "Stops driving at %.0f\u00b0C", m.stops); else b[0] = 0;
  past(c, card(c, 1, "Hottest part", t, b, m.heat > 0 ? RED : m.hottest > 88 ? commaHeat(m.hottest) : WHITE), m.hotWas, 25, 100, commaHeat);

  number(t, "%.0f%%", m.memory);
  if (std::isfinite(m.memoryAll)) snprintf(b, sizeof b, "of %.1f GB", m.memoryAll / 1024); else b[0] = 0;
  const float held = std::isfinite(m.memory) ? m.memory / 100 : -1;
  bar(c, card(c, 2, "Memory", t, b, WHITE), held, full(held));

  const float used = m.disk > 0 && std::isfinite(m.free) ? 1 - m.free / m.disk : NAN;
  number(t, "%.0f%%", used * 100);
  if (std::isfinite(used)) snprintf(b, sizeof b, "Old drives make room"); else b[0] = 0;  // so a full one is normal
  bar(c, card(c, 3, "Storage", t, b, WHITE), std::isfinite(used) ? used : -1, ACCENT);

  c.box(LEFT_, 212, WIDTH, 92, 12, CARD);
  if (m.is != Machine::SAYS) {
    c.text(1028, 246, d.mode == Drive::DEMO ? "The demo has no comma" : m.is == Machine::OLD ? "The add-on on the comma is too old for this" : "Nothing from the comma yet", 22, WHITE);
    c.text(1028, 276, d.mode == Drive::DEMO ? "Turn it off under Setup \u203a This screen" : m.is == Machine::OLD ? "Run its install script again to update it" : "This needs the add-on on the comma", 17, SOFT, false);
    return;
  }
  line(0, "Processor heat", "%.0f\u00b0C", m.processorHot);
  line(1, "Graphics heat", "%.0f\u00b0C", m.graphicsHot);
  line(2, "Memory heat", "%.0f\u00b0C", m.memoryHot);
  line(3, "Graphics", "%.0f%%", m.graphics);
  if (m.fan == 0) say(c, 4, "Fan", "Off"); else line(4, "Fan", "%.0f%%", m.fan);
  say(c, 5, "Heat check", m.heat < 0 ? "" : m.heat ? "Too hot" : m.nearly ? "Almost too hot" : "Fine", m.heat > 0 ? RED : m.nearly ? AMBER : m.heat == 0 ? GREEN : FAINT);
  if (m.minutes < 0) t[0] = 0; else snprintf(t, sizeof t, "%d h %02d m", m.minutes / 60, m.minutes % 60);
  say(c, 6, "On for", t);
  say(c, 7, "BluePilot", m.bluepilot);
  line(8, "Free storage", "%.0f GB", m.free);
}

void Machine::hear(const Json& j) {
  if (j.kind != Json::OBJECT) { *this = Machine(); is = OLD; return; }
  const auto within = [&](const char* key, float most) { const float v = j[key].value(); return v >= 0 && v <= most ? v : NAN; };
  is = SAYS; age = 0;
  cores.clear();
  float sum = 0;
  for (const Json& v : j["cores"].list) if (cores.size() < 16) { cores.push_back(std::clamp(v.value(0), 0.0f, 100.0f)); sum += cores.back(); }
  busy = cores.empty() ? NAN : sum / (float)cores.size();
  graphics = within("gpu", 100); memory = within("memory", 100); fan = within("fan", 100);
  processorHot = within("cpu_c", 150); graphicsHot = within("gpu_c", 150); memoryHot = within("memory_c", 150); hottest = within("hottest_c", 150); stops = within("stops_c", 150);
  memoryAll = within("memory_mb", 1e6f); disk = within("disk_gb", 1e5f); free = within("free_gb", 1e5f);
  heat = (int)j["heat"].value(-1);
  const float up = j["up_s"].value(-1); minutes = up < 0 ? -1 : (int)(up / 60);
  bluepilot = j["bluepilot"].text.substr(0, 20);
  // From 100 the comma says so itself, and stops driving. This is before that, while it can still cool off.
  nearly = heat == 0 && hottest >= stops - (nearly ? 9.0f : 6.0f);
}

void Machine::step(float dt) {
  age += dt;
  if (is == SAYS && age > 25) { const std::vector<float> a = std::move(busyWas), b = std::move(hotWas); const float n = next; *this = Machine(); busyWas = a; hotWas = b; next = n; }  // what it was isn't what it is
  if ((next -= dt) > 0) return;
  if (is != SAYS && busyWas.empty()) return;
  next = std::max(0.0f, next + 600.0f / Pi::KEEPS);
  busyWas.push_back(busy); hotWas.push_back(hottest);
  for (std::vector<float>* v : {&busyWas, &hotWas}) if (v->size() > (size_t)Pi::KEEPS) v->erase(v->begin());
}

bool Settings::statusButton(float x, float y, Box& b) const {
  if (BACK_BTN.holds(x, y)) { b = BACK_BTN; return true; }
  if (question == STATUS) for (const Box& k : LISTS) if (k.holds(x, y)) { b = k; return true; }
  if (question == DETAILS) for (int k = 0; k < 2; k++) if (tabBox(k).holds(x, y)) { b = tabBox(k); return true; }
  return question == FLAGS && flagsButton(x, y, b);
}

void Settings::tapStatus(float x, float y) {
  if (BACK_BTN.holds(x, y)) { question = question == STATUS ? NOTHING : STATUS; return; }
  static const Question to[4] = {FLAGS, LOG, PRESSES, DETAILS};
  if (question == FLAGS) { tapFlags(x, y); return; }
  if (question == DETAILS) { for (int k = 0; k < 2; k++) if (tabBox(k).holds(x, y)) commaTab = k; return; }
  if (question == STATUS) for (int i = 0; i < 4; i++) if (LISTS[i].holds(x, y)) { question = to[i]; return; }
}
