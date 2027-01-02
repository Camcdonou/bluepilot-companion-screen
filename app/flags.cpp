#include "flags.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "settings.h"

static const int LATE = 16;  // samples: whoever taps does so a few seconds after it happened

static std::string words(const char* format, float a, float b = 0) { char t[64]; snprintf(t, sizeof t, format, a, b); return t; }

std::string Flags::Flag::title() const {
  if (why == Drive::CURVE) return bends > 0 ? "Curve to the right" : bends < 0 ? "Curve to the left" : "Slowed for a curve";
  if (why == Drive::CAR) return "Slower car ahead";
  if (why == Drive::MODEL_SLOWS) return "Slowed for the road";
  return !cruising ? "A-ICBM wasn't active" : to > from ? "Target went up" : to < from ? "Target went down" : "Holding steady";
}
std::string Flags::Flag::line() const {
  return title() + (from > 0 && to > 0 ? from != to ? words(", %.0f to %.0f", from, to) : words(" at %.0f", to) : "");
}
std::string Flags::Flag::when(int now) const {
  char t[40] = "";
  if (hour >= 0) snprintf(t, sizeof t, "%d:%02d %s, ", (hour + 11) % 12 + 1, minute, hour < 12 ? "am" : "pm");
  const int ago = now - drive;
  return t + (demo ? "the demo" : ago <= 0 ? "this drive" : ago == 1 ? "last drive" : std::to_string(ago) + " drives ago");
}

const char* Flags::kept() const {
  if (demo) return "The demo's aren't kept";
  if (!stored) return "Only until the power goes off";  // the card didn't take it
  return mark == YES ? "Marked on the comma too" : mark == NO ? "Saved here, not on the comma" : "Saved for later, in Status";
}

static std::string thisStart() {  // another one every time the power comes on
  char t[64] = "";
  if (FILE* f = fopen("/proc/sys/kernel/random/boot_id", "r")) { if (fscanf(f, "%63s", t) != 1) t[0] = 0; fclose(f); }
  return t;
}

static bool putDown(const std::string& file, const std::string& text) {  // beside it first: the power can go at any moment
  const std::string next = file + ".new";
  FILE* f = fopen(next.c_str(), "w");
  if (!f) return false;
  const bool ok = fputs(text.c_str(), f) >= 0 && !fflush(f) && !fsync(fileno(f));
  return !fclose(f) && ok && !rename(next.c_str(), file.c_str());
}

// Below 0 is how the file says "not known".
static float known(float v) { return v >= 0 && v < 200 ? v : NAN; }
static float orNot(float v) { return std::isfinite(v) ? v : -1; }

bool Flags::write(const Flag& f) const {
  if (path.empty()) return false;
  char t[160];
  std::string s;
  const auto add = [&](const char* format, auto... a) { snprintf(t, sizeof t, format, a...); s += t; };
  add("when %d %d\ndrive %d\n", f.hour, f.minute, f.drive);
  add("why %d %d\nspeeds %.0f %.0f\ncruising %d\n", f.why, f.bends, f.from, f.to, (int)f.cruising);
  add("limit %.0f\nmodel %.1f\nlead %.1f %.1f\n", f.limit, orNot(f.model), orNot(f.leadMph), f.leadSeconds);
  if (!f.street.empty()) s += "street " + f.street + "\n";
  for (const At& a : f.at) add("at %.1f %.0f %.1f %d\n", orNot(a.mph), a.target, orNot(a.model), a.why);
  return putDown(file(f.id), s);
}

