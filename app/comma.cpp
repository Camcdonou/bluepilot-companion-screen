// The pages with the comma's settings: Favorites, A-ICBM and Comma. All of it comes from the comma's own list, the file
// that sunnylink's pages are made from too. No setting is named here, so there is none here that the comma doesn't have.
#include <algorithm>
#include <cstdio>

#include "settings.h"

static const Rgb PANEL{17, 22, 29}, FAINT{150, 162, 176};
static const float LEFT_ = 584, WIDTH = 888;

const char* pinProblem(Link::Pin pin) {
  switch (pin) {
    case Link::RIGHT: return nullptr;
    case Link::NOT_WANTED: return "The comma has no PIN set, so it takes no taps";
    case Link::LOCKED: return "Too many wrong PINs: enter it again in a minute";
    case Link::WAITING: return "Still checking the PIN with the comma";
    default: return "Enter the comma's PIN first: Setup \u203a Connection";
  }
}

// Smaller when it has to be, and cut off when even that isn't enough.
void fit(Canvas& c, float x, float y, const std::string& s, float size, float wide, Rgb k, bool bold, Align a, float least) {
  float at = size;
  while (at > size * least && Canvas::width(s.c_str(), at, bold) > wide) at -= 1;
  std::string t = s;
  if (Canvas::width(t.c_str(), at, bold) > wide) {
    do { while (!t.empty() && (t.back() & 0xc0) == 0x80) t.pop_back(); if (!t.empty()) t.pop_back(); } while (!t.empty() && Canvas::width((t + "\u2026").c_str(), at, bold) > wide);
    t += "\u2026";
  }
  c.text(x, y, t.c_str(), at, k, bold, a);
}

// ===== what is on a page =====
static bool ours(const std::string& section) { return section == "A-ICBM" || section == "ACBM"; }

// The comma's pages, with only what this truck has.
std::vector<Menu::Section> Settings::sections(bool aicbm) const {
  std::vector<Menu::Section> out;
  for (const Menu::Section& s : menu.sections) {
    if (ours(s.name) != aicbm) continue;
    Menu::Section shown{s.name, {}};
    for (const Menu::Group& g : s.groups) {
      Menu::Group some{g.name, {}};
      for (const int n : g.items) if (menu.items[(size_t)n].shown()) some.items.push_back(n);
      std::sort(some.items.begin(), some.items.end());  // as in the file
      if (!some.items.empty()) shown.groups.push_back(std::move(some));
    }
    if (!shown.groups.empty()) out.push_back(std::move(shown));
  }
  return out;
}

static int count(const Menu::Section& s) { int n = 0; for (const auto& g : s.groups) n += (int)g.items.size(); return n; }

// The tiles of a page: settings, or what opens to more of them. A long section is its groups first; A-ICBM always is.
std::vector<Settings::Line> Settings::lines(int page) const {
  std::vector<Line> v;
  if (page == 0) {
    for (size_t n = 0; n < stars.size() && n < FAVORITES; n++) {
      const Menu::Item* i = menu.find(stars[n].key.c_str());
      if (i) v.push_back({(int)(i - menu.items.data()), "", 0}); else v.push_back({GONE, stars[n].name, (int)n});
    }
    return v;
  }
  const Place& p = places[page];
  for (const Menu::Section& s : sections(page == 1)) {
    if (page == 2 && p.section.empty()) { v.push_back({-1, s.name, count(s)}); continue; }
    if (page == 2 && p.section != s.name) continue;
    const bool sorted = page == 1 || (count(s) > 12 && s.groups.size() > 1);
    for (const Menu::Group& g : s.groups) {
      if (sorted && p.group.empty()) { v.push_back({-1, g.name, (int)g.items.size()}); continue; }
      if (sorted && g.name != p.group) continue;
      for (const int n : g.items) v.push_back({n, "", 0});
    }
  }
  return v;
}