static bool read(const std::string& file, Flags::Flag& f) {
  FILE* in = fopen(file.c_str(), "r");
  if (!in) return false;
  char line[200]; int i = 0, a, b; float x, y, z;
  while (fgets(line, sizeof line, in)) {
    line[strcspn(line, "\r\n")] = 0;
    if (sscanf(line, "at %f %f %f %d", &x, &y, &z, &a) == 4) { if (i < Flags::ALL) f.at[i++] = {known(x), y > 0 && y < 200 ? y : 0, known(z), a >= 0 && a <= Drive::MODEL_SLOWS ? a : 0}; }
    else if (sscanf(line, "when %d %d", &a, &b) == 2) { if (a >= 0 && a < 24 && b >= 0 && b < 60) { f.hour = a; f.minute = b; } }
    else if (sscanf(line, "drive %d", &a) == 1) f.drive = a;
    else if (sscanf(line, "why %d %d", &a, &b) == 2) { f.why = a >= 0 && a <= Drive::MODEL_SLOWS ? a : 0; f.bends = b; }
    else if (sscanf(line, "speeds %f %f", &x, &y) == 2) { f.from = std::isfinite(known(x)) ? x : 0; f.to = std::isfinite(known(y)) ? y : 0; }
    else if (sscanf(line, "cruising %d", &a) == 1) f.cruising = a;
    else if (sscanf(line, "limit %f", &x) == 1) f.limit = std::isfinite(known(x)) ? x : 0;
    else if (sscanf(line, "model %f", &x) == 1) f.model = known(x);
    else if (sscanf(line, "lead %f %f", &x, &y) == 2) { f.leadMph = known(x); f.leadSeconds = std::isfinite(known(y)) ? y : 0; }
    else if (!strncmp(line, "street ", 7)) f.street = std::string(line + 7).substr(0, 40);
  }
  fclose(in);
  return i > 0;
}

void Flags::open(const std::string& folder) {
  mkdir(folder.c_str(), 0700);
  DIR* dir = opendir(folder.c_str());
  if (!dir) return;
  path = folder;
  while (const dirent* e = readdir(dir)) {
    char* end = nullptr;
    const long id = strtol(e->d_name, &end, 10);
    Flag f;
    if (id > 0 && !*end && read(file((int)id), f)) { f.id = (int)id; all.push_back(std::move(f)); }
  }
  closedir(dir);
  std::sort(all.begin(), all.end(), [](const Flag& a, const Flag& b) { return a.id > b.id; });
  if (FILE* f = fopen((path + "/drive").c_str(), "r")) {
    char start[64] = ""; int n = 0;
    if (fscanf(f, "%d %63s", &n, start) >= 1 && n > 0) { drive = n; fresh = !*start || thisStart() != start; }
    fclose(f);
  }
  for (const Flag& f : all) drive = std::max(drive, f.drive);
}

void Flags::begin() {
  if (!fresh) return;
  fresh = false; drive++;
  if (!path.empty()) putDown(path + "/drive", std::to_string(drive) + " " + thisStart() + "\n");
}

bool Flags::tap(const Drive& d) {
  if (saving()) return false;
  Flag f;
  demo = f.demo = d.mode == Drive::DEMO;
  if (!demo) begin();
  for (const Flag& o : all) f.id = std::max(f.id, o.id);
  f.id++; f.drive = drive;
  f.hour = d.truck.hour; f.minute = d.truck.minute;
  f.cruising = d.cruising();
  f.limit = d.limit; f.model = d.modelMph; f.street = d.street;
  if (d.lead > 0) { f.leadMph = d.leadMph; f.leadSeconds = d.leadSeconds; }
  // What it was about: what A-ICBM does now, or did a few seconds ago
  const int n = (int)before.size(), since = std::max(0, n - LATE);
  f.why = d.why; f.bends = d.bends;
  int i = n - 1;
  if (f.why == Drive::STEADY) {
    while (i >= since && before[i].why == Drive::STEADY) i--;
    if (i >= since) { f.why = before[i].why; f.bends = 0; }
  }
  if (f.why != Drive::STEADY) {
    float low = d.why == f.why && d.target > 0 ? d.target : 999;
    for (; i >= 0 && before[i].why == f.why; i--) if (before[i].target > 0) low = std::min(low, before[i].target);
    f.from = i >= 0 && before[i].target > 0 ? before[i].target : d.wanted(); f.to = low < 999 ? low : 0;
    if (f.to >= f.from) f.from = f.to;
  } else if (f.cruising) {
    f.from = f.to = d.target;
    for (i = n - 1; i >= since; i--) if (before[i].target > 0 && fabsf(before[i].target - d.target) >= 2) { f.from = before[i].target; break; }
  }
  for (i = 0; i < n; i++) f.at[HALF - n + i] = before[i];
  all.insert(all.begin(), std::move(f));
  stored = demo || write(all.front());  // right away: the second half follows, if the power lasts
  while (all.size() > KEEPS) drop(all.size() - 1);
  taken = 0; next = 0.5f; tell = 6;
  mark = demo ? NOT_ASKED : ASKED; markFor = 0; markAsked = !demo;
  return true;
}

void Flags::drop(size_t i) {
  if (i >= all.size()) return;
  if (!i) { taken = -1; tell = 0; }
  if (!path.empty() && !all[i].demo) unlink(file(all[i].id).c_str());
  all.erase(all.begin() + (long)i);
}

void Flags::step(const Drive& d, float dt) {
  if (const bool now = d.mode == Drive::DEMO; now != demo) {  // never one mixed with the other
    if (taken > 0 && !demo) write(all.front());
    taken = -1; tell = 0; before.clear(); demo = now;
    if (!demo) std::erase_if(all, [](const Flag& f) { return f.demo; });
  }
  tell = std::max(0.0f, tell - dt);
  if (mark == ASKED && (markFor += dt) > 6) mark = NO;
  if (fresh && d.mode == Drive::LIVE && d.mph > 3) { if (all.empty()) { fresh = false; drive++; } else begin(); }  // nothing to keep it for otherwise
  if ((next -= dt) > 0) return;
  next = std::max(0.0f, next + 0.5f);
  At a;
  if (d.numbers()) a = {d.mph, d.cruising() ? d.target : 0, d.modelMph, d.why};
  before.push_back(a);
  if (before.size() > HALF) before.pop_front();
  if (taken < 0) return;
  all.front().at[HALF + taken++] = a;
  if (taken < HALF) return;
  taken = -1;
  if (!demo) write(all.front());
}

// ===== the page under Status =====
static const Rgb CARD{32, 40, 50}, FAINT{150, 162, 176}, CYAN{70, 200, 255};
static const int SHOWN = 4;
static Box rowBox(int i) { return {598, 78 + i * 57.5f, 268, 53, 11}; }
static Box switchBox(int k) { return {1262 + k * 100.0f, 14, 96, 54, 12}; }
static const Box NEWER{598, 250.5f, 84, 53, 11}, OLDER{782, 250.5f, 84, 53, 11}, DELETE{1346, 250, 100, 46, 10};

int Settings::flagRows() const { return flags.all.size() > SHOWN ? SHOWN - 1 : SHOWN; }  // the last row turns the pages then

static Rgb tone(int why) { return why == Drive::CURVE ? AMBER : why == Drive::CAR ? CYAN : why == Drive::MODEL_SLOWS ? BLUE : ACCENT; }