bool Settings::inside(int page) const { return page <= 2 && !(places[page].section.empty() && places[page].group.empty()); }
void Settings::back(int page) {  // one step up
  Place& p = places[page];
  if (!p.group.empty()) p.group.clear(); else p.section.clear();
  p.sheet = p.before[p.group.empty() && p.section.empty() ? 0 : 1];
}
// Ten tiles on a sheet; the first goes back, and the last to the next sheet, when there is such a thing.
int Settings::perSheet(int page, int all) const { const int room = CELLS - inside(page); return all > room ? room - 1 : room; }
int Settings::sheets(int page) const { const int all = (int)lines(page).size(), per = perSheet(page, all); return std::max(1, (all + per - 1) / per); }
void Settings::turn(int page, int by) { places[page].sheet = std::clamp(places[page].sheet + by, 0, sheets(page) - 1); }

Box cellBox(int k) { return {LEFT_ + k % 5 * 179.2f, 62.0f + k / 5 * 126, 171.2f, 118, 12}; }  // each under a tab
static Box starBox(int k) { const Box b = cellBox(k); return {b.x + b.w - 42, b.y + b.h - 38, 38, 34, 10}; }
int cellAt(float x, float y) { return x < LEFT_ || y < 60 ? -1 : (y < 184 ? 0 : 5) + std::min(4, (int)((x - LEFT_) / 179.2f)); }
static bool onStar(int k, float x, float y) { const Box b = starBox(k); return x >= b.x - 6 && y >= b.y - 4; }

int Settings::cell(int page, int k, const std::vector<Line>& all) const {  // which of the lines it shows, or one of these
  const int first = inside(page), per = perSheet(page, (int)all.size());
  if (first && k == 0) return BACK;
  if ((int)all.size() > per && k == CELLS - 1) return MORE;
  const int n = places[page].sheet * per + k - first;
  return k - first < per && n < (int)all.size() ? n : NONE;
}

// On one line or two, around the middle of the tile; smaller when it has to be.
static void words(Canvas& c, float mid, float y, const std::string& s, float size, float wide, float step, Rgb k, bool bold) {
  for (float at = size;; at -= 1) {
    size_t cut = s.size();
    while (cut != std::string::npos && cut && Canvas::width(s.substr(0, cut).c_str(), at, bold) > wide) cut = s.rfind(' ', cut - 1);
    const bool last = at <= size * 0.74f, one = cut == s.size(), none = cut == std::string::npos || !cut;
    if (!last && (none || (!one && Canvas::width(s.substr(cut + 1).c_str(), at, bold) > wide))) continue;
    if (one || none) { fit(c, mid, y, s, at, wide, k, bold, MIDDLE, 1); return; }
    c.text(mid, y - step / 2, s.substr(0, cut).c_str(), at, k, bold);
    fit(c, mid, y + step / 2, s.substr(cut + 1), at, wide, k, bold, MIDDLE, 1);
    return;
  }
}

static void lock(Canvas& c, float x, float y, Rgb k, Rgb under) {
  c.box(x - 5, y - 10, 10, 14, 5, under, 1, 2.2f, k); c.box(x - 8, y - 3, 16, 11, 2.5f, k);
}

const char* Settings::notThere() const {  // why the comma's settings can't be seen, or nullptr
  return where == THERE ? nullptr : where == DEMO ? "The demo is playing: turn it off under Setup \u203a This screen" : where == NO_MENU ? "The comma's settings list isn't there" : where == ASKING ? "Asking the comma: one moment" : "They show up when the comma is there";
}