static void graph(Canvas& c, const Flags::Flag& f, int have) {  // have: how much of it is in
  const float L = 922, R = 1380, T = 92, B = 222;
  float lo = 999, hi = 0;
  for (const Flags::At& a : f.at) for (const float v : {a.mph, a.target > 0 ? a.target : NAN}) if (std::isfinite(v)) { lo = std::min(lo, v); hi = std::max(hi, v); }
  if (lo > hi) { c.text((L + R) / 2, (T + B) / 2, "No speeds for this one", 19, FAINT, false); return; }
  const int step = hi - lo > 50 ? 20 : hi - lo > 20 ? 10 : 5;
  lo = std::max(0.0f, floorf((lo - 1) / step) * step); hi = std::max(lo + 2 * step, ceilf((hi + 1) / step) * step);
  const auto X = [&](float i) { return L + i / (Flags::ALL - 1) * (R - L); };
  const auto Y = [&](float v) { return B - (v - lo) / (hi - lo) * (B - T); };
  char t[12];
  for (int i = 0, to; i < Flags::ALL; i = to) {  // where it slowed down for something
    for (to = i + 1; to < Flags::ALL && f.at[to].why == f.at[i].why; to++) {}
    if (f.at[i].why) c.box(X((float)i), T, X((float)std::min(to, Flags::ALL - 1)) - X((float)i), B - T, 0, tone(f.at[i].why), 0.13f);
  }
  for (float v = lo; v <= hi + 0.1f; v += (float)step) { c.box(L, Y(v), R - L, 1, 0, {58, 70, 84}); snprintf(t, sizeof t, "%.0f", v); c.text(L - 10, Y(v), t, 16, FAINT, false, RIGHT); }
  for (int i = 1; i < Flags::ALL; i++) if (const float a = f.at[i - 1].target, b = f.at[i].target; a > 0 && b > 0) c.line(X(i - 1.0f), Y(a), X((float)i), Y(b), 3, ACCENT);
  for (int i = 1; i < Flags::ALL; i++) if (const float a = f.at[i - 1].mph, b = f.at[i].mph; std::isfinite(a) && std::isfinite(b)) c.line(X(i - 1.0f), Y(a), X((float)i), Y(b), 4, WHITE);
  const float x = X(Flags::HALF - 0.5f), pole[4][2] = {{x, T}, {x + 20, T}, {x + 20, T + 14}, {x, T + 14}};
  c.box(x - 1, T, 2, B - T, 0, AMBER); c.quad(pole, AMBER);
  c.text(1388, T + 12, "Speed", 16, WHITE, true, LEFT); c.text(1388, T + 33, "Target", 16, ACCENT, true, LEFT);
  c.text(L, 236, "30 sec before", 15, FAINT, false, LEFT); c.text(x, 236, "You tapped", 15, AMBER, false);
  c.text(R, 236, have < Flags::ALL ? "Still saving\u2026" : "30 sec after", 15, have < Flags::ALL ? AMBER : FAINT, false, RIGHT);
}