void Settings::drawComma(Canvas& c, int page) {
  if (const char* why = notThere()) {
    c.box(LEFT_, 62, WIDTH, 244, 12, PANEL);
    c.text(LEFT_ + WIDTH / 2, 166, "These settings come from the comma", 27, WHITE); c.text(LEFT_ + WIDTH / 2, 204, why, 20, FAINT, false);
    return;
  }
  bool renamed = false;
  for (Star& s : stars) if (const Menu::Item* i = menu.find(s.key.c_str()); i && s.name != i->name) { s.name = i->name; renamed = true; }
  if (renamed) save();
  Place& p = places[page];
  auto all = lines(page);
  while (all.empty() && inside(page)) { back(page); all = lines(page); }  // what was open is gone
  turn(page, 0);
  for (int k = 0; k < CELLS; k++) {
    const int n = cell(page, k, all);
    const Box b = cellBox(k);
    const float mid = b.x + b.w / 2;
    if (n == NONE) {
      if (page != 0) continue;
      c.box(b.x, b.y, b.w, b.h, b.r, PANEL, 1, 2, {50, 62, 76});
      if (k == (int)all.size()) { star(c, mid, b.y + 42, 12, false, PANEL); c.text(mid, b.y + 78, "Tap a star to add one", 17, FAINT, false); }
      continue;
    }
    if (n == BACK || n == MORE) {
      c.box(b.x, b.y, b.w, b.h, b.r, PANEL, 1, 2, {70, 84, 102});
      const bool left = n == BACK || p.sheet + 1 == sheets(page);  // the last sheet goes round to the first
      const float x = mid + (left ? -44 : 42), y = b.y + 42, s = left ? 1 : -1;
      c.line(x + s * 5, y - 11, x - s * 5, y, 4.5f, ACCENT); c.line(x - s * 5, y, x + s * 5, y + 11, 4.5f, ACCENT);
      c.text(mid + (left ? 10 : -10), y, n == BACK ? "Back" : left ? "First" : "More", 26, WHITE);
      char t[24]; snprintf(t, sizeof t, "%d of %d", p.sheet + 1, sheets(page));
      if (n == MORE) c.text(mid, b.y + 82, t, 18, FAINT, false);
      else words(c, mid, b.y + 84, p.group.empty() ? p.section : p.group, 17, b.w - 20, 19, FAINT, false);
      continue;
    }
    const Line& l = all[(size_t)n];
    if (l.item == GONE) {
      c.box(b.x, b.y, b.w, b.h, b.r, PANEL);
      words(c, mid, b.y + 29, l.name, 17, b.w - 12, 19, FAINT, false); c.text(mid, b.y + 69, "\u2013", 26, FAINT);
      words(c, mid - 16, b.y + 99, "The comma no longer has it", 13, b.w - 44, 15, FAINT, false);
      star(c, b.x + b.w - 22, b.y + 99, 10, true, PANEL);
      continue;
    }
    if (l.item < 0) {
      c.box(b.x, b.y, b.w, b.h, b.r, KEY);
      words(c, mid, b.y + 46, l.name, 21, b.w - 16, 25, WHITE, true);
      char t[24]; snprintf(t, sizeof t, l.count == 1 ? "%d setting" : "%d settings", l.count);
      c.text(mid, b.y + 94, t, 17, {190, 200, 212}, false);
      continue;
    }
    const Menu::Item& i = menu.items[(size_t)l.item];
    const std::string why = i.shown() ? i.why : "Not in use right now";
    const bool can = why.empty(), wait = menu.busy(i.key), sw = i.kind == Menu::Item::TOGGLE;
    const float v = menu.value(i);
    c.box(b.x, b.y, b.w, b.h, b.r, can ? KEY : PANEL);
    words(c, mid, b.y + 29, i.name, 17, b.w - 12, 19, can ? SOFT : FAINT, false);
    const std::string says = wait ? "sending\u2026" : menu.says(i, v);
    fit(c, mid, b.y + 69, says, 26, b.w - 14, wait ? AMBER : !can ? FAINT : says == "Off" ? Rgb{160, 172, 184} : sw ? GREEN : WHITE, true, MIDDLE, 0.6f);
    const float low = b.y + 99;
    const int choices = sw ? 2 : (int)i.options.size();
    if (!can) words(c, mid - 16, low, why, 13, b.w - 44, 15, AMBER, false);
    else if (i.restarts) fit(c, b.x + 84, low, "restarts openpilot", 14, 102, AMBER, false, MIDDLE, 0.7f);
    else if (choices > 1 && choices < 7) dots(c, mid - (choices > 5 ? 6 : 0), low, choices, std::isnan(v) ? -1 : (int)lroundf(v));
    if (can && !i.locks.empty()) lock(c, b.x + 20, low, {150, 165, 184}, KEY);
    star(c, b.x + b.w - 22, low, 10, starred(i.key) != stars.end(), can ? KEY : PANEL);
  }
  if (all.empty() && page != 0) c.text(LEFT_ + WIDTH / 2, 184, "Nothing here for this truck", 22, FAINT, false);
}

bool Settings::commaButton(int page, float x, float y, Box& b) const {
  const int k = cellAt(x, y);
  if (k < 0 || notThere()) return false;
  const auto all = lines(page);
  const int n = cell(page, k, all);
  b = n >= 0 && all[(size_t)n].item != -1 && onStar(k, x, y) ? starBox(k) : cellBox(k);
  return n != NONE;
}

void Settings::tapComma(int page, float x, float y) {
  if (const char* why = notThere()) { note = why; return; }
  const int k = cellAt(x, y);
  if (k < 0) return;
  Place& p = places[page];
  const auto all = lines(page);
  const int n = cell(page, k, all);
  if (n == NONE) return;
  if (n == BACK) { back(page); return; }
  if (n == MORE) { p.sheet = (p.sheet + 1) % sheets(page); return; }
  const Line& l = all[(size_t)n];
  if (l.item == GONE) {
    if (onStar(k, x, y)) { stars.erase(stars.begin() + l.count); save(); } else note = "The comma no longer has it: tap its star to take it off";
    return;
  }
  if (l.item < 0) {
    p.before[inside(page)] = p.sheet; p.sheet = 0;
    (page == 2 && p.section.empty() ? p.section : p.group) = l.name;
    return;
  }
  const Menu::Item& i = menu.items[(size_t)l.item];
  if (onStar(k, x, y)) {
    if (const auto at = starred(i.key); at != stars.end()) stars.erase(at);
    else if (stars.size() >= FAVORITES) { note = "Favorites is full: take a star off first"; return; }
    else stars.push_back({i.key, i.name});
    save();
    return;
  }
  if (!i.shown()) { note = "The comma isn't using that one right now"; return; }
  if (!i.why.empty()) { tell(i.why); return; }
  if (const char* why = pinProblem(pinIs)) { note = why; return; }
  if (menu.busy(i.key)) return;
  if (i.kind == Menu::Item::TOGGLE && !i.restarts && i.key != "OffroadMode") { menu.change({{i.key, menu.value(i) != 0 ? 0.0f : 1.0f}}); return; }
  picked = i.key; draft = std::clamp(menu.value(i), i.lo, i.kind == Menu::Item::NUMBER ? i.hi : 1e6f); question = PICK;
}

// ===== picking a value =====
static const float PICK_Y = 112, PICK_H = 196;
static Box closeBox() { return {1332, 14, 132, 62, 12}; }
static int choices(const Menu::Item& i) { return i.kind == Menu::Item::TOGGLE ? 2 : (int)i.options.size(); }
static Box choiceBox(int k, int n) {
  const int across = n <= 4 ? std::max(1, n) : n <= 15 ? 5 : 8, down = (n + across - 1) / across;
  const float w = (872.0f - (across - 1) * 8) / across, h = (PICK_H - (down - 1) * 8.0f) / down;
  return {LEFT_ + 8 + k % across * (w + 8), PICK_Y + k / across * (h + 8), w, h, 12};
}
static bool wide(const Menu::Item& i) { return (i.hi - i.lo) / i.step > 24; }  // then there are bigger steps too
static Box stepBox(int k) {  // -10, -1, +1, +10 and save
  if (k == 4) return {LEFT_ + 8, PICK_Y + 106, 872, 90, 12};
  static const float at[4] = {0, 148, 588, 736};
  return {LEFT_ + 8 + at[k], PICK_Y, 136, 98, 12};
}
static bool in(const Box& b, float x, float y) { return x >= b.x - 4 && x <= b.x + b.w + 4 && y >= b.y - 4 && y <= b.y + b.h + 4; }

int Settings::pickAt(float x, float y, Box& b) const {  // -2 nothing, -1 close, else the choice or the step
  const Menu::Item* i = menu.find(picked.c_str());
  if (in(b = closeBox(), x, y)) return -1;
  if (!i) return -2;
  if (i->kind == Menu::Item::NUMBER) { for (int k = 0; k < 5; k++) if (in(b = stepBox(k), x, y) && (wide(*i) || (k != 0 && k != 3))) return k; }
  else for (int k = 0; k < choices(*i); k++) if (in(b = choiceBox(k, choices(*i)), x, y)) return k;
  return -2;
}