void Settings::drawFlags(Canvas& c) const {
  const bool on = get("flag");
  const std::vector<Flags::Flag>& all_ = flags.all;
  subPage(c, "Flags", on ? "Keeps 30 seconds before and after each tap" : "Adds a Flag key where Pause is now");
  for (int k = 0; k < 2; k++) { const Box b = switchBox(k); const bool lit = k == (int)on; c.box(b.x, b.y, b.w, b.h, b.r, lit ? ACCENT : KEY); c.text(b.x + 48, b.y + 27, k ? "On" : "Off", 21, lit ? BLACK : WHITE); }
  if (all_.empty()) {
    c.box(598, 78, 860, 226, 14, CARD);
    c.text(1028, 166, on ? "Nothing flagged yet" : "For when A-ICBM does something odd", 28, WHITE);
    c.text(1028, 208, on ? "Tap Flag when A-ICBM does something odd" : "One tap, and the moment waits here with what it did and why", 20, SOFT, false);
    return;
  }
  const int rows = flagRows(), n = (int)all_.size(), at_ = std::min(flagAt, n - 1), sheet = at_ / rows;
  for (int i = 0; i < rows && sheet * rows + i < n; i++) {
    const int k = sheet * rows + i;
    const Flags::Flag& f = all_[k];
    const Box b = rowBox(i);
    const bool lit = k == at_;
    c.box(b.x, b.y, b.w, b.h, b.r, lit ? KEY : CARD, 1, lit ? 3 : 0, ACCENT); c.box(b.x + 10, b.y + 10, 5, 33, 2.5f, tone(f.why));
    fit(c, b.x + 26, b.y + 17, f.title(), 20, 232, WHITE); fit(c, b.x + 26, b.y + 38, f.when(flags.driveNow()), 16, 232, lit ? SOFT : FAINT, false);
  }
  if (rows < SHOWN) {
    const int sheets_ = (n + rows - 1) / rows;
    for (const int way : {-1, 1}) {
      const Box& b = way < 0 ? NEWER : OLDER;
      const bool can = way < 0 ? sheet > 0 : sheet < sheets_ - 1;
      const float x = b.x + b.w / 2, y = b.y + b.h / 2;
      c.box(b.x, b.y, b.w, b.h, b.r, can ? KEY : CARD);
      for (const int s : {-1, 1}) c.line(x - 5 * way, y + 10 * s, x + 5 * way, y, 4, can ? WHITE : Rgb{72, 84, 98});
    }
    char t[32]; snprintf(t, sizeof t, "%d of %d", sheet + 1, sheets_); c.text(732, 277, t, 18, SOFT, false);
  }
  const Flags::Flag& f = all_[at_];
  c.box(874, 78, 584, 226, 14, CARD);
  graph(c, f, !at_ && flags.saving() ? 0 : Flags::ALL);
  char t[4][48];
  if (std::isfinite(f.model)) snprintf(t[0], 48, "%.0f mph", f.model); else snprintf(t[0], 48, "\u2013");
  if (f.limit > 0) snprintf(t[1], 48, "%.0f", f.limit); else snprintf(t[1], 48, "\u2013");
  if (std::isfinite(f.leadMph)) snprintf(t[2], 48, "%.0f mph", f.leadMph); else snprintf(t[2], 48, f.leadSeconds > 0 ? "Yes" : "None");
  snprintf(t[3], 48, "%s", f.street.empty() ? "\u2013" : f.street.c_str());
  static const char* const names[4] = {"Model wanted", "Speed limit", "Car ahead", "Road"};
  static const float along[4] = {890, 1000, 1098, 1186};
  for (int i = 0; i < 4; i++) { c.text(along[i], 264, names[i], 15, FAINT, false, LEFT); fit(c, along[i], 286, t[i], 18, i < 3 ? 90 : 150, WHITE); }
  c.box(DELETE.x, DELETE.y, DELETE.w, DELETE.h, DELETE.r, flagSure ? RED : KEY); c.text(DELETE.x + 50, DELETE.y + 23, flagSure ? "Sure?" : "Delete", 18, WHITE);
}

bool Settings::flagsButton(float x, float y, Box& b) const {
  for (int k = 0; k < 2; k++) if (switchBox(k).holds(x, y)) { b = switchBox(k); return true; }
  const int n = (int)flags.all.size(), rows = flagRows();
  if (!n) return false;
  const int sheet = std::min(flagAt, n - 1) / rows;
  for (int i = 0; i < rows && sheet * rows + i < n; i++) if (rowBox(i).holds(x, y)) { b = rowBox(i); return true; }
  if (rows < SHOWN) for (const Box& k : {NEWER, OLDER}) if (k.holds(x, y)) { b = k; return true; }
  if (DELETE.holds(x, y)) { b = DELETE; return true; }
  return false;
}

void Settings::tapFlags(float x, float y) {
  const bool sure = flagSure;
  flagSure = false;
  for (int k = 0; k < 2; k++) if (switchBox(k).holds(x, y)) { at("flag").value = k; save(); return; }
  const int n = (int)flags.all.size(), rows = flagRows();
  if (!n) return;
  flagAt = std::min(flagAt, n - 1);
  const int sheet = flagAt / rows;
  for (int i = 0; i < rows && sheet * rows + i < n; i++) if (rowBox(i).holds(x, y)) { flagAt = sheet * rows + i; return; }
  if (rows < SHOWN) {
    if (NEWER.holds(x, y)) { flagAt = std::max(0, sheet - 1) * rows; return; }
    if (OLDER.holds(x, y)) { if ((sheet + 1) * rows < n) flagAt = (sheet + 1) * rows; return; }
  }
  if (!DELETE.holds(x, y)) return;
  if (!sure) { flagSure = true; return; }
  flags.drop((size_t)flagAt);
  flagAt = std::clamp(flagAt, 0, std::max(0, n - 2));
}