void Settings::drawPick(Canvas& c) const {
  c.box(LEFT_, 4, WIDTH, 312, 18, {24, 30, 38});
  const Box shut = closeBox();
  c.box(shut.x, shut.y, shut.w, shut.h, shut.r, KEY); c.text(shut.x + shut.w / 2, shut.y + shut.h / 2, "Cancel", 24, WHITE);
  const Menu::Item* i = menu.find(picked.c_str());
  if (!i || !i->shown()) { c.text(LEFT_ + 20, 34, "The comma took this one away", 24, WHITE, true, LEFT); return; }
  fit(c, LEFT_ + 20, 30, i->name, 24, i->locks.empty() ? 700 : 400, WHITE);
  // what it is, on two lines
  std::string left = i->about; float y = 60;
  if (i->restarts) { c.text(LEFT_ + 20, y, "openpilot restarts when you change this", 17, AMBER, true, LEFT); y += 24; }
  for (; y < 90 && !left.empty(); y += 23) {
    size_t cut = left.size();
    if (y < 80) while (cut != std::string::npos && cut && Canvas::width(left.substr(0, cut).c_str(), 16, false) > 715) cut = left.rfind(' ', cut - 1);
    if (cut == std::string::npos || !cut) cut = left.size();
    fit(c, LEFT_ + 20, y, left.substr(0, cut), 16, 715, FAINT, false, LEFT, 1);
    left = cut < left.size() ? left.substr(cut + 1) : "";
  }
  if (!i->locks.empty()) {
    const std::string s = "While driving: " + i->locks;
    lock(c, LEFT_ + WIDTH - 160 - Canvas::width(s.c_str(), 15, false) - 16, 28, {150, 165, 184}, {24, 30, 38});
    c.text(LEFT_ + WIDTH - 160, 30, s.c_str(), 15, FAINT, false, RIGHT);
  }
  const float now = menu.value(*i);
  if (i->kind != Menu::Item::NUMBER) {
    const int n = choices(*i);
    for (int k = 0; k < n; k++) {
      const Box b = choiceBox(k, n);
      const bool on = (int)lroundf(now) == k;
      c.box(b.x, b.y, b.w, b.h, b.r, on ? ACCENT : KEY);
      fit(c, b.x + b.w / 2, b.y + b.h / 2, menu.says(*i, (float)k), n <= 4 ? 26 : 21, b.w - 12, on ? BLACK : WHITE, true, MIDDLE);
    }
    return;
  }
  for (int k = 0; k < 4; k++) {
    if (!wide(*i) && (k == 0 || k == 3)) continue;
    const Box b = stepBox(k);
    const float x = b.x + b.w / 2, m = b.y + b.h / 2;
    c.box(b.x, b.y, b.w, b.h, b.r, KEY);
    if (k == 1 || k == 2) { c.box(x - 20, m - 4, 40, 8, 3, WHITE); if (k == 2) c.box(x - 4, m - 20, 8, 40, 3, WHITE); }
    else { char t[24]; snprintf(t, sizeof t, "%s%.*f", k ? "+" : "\u2212", i->places, i->step * 10); c.text(x, m, t, 26, WHITE); }
  }
  c.text(LEFT_ + 8 + 436, PICK_Y + 49, menu.says(*i, draft).c_str(), 46, WHITE);
  const Box s = stepBox(4);
  const bool other = fabsf(draft - now) > i->step / 4;
  c.box(s.x, s.y, s.w, s.h, s.r, other ? ACCENT : KEY); c.text(s.x + s.w / 2, s.y + s.h / 2, other ? "Save" : "No change", 27, other ? BLACK : FAINT);
}

void Settings::tapPick(float x, float y) {
  Box b;
  const int k = pickAt(x, y, b);
  if (k == -2) return;
  const Menu::Item* i = menu.find(picked.c_str());
  if (k == -1 || !i || !i->shown()) { forget(); return; }
  if (i->kind == Menu::Item::NUMBER && k < 4) {
    static const int by[4] = {-10, -1, 1, 10};
    const float n = roundf((draft - i->lo) / i->step) + (float)by[k];
    draft = std::clamp(i->lo + n * i->step, i->lo, i->hi);
    return;
  }
  const float to = i->kind == Menu::Item::NUMBER ? draft : (float)k;
  if (!i->why.empty()) tell(i->why);
  else if (fabsf(to - menu.value(*i)) > (i->kind == Menu::Item::NUMBER ? i->step / 4 : 0.1f)) menu.change({{picked, to}});
  forget();
}
