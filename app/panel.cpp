#include "panel.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "road.h"

static const float STEP = 89.6f, KEY_W = 82, HALF = 158;  // a key every 89.6 columns, in two rows
enum Key { MINUS, NUMBER, PLUS, AUTO, PAUSE, FIRST, MENU = FIRST + 4, KEYS_ };

static int keyAt(float x, float y) {
  if (x < 0 || x >= KEYS) return -1;
  return (y < HALF ? 0 : FIRST) + std::min(4, (int)((x - 4) / STEP));
}

static const float SPAN = WIDE - KEYS;
static const int TILES = 580, UNDER_TABS = 58;  // the part of the settings that moves
static const float CLOSES = 15;  // seconds without a touch, while moving

Panel::Panel(Drive& d, History& h, Settings& s) : drive(d), history(h), settings(s), viewPages(VIEWS), settingPages(Settings::PAGES) {}

void Panel::Slider::step(float dt, bool held_) {
  if (held_) return;
  for (int i = 0; i < 4; i++) { speed += ((goal - at) * 260 - speed * 30) * dt / 4; at += speed * dt / 4; }
  if (fabsf(goal - at) < 0.0006f && fabsf(speed) < 0.01f) { at = (float)goal; speed = 0; }
}
void Panel::Slider::let(float enough) {
  const float to = at + speed * 0.22f - goal;
  goal = std::clamp(goal + (to > enough ? 1 : to < -enough ? -1 : 0), 0, pages - 1);
}

void Panel::toView(int g, int row) {
  group = g; views.at = (float)(views.goal = g); views.speed = 0;
  rows = {ROWS[g]}; rows.at = (float)(rows.goal = row);
}
void Panel::settle() {
  if (fabsf(views.at - group) > 0.999f) { group = std::clamp((int)lroundf(views.at), 0, GROUPS - 1); rows = {ROWS[group]}; }  // out of sight: it starts at its first again
  if (const bool now = history.miles > 0.2; now != drove) { drove = now; if (group == 2) { rows.goal = 0; if (rows.at > 0.5f) rows.at = 0; } }
}

static float listEnd(const History& h) { return std::max(0.0f, h.entries.size() * ENTRY - 6 - LIST); }
void Panel::scrollBy(float dt) {
  if (view() != WHY && !(group == 0 && rows.at > 2)) { scroll = scrollSpeed = 0; listed = history.added; return; }  // the latest again, for the next time
  if (history.added < listed) scroll = 0;  // another drive
  else if (scroll > 0.5f) scroll += (history.added - listed) * ENTRY;  // stays with what is being read
  listed = history.added;
  if (dragging && way == LIST_) return;
  scroll += scrollSpeed * dt; scrollSpeed *= expf(-dt * 2.6f);
  if (fabsf(scrollSpeed) < 8) scrollSpeed = 0;
  if (const float to = std::clamp(scroll, 0.0f, listEnd(history)); to != scroll) {  // past an end: back
    scrollSpeed *= expf(-dt * 24); scroll += (to - scroll) * (1 - expf(-dt * 14));
    if (fabsf(to - scroll) < 0.4f) { scroll = to; scrollSpeed = 0; }
  }
}

void Panel::down(float x, float y) {
  if (waking < WAKE_LASTS - WAKE_FADES) { waking = WAKE_LASTS - WAKE_FADES; return; }
  touched = clock;
  if (simple()) {  // one button, or two; anywhere else does nothing
    held = -1; press = {}; press.x = x; press.y = y;
    const bool warned = history.warning().id && !inReverse;
    const Box& b = warned ? GOT_IT : MORE;
    if (!inReverse && x > b.x - 30 && x < b.x + b.w + 30 && y > b.y - 24 && y < b.y + b.h + 24) { press.box = b; press.on = press.down = true; }
    return;
  }
  if (const Drive::Alert::Level l = alerts.now().level; l == Drive::Alert::ALL || (l >= Drive::Alert::LOUD && x >= KEYS)) { held = -1; press = {}; return; }  // what is under it can't be seen
  held = keyAt(x, y);
  press = {};
  press.x = x; press.y = y;
  if (held >= 0 && held != NUMBER) {
    const bool low = held >= FIRST;
    press.box = {8 + (low ? held - FIRST : held) * STEP, low ? HALF + 4 : 8, KEY_W, low ? 150 : HALF - 12, 16};
    press.on = press.down = true;
  } else if (held < 0 && open) press.on = press.down = settings.buttonAt((int)lroundf(sets.at), x, y, press.box);
  press.asking = settings.asking();
  if (held == PAUSE && !drive.sunny) { more = false; return; }  // the key says Simple then
  if (held == PAUSE && flagKey() >= 0) {
    if (!drive.numbers()) told("These wake up when the comma is there"); else if (!settings.flags.tap(drive)) told("Still saving the last one"); else settings.flagged();
    return;
  }
  if (held >= 0 && held != NUMBER && held != MENU) if (const char* why = cannot(held)) { told(why); return; }
  if (held < 0) {
    finger = true; dragging = false; swipe = 0; fromX = lastX = x; fromY = y; way = SIDEWAYS; fromAt = open ? sets.at : views.at; lastMoved = clock;
    scrollSpeed = 0;  // a finger stops the list
    return;
  }
  static const char* const names[] = {"\u2212", "", "+", "AUTO", "Pause"};
  switch (held) {
    case MINUS: drive.plus(-1); break;
    case PLUS: drive.plus(1); break;
    case AUTO: drive.toggleAuto(); break;
    case PAUSE: drive.togglePause(); break;
    case MENU:
      open = !open;
      return;
    case NUMBER: return;
    default: drive.pick(held - FIRST);
  }
  if (drive.mode == Drive::LIVE) {
    if (held == PAUSE) orders.ask(Orders::PAUSE, drive.paused);
    else if (held == AUTO) orders.ask(Orders::AUTO, drive.automatic);
    else if (drive.automatic) { orders.ask(Orders::OFFSET, drive.offset, held >= FIRST); preset.tapped(drive); }
    else orders.ask(Orders::SPEED, drive.set, held >= FIRST);
  }
  if (held != PAUSE) history.pressed(drive, held < FIRST ? names[held] : "Shortcut");
}

void Panel::talk(Link& link, float dt) {
  pin = settings.pinIs = link.pin();
  Link::Reply r;
  std::string fields;
  if (link.reply(Link::CONTROL, r)) orders.answered(r.id, r.code, r.body);
  orders.step(dt, drive.mode == Drive::LIVE);
  if (link.reply(Link::ROAD, r)) orders.answered(r.id, r.code, r.body);
  bool setting = false;
  const float mode = settings.menu.value("AicbmAutospeedOffsetMode");  // NAN: the comma hasn't said yet
  const int was = settings.preset;
  if (preset.step(drive, dt, orders.busy(), mode == 1, mode == 0 && pin == Link::RIGHT && drive.automatic && !drive.paused && !drive.off, settings.preset)) orders.ask(Orders::OFFSET, drive.offset);
  if (settings.preset != was) settings.save();
  orders.road(mode == 1 ? drive.limitUsed >= 55 ? "AicbmAutospeedOffsetHighway" : "AicbmAutospeedOffsetStreet" : "", settings.menu.version());
  if (const int id = orders.due(fields, setting)) { printf("asks %s\n", fields.c_str()); link.send(setting ? Link::ROAD : Link::CONTROL, id, fields, settings.pin); }
  orders.show(drive);

  Menu& m = settings.menu;
  Json j;
  link.closely(open && settings.commaOpen());
  if (link.takeMachine(j)) settings.machine.hear(j);
  if (settings.btBookmarkAsked) {
    settings.btBookmarkAsked = false;
    if (drive.mode == Drive::LIVE) { link.bookmark(); markAsked = true; } else told("Bookmarks work while driving");
  }
  if (settings.flags.markAsked) { settings.flags.markAsked = markAsked = false; link.bookmark(); }
  if (const int mark = link.takeMark()) {
    settings.flags.marked(mark > 0);
    if (markAsked) { markAsked = false; told(mark > 0 ? "Drive moment bookmarked" : "The comma didn't take the bookmark"); }
  }
  link.watch(open);
  if (link.takeMenu(j)) { if (!settings.asking()) settings.forget(); m.read(j); }
  if (link.takeValues(j)) m.hear(j);
  if (link.reply(Link::SETTINGS, r)) m.answered(r.id, r.code, r.body);
  const bool there = link.settingsOnline();
  if (!there && m.known()) m.lost();
  if (const int id = m.due(fields)) { printf("sets %s\n", fields.c_str()); link.send(Link::SETTINGS, id, fields, settings.pin); }
  settings.where = !there ? Settings::AWAY : m.known() ? Settings::THERE : link.hasMenu() ? Settings::ASKING : Settings::NO_MENU;
  if (!m.note.empty()) { told(m.note, 4); m.note.clear(); }
  if (settings.note) { told(settings.note, 3); settings.note = nullptr; }
}

const char* Panel::cannot(int key) const {
  if (drive.mode == Drive::DEMO) return nullptr;
  if (drive.mode != Drive::LIVE) return "These wake up when the comma is there";
  if (drive.nativeOnly) return "A-ICBM keys need the optional comma add-on";
  if (!drive.sunny) return "sunnypilot is turned off";
  if (const char* why = pinProblem(pin)) return why;
  if (drive.off) return "A-ICBM is turned off";
  if (key == PAUSE || key == AUTO) return nullptr;
  if (drive.paused) return "A-ICBM is paused: tap PAUSED to go on";
  if (!drive.automatic && !drive.set && key < FIRST) return "Set a cruise speed first";
  return nullptr;
}

void Panel::move(float x, float y) {
  if (!finger || (open && settings.asking())) return;
  if (open && settings.listing((int)lroundf(sets.at))) { swipe = x - fromX; if (fabsf(swipe) > 14) press.on = false; return; }  // a list turns its own sheets
  const bool list = !open && view() == WHY;
  if (!dragging && std::max(fabsf(x - fromX), open ? 0 : fabsf(y - fromY)) > 14) {
    way = open || fabsf(x - fromX) >= fabsf(y - fromY) ? SIDEWAYS : list && (y < fromY || scroll > 0.5f) ? LIST_ : UPDOWN;
    dragging = true; press.on = false;
    if (way == UPDOWN && views.at != (float)views.goal) { views.at = (float)views.goal; views.speed = 0; settle(); }  // never both ways at once
    if (!open && way != UPDOWN && rows.at != (float)rows.goal) { rows.at = (float)rows.goal; rows.speed = 0; }
    fromX = x; fromY = y; fromAt = open ? sets.at : way == UPDOWN ? rows.at : views.at; scrollFrom = scroll; lastX = way == SIDEWAYS ? x : y; lastMoved = clock;
  }
  if (!dragging) return;
  const float dt = clock - lastMoved;
  if (way == LIST_) {
    scroll = scrollFrom - (y - fromY);
    const float end = listEnd(history);
    if (scroll < 0) scroll *= 0.35f;
    if (scroll > end) scroll = end + (scroll - end) * 0.35f;
    if (dt > 0.004f) { scrollSpeed += (-(y - lastX) / dt - scrollSpeed) * 0.6f; lastX = y; lastMoved = clock; }
    return;
  }
  Slider& s = open ? sets : way == UPDOWN ? rows : views;
  const float span = open ? WIDE - TILES : way == UPDOWN ? TALL : SPAN, now = way == UPDOWN ? y : x;
  s.at = fromAt - (now - (way == UPDOWN ? fromY : fromX)) / span;
  const float end = (float)(s.pages - 1);
  if (s.at < 0) s.at *= 0.35f;
  if (s.at > end) s.at = end + (s.at - end) * 0.35f;
  if (dt > 0.004f) { s.speed += (-(now - lastX) / span / dt - s.speed) * 0.6f; lastX = now; lastMoved = clock; }
}

void Panel::up() {
  if (plain) {
    const bool on = press.on && press.down;
    held = -1; touched = clock; press.down = false;
    if (on && press.box.x == GOT_IT.x) { history.hide(); plainAge = 1e9f; } else if (on) more = true;
    return;
  }
  held = -1; touched = clock; press.down = false;
  if (!finger) return;
  finger = false;
  Slider& s = open ? sets : way == UPDOWN ? rows : views;
  if (dragging) {
    dragging = false;
    const bool rested = clock - lastMoved > 0.12f;
    if (way == LIST_) { if (rested) scrollSpeed = 0; return; }
    if (rested) s.speed = 0;
    s.let(!open && way == UPDOWN ? 0.16f : 0.5f);  // the strip isn't tall: a short one is enough
    return;
  }
  if (!open) {  // a tap on the message: a warning goes away, any other shows the whole story
    if ((view() == ROAD || view() == MAP) && fromRoad() < 0.01f && !inReverse && drive.mode != Drive::LOOKING && reason > 0.5f && fromX > reasonX() - 8 && fromY < 150) {
      if (why.kind == WARNING) { history.hide(); shownFor = READING; } else rows.goal = WHY;
    }
    return;
  }
  if (const int tab = Settings::tabAt(fromX, fromY); tab >= 0 && !settings.asking()) { settings.closeList(); for (Page& p : settingPages) p.age = 1e9f; openPage(tab); return; }
  const int page = (int)lroundf(s.at);
  const bool swiped = fabsf(swipe) > 14 && settings.listing(page) && !settings.asking();
  if (swiped && fabsf(swipe) > 50) settings.turn(page, swipe < 0 ? 1 : -1);
  if (swiped || settings.tap(page, fromX, fromY)) {
    std::copy_n(settingPages[page].c.px.get(), (size_t)WIDE * TALL, before.px.get());
    blendPage = page; blend = 0; glide = 0;
    for (Page& p : settingPages) p.age = 1e9f;
  }
  if (settings.closeAfterUpdate) { settings.closeAfterUpdate = false; open = false; }
  if (settings.note) { told(settings.note, 3); settings.note = nullptr; }
}

void Panel::openPage(int page) {
  const int was = std::clamp((int)lroundf(sets.at), 0, Settings::PAGES - 1);
  sets.at = (float)(sets.goal = page); sets.speed = 0;
  if (was == page) return;
  press.on = false;  // the light that glides there shows it
  std::copy_n(settingPages[was].c.px.get(), (size_t)WIDE * TALL, before.px.get());
  blendPage = page; blend = 0; glide = page > was ? 1 : -1;
}

std::string Panel::where() const {
  char t[60]; snprintf(t, sizeof t, "%s %d, auto %d, offset %d, set %d, paused %d", simple() ? "simple, view" : open ? "settings" : "view", open ? sets.goal : viewAt(views.goal, views.goal == group ? rows.goal : 0, drove), drive.automatic, drive.offset, drive.set, drive.paused);
  return t;
}

static const char* signedText(int v, char (&t)[16]) {
  snprintf(t, sizeof t, v > 0 ? "+%d" : v < 0 ? "\u2212%d" : "0", abs(v));
  return t;
}

int Panel::flagKey() const {  // while A-ICBM is paused this key has to start it again
  if (!settings.get("flag") || !drive.sunny || drive.paused) return -1;
  return settings.flags.saving() ? 1 + (int)(settings.flags.done() * 30) : 0;
}

static void flagIcon(Canvas& c, float x, float y, Rgb k) {
  c.box(x - 15, y - 22, 5, 46, 2, k);
  const float cloth[4][2] = {{x - 10, y - 20}, {x + 18, y - 20}, {x + 18, y + 4}, {x - 10, y + 4}};
  c.quad(cloth, k);
}

void Panel::drawKeys(Canvas& c, bool onlyMenu) {
  if (onlyMenu) c.box(8 + 4 * STEP - 2, HALF + 2, KEY_W + 4, 154, 0, BLACK); else c.fill(0, KEYS, BLACK);
  char t[24], n[16];
  const bool known = drive.numbers();
  const Rgb tone = drive.automatic ? TEAL : BLUE;
  const auto key = [&](int k, Rgb face, float line = 0, Rgb edge = WHITE) {
    const bool low = k >= FIRST;
    const float x = 8 + (low ? k - FIRST : k) * STEP, y = low ? HALF + 4 : 8, h = low ? 150 : HALF - 12;
    c.box(x, y, KEY_W, h, 16, face, 1, line, edge, k == MINUS ? 't' : k == FIRST ? 'b' : 0);
    return x + KEY_W / 2;
  };
  float x = 0;
  if (!onlyMenu) {
    for (const int k : {MINUS, PLUS}) {
      x = key(k, KEY);
      c.box(x - 22, 76, 44, 10, 5, WHITE);
      if (k == PLUS) c.box(x - 5, 59, 10, 44, 5, WHITE);
    }
    const float mid = 8 + STEP + KEY_W / 2;
    if (!known) c.text(mid, 80, "\u2013", 48, EDGE);
    else if (drive.automatic) {
      c.text(mid, 66, signedText(drive.offset, n), 48, TEAL);
      if (drive.limit > 0) snprintf(t, sizeof t, "over %.0f", drive.limit); else snprintf(t, sizeof t, "no limit");
      c.text(mid, 114, orders.busy() ? "sending\u2026" : t, 17, orders.busy() ? AMBER : WHITE, false);
    } else {
      if (drive.set > 0) snprintf(t, sizeof t, "%d", drive.set); else snprintf(t, sizeof t, "\u2013");
      c.text(mid, 66, t, 48, WHITE); c.text(mid, 114, orders.busy() ? "sending\u2026" : "my speed", 17, orders.busy() ? AMBER : WHITE, false);
    }
    // AUTO is lit when it is on and dark when it is off
    const bool lit = known && drive.automatic;
    x = lit ? key(AUTO, TEAL) : key(AUTO, {12, 16, 22}, 3, EDGE);
    c.text(x, 68, "AUTO", 26, lit ? BLACK : Rgb{170, 180, 192});
    c.box(x - 23, 100, 46, 10, 5, lit ? BLACK : Rgb{46, 54, 64});
    if (!drive.sunny) { x = key(PAUSE, {228, 234, 240}); c.text(x, 68, "Simple", 23, BLACK); c.text(x, 104, "screen", 17, BLACK, false); }
    else if (drive.paused) { x = key(PAUSE, RED); c.text(x, 64, "PAUSED", 19, WHITE); c.text(x, 104, "tap to go", 16, WHITE, false); }
    else if (const int f = flagKey(); f > 0) {
      x = key(PAUSE, AMBER); flagIcon(c, x, 60, BLACK); c.text(x, 104, "Saving", 20, BLACK);
      c.box(x - 30, 124, 60, 8, 4, {150, 98, 10}); c.box(x - 30, 124, std::max(8, f * 2 - 2), 8, 4, BLACK);
    } else if (!f) { x = key(PAUSE, KEY); flagIcon(c, x, 62, WHITE); c.text(x, 116, "Flag", 21, WHITE); }
    else { x = key(PAUSE, KEY); c.box(x - 17, 42, 11, 42, 3, WHITE); c.box(x + 6, 42, 11, 42, 3, WHITE); c.text(x, 116, "Pause", 21, WHITE); }

    int v[4]; drive.shortcuts(v);
    const int on = known ? drive.chosen() : -1;
    for (int i = 0; i < 4; i++) {
      x = key(FIRST + i, DARK, i == on ? 5 : 2, i == on ? tone : EDGE);
      if (!known) snprintf(n, sizeof n, "\u2013"); else if (drive.automatic) signedText(v[i], n); else snprintf(n, sizeof n, "%d", v[i]);
      c.text(x, 237, n, 40, i == on && drive.automatic ? TEAL : Rgb{232, 236, 242});  // blue is too dark to read: white in a blue frame
    }
  }
  if (open) {  // the same key takes you back
    x = key(MENU, {228, 234, 240});
    for (int k = -1; k <= 1; k += 2) c.line(x - 16, 222 - 16 * k, x + 16, 222 + 16 * k, 6, {16, 22, 30});
    c.text(x, 276, "Close", 21, {16, 22, 30});
  } else {
    x = key(MENU, KEY);
    for (int i = 0; i < 3; i++) c.box(x - 20, 217 + i * 17, 40, 5, 2, WHITE);
  }
}

static void speedSign(Canvas& c, float x, float y, float limit) {
  const float h = 122, w = h * 0.8f;
  c.box(x, y, w, h, h * 0.09f, WHITE);
  c.box(x + 4, y + 4, w - 8, h - 8, h * 0.06f, WHITE, 1, 2.6f, BLACK);
  c.text(x + w / 2, y + h * 0.19f, "SPEED", 16.5f, BLACK); c.text(x + w / 2, y + h * 0.34f, "LIMIT", 16.5f, BLACK);
  char t[8]; if (limit > 0) snprintf(t, sizeof t, "%.0f", limit); else snprintf(t, sizeof t, "\u2013");
  c.text(x + w / 2, y + h * 0.68f, t, h * 0.52f, BLACK);
}

void Panel::drawNumbers(Canvas& c) {
  char t[40];
  const Rgb card{10, 14, 18}, tone = drive.why != Drive::STEADY ? AMBER : drive.automatic ? TEAL : WHITE;
  const float shade = 0.72f - 0.34f * drive.night;
  c.box(464, 150, 136, 146, 14, card, shade);  // as tall as the target on the other side
  const bool known = drive.numbers();
  if (known) snprintf(t, sizeof t, "%.0f", drive.mph); else snprintf(t, sizeof t, "\u2013");
  c.text(532, 206, t, drive.mph < 99.5f ? 104 : 72, WHITE); c.text(532, 273, "mph", 23, SOFT, false);

  if (blockedR < 0.5f) {  // the red light would hide them
  speedSign(c, 1236, 174, drive.limit);
  c.box(1344, 150, 124, 146, 14, card, shade);
  if (!drive.cruising()) {
    c.text(1406, 200, "\u2013", 86, SOFT); c.text(1406, 254, "A-ICBM", 21, WHITE);
    c.text(1406, 278, !known ? "no comma" : drive.off ? "is off" : drive.paused ? "paused" : "cruise off", 19, known && (drive.off || drive.paused) ? RED : SOFT, false);
  }
  else { snprintf(t, sizeof t, "%.0f", drive.target); c.text(1406, 200, t, 86, tone); c.text(1406, 254, "A-ICBM", 21, WHITE); c.text(1406, 278, "target", 19, SOFT, false); }
  }

  if (reason > 0.02f) {
    const float x = reasonX(), w = 1468 - x, y = 8 - (1 - reason) * 24;
    c.box(x, y, w, 134, 14, card, (shade + 0.12f) * reason);
    c.box(x, y + 16, 5, 102, 2.5f, why.colour, reason);
    c.text(x + 20, y + 29, why.title, 35, why.colour, true, LEFT, reason);
    c.text(x + 20, y + 71, why.one, 24, WHITE, false, LEFT, reason); c.text(x + 20, y + 106, why.two, 24, why.kind == WARNING ? SOFT : WHITE, false, LEFT, reason);
  }
}

float Panel::reasonX() const {
  return 1468 - 36 - std::max({260.0f, Canvas::width(why.title, 35), Canvas::width(why.one, 24, false), Canvas::width(why.two, 24, false)});
}

bool Panel::explain(float dt) {
  Reason r;
  news(r, dt);
  shownFor += dt;
  const bool showing = why.kind != NOTHING;
  if (r.kind && r.kind == why.kind) {  // the same one goes on
    r.want = why.want; r.least = std::min(why.least, drive.target > 0 ? drive.target : 999);
    why = r;
    return true;
  }
  const bool over_ = why.kind == GONE || why.kind == WARNING || why.kind == OFF || why.kind == PAUSED || why.kind == SAYS || why.kind == LANE_ || why.kind == FLAGGED || why.kind == NOTICE;  // these aren't true any more when they end
  if (showing && !over_ && shownFor < READING && r.urgent <= why.urgent) {  // time to read it, told as what it was
    if (why.kind == CURVE || why.kind == CAR || why.kind == ROAD_) {
      snprintf(why.title, sizeof why.title, why.kind == CURVE ? "Slowed for a curve" : why.kind == CAR ? "Slower car ahead" : "Slowed for the road");
      snprintf(why.one, sizeof why.one, "A-ICBM asked for %.0f", why.least); snprintf(why.two, sizeof why.two, "That's over now");
    }
    return true;
  }
  if (!r.kind) { if (showing && reason < 0.02f) why.kind = NOTHING; if (showing) shownFor = READING; return false; }  // it fades away as it was
  why = r; why.want = drive.wanted(); why.least = drive.target > 0 ? drive.target : 999; shownFor = 0;
  return true;
}

void Panel::says(Reason& r, const Drive::Alert& a) const {  // BluePilot's words: a long title goes on below
  std::string one = a.title, two = a.detail;
  if (const size_t colon = one.find(": "); one.size() > 24 && two.empty() && colon != std::string::npos) { two = one.substr(colon + 2); one.resize(colon); }
  if (one.size() > 26) if (const size_t at = one.rfind(' ', 24); at != std::string::npos) { two = one.substr(at + 1) + (two.empty() ? "" : ". " + two); one.resize(at); }
  std::string three;
  if (two.size() > 34) if (const size_t at = two.rfind(' ', 34); at != std::string::npos) { three = two.substr(at + 1); two.resize(at); }
  r.colour = a.amber ? AMBER : TEAL; r.kind = SAYS; r.urgent = a.amber ? 4 : 2;
  snprintf(r.title, sizeof r.title, "%s", one.c_str()); snprintf(r.one, sizeof r.one, "%s", two.c_str()); snprintf(r.two, sizeof r.two, "%s", three.c_str());
}

void Panel::news(Reason& r, float dt) {
  const float want = drive.wanted();
  if (drive.mode == Drive::LOST) {
    r.colour = RED; r.kind = GONE; r.urgent = 5; limitNew = 0; limitWas = -1;
    snprintf(r.title, sizeof r.title, drive.answers ? "A-ICBM went quiet" : "Lost the comma");
    snprintf(r.one, sizeof r.one, "Nothing for %.0f sec", drive.away); snprintf(r.two, sizeof r.two, "Watch the truck's own dash");
    return;
  }
  if (!drive.numbers()) return;
  if (drive.limit != limitWas) { if (limitWas > 0 && drive.limit > 0) limitNew = READING; limitWas = drive.limit; }
  limitNew = std::max(0.0f, limitNew - dt);
  const History::Warning& w = history.warning();
  const Drive::Alert& a = drive.alert;
  if (a.level == Drive::Alert::CARD && a.amber) { says(r, a); }
  else if (drive.laneTo && !drive.laneBlocked) {
    r.colour = TEAL; r.kind = LANE_; r.urgent = 4;
    const char* to = drive.laneTo > 0 ? "right" : "left";
    snprintf(r.title, sizeof r.title, "Changing lanes");
    if (drive.laneWaits) { snprintf(r.one, sizeof r.one, "Steer %s to start", to); snprintf(r.two, sizeof r.two, "Once it's safe"); } else snprintf(r.one, sizeof r.one, "Moving %s", to);
  } else if (drive.laneBlocked) {  // the red side says it
  } else if (w.id) {
    r.kind = WARNING; r.urgent = 4;
    snprintf(r.title, sizeof r.title, "%s", w.title.c_str()); snprintf(r.one, sizeof r.one, "%s", w.text.c_str()); snprintf(r.two, sizeof r.two, "Tap to hide");
  } else if (settings.flags.told() > 0) {
    r.colour = AMBER; r.kind = FLAGGED; r.urgent = 3;
    snprintf(r.title, sizeof r.title, "Flagged"); snprintf(r.one, sizeof r.one, "%s", settings.flags.all.front().line().c_str()); snprintf(r.two, sizeof r.two, "%s", settings.flags.kept());
  } else if (drive.off) {
    r.colour = RED; r.kind = OFF; r.urgent = 3;
    snprintf(r.title, sizeof r.title, "A-ICBM is off");
    snprintf(r.one, sizeof r.one, "It won't change your speed"); snprintf(r.two, sizeof r.two, "It's turned off on the comma");
  } else if (drive.paused) {
    r.colour = RED; r.kind = PAUSED; r.urgent = 3;
    snprintf(r.title, sizeof r.title, "A-ICBM paused");
    snprintf(r.one, sizeof r.one, "It won't change your speed"); snprintf(r.two, sizeof r.two, "Tap PAUSED to start again");
  } else if (drive.notice) {
    const bool light = drive.notice == Drive::GREEN_LIGHT;
    r.colour = GREEN; r.kind = NOTICE; r.urgent = 2;
    snprintf(r.title, sizeof r.title, light ? "Green light" : "Car ahead left"); snprintf(r.one, sizeof r.one, light ? "Look before you go" : "The car in front has pulled away");
  } else if (a.level == Drive::Alert::CARD) { says(r, a);
  } else if (drive.why == Drive::CURVE) {
    r.kind = CURVE; r.urgent = 2;
    const char* side = drive.bends > 0 ? "right" : "left";
    if (!(drive.curveIn <= 0.5f)) {  // or not known
      snprintf(r.title, sizeof r.title, "Curve ahead");
      if (drive.curveIn > 0.5f && drive.bends) snprintf(r.one, sizeof r.one, "Bends %s in %.0f sec", side, ceilf(drive.curveIn)); else snprintf(r.one, sizeof r.one, "Too far to see yet");
      snprintf(r.two, sizeof r.two, "Slowing from %.0f to %.0f", want, drive.target);
    } else {
      snprintf(r.title, sizeof r.title, "In the curve");
      snprintf(r.one, sizeof r.one, "Taking it at %.0f", drive.target); snprintf(r.two, sizeof r.two, "Back to %.0f after it", want);
    }
  } else if (drive.why == Drive::CAR) {
    r.kind = CAR; r.urgent = 2;
    snprintf(r.title, sizeof r.title, "Slower car ahead");
    if (std::isfinite(drive.leadMph) && drive.leadSeconds > 0) snprintf(r.one, sizeof r.one, "Doing %.0f, %.1f sec away", drive.leadMph, drive.leadSeconds);
    else snprintf(r.one, sizeof r.one, "Holding with it at %.0f", drive.target);
    snprintf(r.two, sizeof r.two, "Back to %.0f when it clears", want);
  } else if (drive.why == Drive::MODEL_SLOWS) {
    r.kind = ROAD_; r.urgent = 2;
    snprintf(r.title, sizeof r.title, "Slowing for the road");
    snprintf(r.one, sizeof r.one, "The model wants %.0f", drive.target); snprintf(r.two, sizeof r.two, "Back to %.0f after it", want);
  } else if (drive.bendMph && drive.bendIn > 15 && drive.mph > drive.bendMph + 4) {  // further than the camera can see
    r.colour = TEAL; r.kind = SHARP; r.urgent = 1;
    snprintf(r.title, sizeof r.title, "Sharp %s coming", drive.bendRight ? "right" : "left");
    snprintf(r.one, sizeof r.one, "In %.0f ft", roundf(drive.bendIn * 3.28084f / 100) * 100); snprintf(r.two, sizeof r.two, "Good for about %d", drive.bendMph);
  } else if (drive.nextLimit && drive.nextLimitIn > 15 && drive.nextLimitIn < 400) {
    char n[16]; r.colour = TEAL; r.kind = NEXT; r.urgent = 1;
    snprintf(r.title, sizeof r.title, "%d ahead", drive.nextLimit);
    snprintf(r.one, sizeof r.one, "In %.0f ft", roundf(drive.nextLimitIn * 3.28084f / 100) * 100);
    if (drive.automatic && drive.offset) snprintf(r.two, sizeof r.two, "%d with your %s", drive.nextLimit + drive.offset, signedText(drive.offset, n)); else snprintf(r.two, sizeof r.two, "It's %.0f now", drive.limit);
    if (!drive.limit) snprintf(r.two, sizeof r.two, "The next speed limit");
  } else if (limitNew > 0 && drive.engaged) {
    char n[16]; r.colour = TEAL; r.kind = LIMIT; r.urgent = 1;
    snprintf(r.title, sizeof r.title, "Speed limit %.0f", drive.limit);
    if (!drive.automatic) { snprintf(r.one, sizeof r.one, "AUTO is off"); snprintf(r.two, sizeof r.two, "Staying at your %d", drive.set); }
    else {
      snprintf(r.one, sizeof r.one, "%s to %.0f", drive.mph > want + 1 ? "Slowing" : drive.mph < want - 1 ? "Speeding up" : "Holding", want);
      if (drive.offset) snprintf(r.two, sizeof r.two, "That's your %s over it", signedText(drive.offset, n)); else snprintf(r.two, sizeof r.two, "Right at the limit");
      if (drive.offset < 0) snprintf(r.two, sizeof r.two, "That's your %s under it", signedText(-drive.offset, n) + 1);
    }
  }
}

void Panel::drawRoadView(Canvas& c, bool onMap) {
  const float roadNight = drive.night;
  if (onMap) drive.night = mapNight;  // the cards on it go along
  const float free_ = (1 - reason) * (1 - std::max(blockedL, blockedR));  // the corner, for the card of who is behind
  const float taken = reason > 0.02f ? reasonX() - 10 : tail.lift() * free_ > 0.02f ? Behind::CARD.x - 10 : WIDE;
  if (onMap) map.draw(c, drive, KEYS, taken); else drawRoad(c, drive, tail, KEYS);
  // someone beside: light from that edge of the road, never over the keys
  c.x0 = KEYS;
  if (blockedL > 0.02f) drawBlocked(c, -1, blockedL, laneFor);
  if (blockedR > 0.02f) drawBlocked(c, 1, blockedR, laneFor);
  for (int s = 0; s < 2; s++) {
    const float k = s ? sideR : sideL;
    if (k < 0.02f) continue;
    for (int i = 0; i < 290; i++) {
      uint32_t* p = c.column(s ? c.w - 1 - i : KEYS + i);
      for (int y = 0; y < c.h; y++) {
        const float a = i / 290.0f, b = (y - 160) / 340.0f, r = sqrtf(a * a + b * b);
        const float v = i < 9 ? 1 : r < 1 ? (1 - r) * (1 - r) * 0.8f : 0;
        if (v > 0) p[y] = plus(p[y], {255, 128, 16}, v * k);
      }
    }
    const float one[3] = {1, 1, 1};
    const float w = 151, h = 170, x = s ? 1052 : 692;  // slides in from the side the car is on
    c.sprite(picture(s ? "blind_right" : "blind_left"), x - w / 2 + (s ? 1 : -1) * (1 - k) * 60, 150 - h / 2, w, h, one, BLACK, 0, k);
  }
  drawNumbers(c);
  tail.drawCard(c, free_);
  float at = 478;
  if (!drive.street.empty()) {
    const float w = std::min(520.0f, Canvas::width(drive.street.c_str(), 25)) + 40;
    c.box(at, 12, w, 44, 13, {10, 14, 18}, 0.72f - 0.3f * drive.night); c.text(at + w / 2, 34, drive.street.c_str(), 25, WHITE);
    at += w + 10;
  }
  if (drive.mode == Drive::DEMO) { c.box(at, 17, 92, 34, 10, AMBER); c.text(at + 46, 34, "DEMO", 21, BLACK); at += 102; }
  const auto chip = [&](const std::string& s, Rgb k) {  // the message goes before them
    const float w = Canvas::width(s.c_str(), 23) + 30;
    if (at + w > std::min(taken, 1460.0f)) return;
    c.box(at, 12, w, 44, 13, {10, 14, 18}, 0.72f - 0.3f * drive.night); c.text(at + w / 2, 34, s.c_str(), 23, k);
    at += w + 10;
  };
  const Truck& t = drive.truck;
  const bool calm = !drive.laneTo;  // a lane change is enough to look at
  if (calm && std::isfinite(t.outside)) { char s[16]; snprintf(s, sizeof s, "%d\u00b0F", (int)lroundf(t.outside)); chip(s, t.outside <= 37 ? Rgb{70, 200, 255} : WHITE); }
  if (calm && !t.mode.empty()) chip(t.mode, t.mode == "Eco" ? GREEN : WHITE);
  if (const Drive::Power runs = drive.power(); calm && runs != Drive::UNKNOWN && std::isfinite(t.wheelKw)) {  // how hard it works, up; and what it wins back, down
    const Rgb k = runs == Drive::GAS ? Rgb{255, 140, 66} : runs == Drive::CHARGING ? Rgb{70, 200, 255} : GREEN;
    c.box(608, 150, 58, 146, 14, {10, 14, 18}, 0.72f - 0.34f * drive.night);
    c.box(630, 164, 14, 96, 7, {60, 72, 84});
    const float tall = std::clamp(t.wheelKw, -33.0f, 61.0f);  // a pixel for each kW
    if (fabsf(tall) >= 1) c.box(630, tall > 0 ? 226 - tall : 227, 14, fabsf(tall), std::min(5.0f, fabsf(tall) / 2), k);
    c.box(626, 226, 22, 2, 0, WHITE);
    c.text(637, 278, runs == Drive::GAS ? "Gas" : runs == Drive::CHARGING ? "Back" : "EV", 18, k);
  }
  if (drive.laneTo) drawLaneArrows(c, drive.laneTo, drive.laneBlocked, laneFor);
  viewDots(c, onMap ? MAP : ROAD);
  c.x0 = 0;
  drive.night = roadNight;
}

void Panel::refresh(Page& p, bool settings_, int i, const Health& health) {
  if (settings_) settings.draw(p.c, i, drive, history, health); else if (i == ROAD || i == MAP) drawLooking(p.c, drive, health, cats); else drawView(p.c, i, drive, history, {cats, scroll, drove});
  p.age = 0;
}

bool Panel::drawTiles(Canvas& c, const Health& health) {
  const int near = std::clamp((int)lroundf(sets.at), 0, Settings::PAGES - 1), wide = WIDE - TILES, shift = (int)lroundf(sets.at * wide);
  const bool gliding = blend < 1 && glide && near == blendPage;
  if (settings.asking() || (blend < 1 && !glide) || (!gliding && shift == near * wide && litTab == (float)near)) return false;
  const auto fresh = [&](int i) -> Canvas& { Page& p = settingPages[i]; if (p.age > (raised < 1 ? 3 : 0.25f)) refresh(p, true, i, health); return p.c; };
  Canvas& now = fresh(near);
  std::copy_n(now.column(KEYS), (size_t)(TILES - KEYS) * TALL, c.column(KEYS));  // the numbers stay where they are
  for (int x = TILES; x < WIDE; x++) std::fill_n(c.column(x), TALL, pack(PAPER));
  const int rows = TALL - UNDER_TABS;
  if (gliding) {  // the old tiles go a little to one side and fade, the new ones arrive from the other
    const float out = std::min(1.0f, blend / 0.32f), in = std::clamp((blend - 0.32f) / 0.68f, 0.0f, 1.0f), ease = 1 - (1 - in) * (1 - in) * (1 - in);
    const int a = (int)lroundf(-glide * 46 * out * out), b = (int)lroundf(glide * 64 * (1 - ease));
    const uint32_t ka = (uint32_t)((1 - out) * 256), kb = (uint32_t)(ease * 256), paper = pack(PAPER);
    for (int x = TILES; x < WIDE; x++) {
      uint32_t* p = c.column(x) + UNDER_TABS;
      if (const int from = x - a; ka && from >= TILES && from < WIDE) { const uint32_t* q = before.column(from) + UNDER_TABS; for (int y = 0; y < rows; y++) if (q[y] != paper) p[y] = over(p[y], q[y], ka); }
      if (const int from = x - b; kb && from >= TILES && from < WIDE) { const uint32_t* q = now.column(from) + UNDER_TABS; for (int y = 0; y < rows; y++) if (q[y] != p[y]) p[y] = over(p[y], q[y], kb); }
    }
  } else {
    for (int i = 0; i < Settings::PAGES; i++) {
      const int from = TILES + i * wide - shift;
      if (from <= TILES - wide || from >= WIDE) continue;
      Canvas& page = fresh(i);
      for (int x = std::max(TILES, from); x < std::min((int)WIDE, from + wide); x++) std::copy_n(page.column(x - from + TILES) + UNDER_TABS, rows, c.column(x) + UNDER_TABS);
    }
  }
  Settings::drawTabs(c, litTab);
  return true;
}

// Puts the page or two that are in sight side by side.
void Panel::drawSettings(Canvas& c, const Health& health) {
  if (drawTiles(c, health)) return;
  const int shift = (int)lroundf(sets.at * SPAN);
  for (int i = 0; i < sets.pages; i++) {
    const int from = i * (int)SPAN - shift;  // where its first column goes
    if (from <= -(int)SPAN || from >= (int)SPAN) continue;
    Page& p = settingPages[i];
    if (p.age > (raised < 1 ? 3 : 0.25f)) refresh(p, true, i, health);
    const int a = std::max(0, from), b = std::min((int)SPAN, from + (int)SPAN);
    const uint32_t* in = p.c.column(KEYS + a - from);
    uint32_t* out = c.column(KEYS + a);
    const size_t n = (size_t)(b - a) * TALL;
    if (i == blendPage && blend < 1) {
      const uint32_t* was = before.column(KEYS + a - from); const uint32_t k = (uint32_t)(blend * blend * (3 - 2 * blend) * 256);
      for (size_t q = 0; q < n; q++) out[q] = was[q] == in[q] ? in[q] : over(was[q], in[q], k);
    } else std::copy_n(in, n, out);
  }
  if (shift < 0) c.fill(KEYS, KEYS - shift, BLACK);
  if (const int over_ = shift - (sets.pages - 1) * (int)SPAN; over_ > 0) c.fill(WIDE - over_, WIDE, BLACK);
}

const Canvas& Panel::viewPage(int v, const Health& health) {
  Page& p = viewPages[v];
  if ((v == ROAD || v == MAP) && drive.mode != Drive::LOOKING) { drawRoadView(p.c, v == MAP); return p.c; }
  const bool garage = v == ROAD || v == MAP || v == BEFORE || v == AFTER;
  const float old = garage && cats > 0 && cats < CATS_UP ? 0 : v == WHY ? (scroll != scrollDrawn ? 0 : 0.2f) : v == MOTION || v == POWER ? 0.04f : v == MODEL || v == ROAD || v == MAP ? 0.066f : 0.2f;
  if (p.age > old) { refresh(p, false, v, health); if (v == WHY) scrollDrawn = scroll; }
  return p.c;
}

// The group next to it comes in from the side, or the next view of the same group from above or below; never both.
void Panel::drawViews(Canvas& c, const Health& health) {
  const int shift = (int)lroundf(views.at * SPAN), down = (int)lroundf(rows.at * TALL);
  if (shift == group * (int)SPAN && down != rows.goal * TALL) {
    for (int i = 0; i < rows.pages; i++) {
      const int from = i * TALL - down;
      if (from <= -TALL || from >= TALL) continue;
      Canvas p = viewPage(viewAt(group, i, drove), health);
      const int a = std::max(0, from), b = std::min(TALL, from + TALL);
      for (int x = KEYS; x < WIDE; x++) std::copy_n(p.column(x) + a - from, b - a, c.column(x) + a);
    }
    const int above = -down, below_ = down - (rows.pages - 1) * TALL;
    for (int x = KEYS; x < WIDE; x++) { if (above > 0) std::fill_n(c.column(x), above, 0u); if (below_ > 0) std::fill_n(c.column(x) + TALL - below_, below_, 0u); }
    return;
  }
  for (int i = 0; i < GROUPS; i++) {
    const int from = i * (int)SPAN - shift;
    if (from <= -(int)SPAN || from >= (int)SPAN) continue;
    const int v = viewAt(i, i == group ? rows.goal : 0, drove);
    if ((v == ROAD || v == MAP) && !from && drive.mode != Drive::LOOKING) { drawRoadView(c, v == MAP); continue; }
    Canvas p = viewPage(v, health);
    const int a = std::max(0, from), b = std::min((int)SPAN, from + (int)SPAN);
    std::copy_n(p.column(KEYS + a - from), (size_t)(b - a) * TALL, c.column(KEYS + a));
  }
  if (shift < 0) c.fill(KEYS, KEYS - shift, BLACK);
  if (const int over_ = shift - (GROUPS - 1) * (int)SPAN; over_ > 0) c.fill(WIDE - over_, WIDE, BLACK);
}

// Pushed in, lit up, and a ring that spreads from the finger: like a key on a phone.
void Panel::drawPress(Canvas& c, float dt) {
  if (!press.on) return;
  press.age += dt;
  const bool in = press.down || press.age < 0.09f;  // even the quickest tap is seen
  press.depth += ((in ? 1 : 0) - press.depth) * (1 - expf(-dt * (in ? 45 : 13)));
  const bool onKeys = press.box.x < KEYS;
  if ((!in && press.depth < 0.02f) || (!onKeys && !plain && (!open || press.asking != settings.asking() || fabsf(sets.goal - sets.at) > 0.02f))) { press.on = false; return; }
  const Box& b = press.box;
  const int bx = (int)b.x - 1, by = std::max(0, (int)b.y - 1), bw = (int)ceilf(b.w) + 3, bh = std::min(TALL - by, (int)ceilf(b.h) + 3);
  const float s = 1 - 0.07f * press.depth, mx = b.x + b.w / 2, my = b.y + b.h / 2;
  const float reach = sqrtf(b.w * b.w + b.h * b.h), ring = 14 + reach * std::min(1.0f, press.age / 0.32f), glow = 0.19f * press.depth;
  for (int x = bx; x < bx + bw; x++) std::copy_n(c.column(x) + by, bh, under.column(x) + by);
  const uint32_t* side = under.column(bx);
  const uint32_t around = side[std::min(TALL - 1, by + bh / 2)];  // what the button lies on
  for (int x = bx; x < bx + bw; x++) {
    uint32_t* out = c.column(x);
    const float u = mx + (x + 0.5f - mx) / s - 0.5f;
    const int iu = (int)floorf(u); const uint32_t fu = (uint32_t)((u - iu) * 256);
    for (int y = by; y < by + bh; y++) {
      const float v = my + (y + 0.5f - my) / s - 0.5f;
      const int iv = (int)floorf(v);
      if (iu < bx || iu + 1 >= bx + bw || iv < by || iv + 1 >= by + bh) { out[y] = around; continue; }
      const uint32_t fv = (uint32_t)((v - iv) * 256);
      const uint32_t *l = under.column(iu) + iv, *r = under.column(iu + 1) + iv;
      uint32_t p = over(over(l[0], r[0], fu), over(l[1], r[1], fu), fv);
      const float qx = fabsf(u - mx) - b.w / 2 + b.r, qy = fabsf(v - my) - b.h / 2 + b.r;
      const float edge = (qx > 0 && qy > 0 ? sqrtf(qx * qx + qy * qy) : std::max(qx, qy)) - b.r;
      const float dx = x - press.x, dy = y - press.y, far = sqrtf(dx * dx + dy * dy);
      const float light = std::clamp(0.5f - edge, 0.0f, 1.0f) * (glow * 0.45f + glow * std::clamp((ring - far) / 18, 0.0f, 1.0f));
      if (light > 0) p = over(p, 0xffffff, (uint32_t)(light * 256));
      out[y] = p;
    }
  }
}

// The glass rounds the picture on the right; this does the same where it meets the keys.
static void roundLeft(Canvas& c) {
  const float r = 34;  // as the two rounded keys on the far left
  for (int x = 0; x < (int)r; x++) {
    uint32_t* p = c.column(KEYS + x);
    for (int y = 0; y < (int)r; y++) {
      const float dx = r - x - 0.5f, dy = r - y - 0.5f, in = std::clamp(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0.0f, 1.0f);
      if (in >= 1) continue;
      const uint32_t k = (uint32_t)(in * 256);
      p[y] = over(0, p[y], k); p[TALL - 1 - y] = over(0, p[TALL - 1 - y], k);
    }
  }
}

void Panel::shift(float dt) {
  if (drive.reverse != inReverse) {
    inReverse = drive.reverse;
    if (inReverse) { groupBefore = views.goal; rowBefore = views.goal == group ? rows.goal : 0; open = false; settings.forget(); }  // whatever was on it can wait
    if (inReverse) toView(0, 0); else toView(groupBefore, rowBefore);
    finger = dragging = false;
  }
  back.step(drive, dt); tail.step(drive, dt);
  if (inReverse || drive.mode != Drive::LOST) backing += ((inReverse ? 1 : 0) - backing) * (1 - expf(-dt * 14)); else backing = 0;
  if (fabsf((inReverse ? 1 : 0) - backing) < 0.01f) backing = inReverse;
}

// Which of the two it is. They fade into each other.
void Panel::draw(Canvas& c, float dt, const Health& health) {
  clock += dt;
  if (drive.truck.hour >= 0) { clockRan = true; clockGone = 0; }
  else if (clockRan && (clockGone += dt) > 30) clockRan = more = false;
  if (drive.sunny) more = false;
  if (simple() != plain) {
    std::copy_n(c.px.get(), (size_t)WIDE * TALL, faded.px.get()); fade = 0;
    plain = !plain;
    plainCats = 0; plainAge = 1e9f;
    open = finger = dragging = false; raised = rising = 0; settings.forget();  // what was open belongs to the other
    press.on = false; held = -1;
  }
  settings.flags.step(drive, dt);
  if (drive.mode == Drive::DEMO) settings.machine = Machine(); else settings.machine.step(dt);
  history.hot(settings.machine.nearly, settings.machine.hottest, settings.machine.stops);
  shift(dt);
  if (plain) drawPlain(c, dt); else drawAll(c, dt, health);
  alerts.step(drive, dt);
  if (waking >= WAKE_LASTS - WAKE_FADES && alerts.now().level) {
    drawAlert(c, drive, alerts.now(), alerts.age);
    if (plain && alerts.now().level != Drive::Alert::ALL) c.fill(0, KEYS, BLACK);
  }
  if (fade < 1) {
    fade = std::min(1.0f, fade + dt / 0.3f);
    const uint32_t k = (uint32_t)(fade * 256);
    for (size_t i = 0; i < (size_t)WIDE * TALL; i++) c.px[i] = over(faded.px[i], c.px[i], k);
  }
}

void Panel::drawPlain(Canvas& c, float dt) {
  orders.note.clear(); note = 0;  // nothing here was asked for
  plainCats += std::min(dt, 0.05f); plainAge += dt;
  if (backing < 1) {
    if (plainAge > (plainCats < CATS_UP ? 0 : 0.1f)) { drawSimple(plainPage.c, drive, history, plainCats); plainAge = 0; }
    std::copy_n(plainPage.c.px.get(), (size_t)WIDE * TALL, c.px.get());
  }
  if (backing > 0) {  // the same picture as always, with the time where the keys would be
    Canvas& s = behind;
    if (inReverse) {
      back.draw(s, drive);
      s.fill(0, KEYS, PAPER);
      s.box(8, 8, KEYS - 16, TALL - 16, 16, {17, 22, 29});
      const std::string t = clockText(drive.truck);
      s.text(KEYS / 2.0f, 146, t.c_str(), 130, WHITE); if (drive.truck.hour >= 0) s.text(KEYS / 2.0f, 246, drive.truck.hour < 12 ? "am" : "pm", 32, SOFT, false);
    }
    const uint32_t k = (uint32_t)(backing * 256);
    for (size_t i = 0; i < (size_t)WIDE * TALL; i++) c.px[i] = k == 256 ? s.px[i] : over(c.px[i], s.px[i], k);
  }
  drawPress(c, dt);
}

void Panel::drawAll(Canvas& c, float dt, const Health& health) {
  const auto ease = [&](float& v, bool on) { v += ((on ? 1 : 0) - v) * (1 - expf(-dt * 9)); };
  const bool redL = drive.laneBlocked && drive.laneTo < 0, redR = drive.laneBlocked && drive.laneTo > 0;
  laneFor = drive.laneTo ? laneFor + dt : 0;
  ease(blockedL, redL); ease(blockedR, redR);
  ease(sideL, drive.besideLeft && !redL); ease(sideR, drive.besideRight && !redR);
  const bool says_ = explain(dt), waits = says_ && routine() && tail.lift() > 0.02f;
  ease(reason, says_ && !waits);
  if (waits && reason < 0.02f) shownFor = READING;  // nobody sees it, so nothing has to wait for it either
  if (!orders.note.empty()) { told(orders.note, 4); orders.note.clear(); }
  note = std::max(0.0f, note - dt);
  for (Page& p : viewPages) p.age += dt;
  for (Page& p : settingPages) p.age += dt;
  if (open && !finger && drive.mph > 3 && clock - touched > CLOSES) open = false;
  settings.syncUpdate(health, drive);
  if (settings.autoUpdateOpen() && drive.mode == Drive::LIVE && drive.mph > 0.5f) open = false;
  if (settings.shouldPromptUpdate() && waking >= WAKE_LASTS && !inReverse && !dragging && !finger && (!open || !settings.asking())) {
    if (!open) {
      open = true; sets.at = (float)(sets.goal = 4); sets.speed = 0;
      settings.openUpdateConfirm(true);
    } else {
      openPage(4);
      settings.openUpdateConfirm(false);
    }
    settingPages[4].age = 1e9f;
  }
  views.step(dt, dragging && !open && way == SIDEWAYS); rows.step(dt, dragging && !open && way == UPDOWN); sets.step(dt, dragging && open);
  settle(); scrollBy(dt);
  map.step(drive, dt);
  const int look = settings.get("map");
  const float dark = look == Settings::DARK ? 1 : look == Settings::LIGHT ? 0 : drive.night;
  mapNight = mapNight < 0 ? dark : mapNight + (dark - mapNight) * std::min(1.0f, dt * 6);
  if (fabsf(dark - mapNight) < 0.004f) mapNight = dark;
  for (int i = 0; i < 4; i++) { rising += (((open ? 1 : 0) - raised) * 230 - rising * 29) * dt / 4; raised += rising * dt / 4; }
  if (fabsf((open ? 1 : 0) - raised) < 0.0015f && fabsf(rising) < 0.03f) { raised = open; rising = 0; }
  raised = std::clamp(raised, 0.0f, 1.0f);
  blend = std::min(1.0f, blend + dt / (glide ? 0.26f : 0.16f));
  if (const float to = (float)std::clamp((int)lroundf(sets.at), 0, Settings::PAGES - 1); fabsf(to - litTab) < 0.004f || raised == 0) litTab = to;
  else litTab += (to - litTab) * (1 - expf(-dt * 16));
  keyBlend = std::min(1.0f, keyBlend + dt / 0.18f);
  if (drive.mode == Drive::LOST) lostIt = true; else if (drive.mode == Drive::LIVE || drive.mode == Drive::DEMO) lostIt = false;
  const bool garage = fabsf(views.at - 2) < 0.5f || (fromRoad() < 0.5f && drive.mode == Drive::LOOKING);
  if (!garage) { if (cats > 0) viewPages[ROAD].age = viewPages[MAP].age = viewPages[BEFORE].age = viewPages[AFTER].age = 1e9f; cats = 0; }  // back down, for the next time
  else if (lostIt && fromRoad() < 0.5f) cats = CATS_UP;
  else if (raised < 1 && waking >= WAKE_LASTS - 0.3f) cats += std::min(dt, 0.05f);
  if (ready < VIEWS + Settings::PAGES) {  // one with every picture, from the start
    const int i = ready++;
    if (i >= VIEWS) refresh(settingPages[i - VIEWS], true, i - VIEWS, health); else refresh(viewPages[i], false, i, health);
  }
  if (!open) { settings.forget(); settings.closeList(); }
  if (!open && raised == 0 && !finger) { sets.at = (float)(sets.goal = 0); }  // they start at the favorites

  if (waking < WAKE_LASTS - WAKE_FADES) {  // nothing else is to be seen yet
    drawWaking(c, waking, settings.deviceName);
    waking += std::min(dt, 0.05f);
    return;
  }
  const int cut = (int)lroundf((1 - raised) * TALL);
  const bool only = backing == 1 && fromRoad() < 0.001f;  // nothing of the road is to be seen
  if (cut > 0 && !only) drawViews(c, health);
  if (cut > 0 && backing > 0 && fromRoad() < 0.5f) {
    Canvas& s = behind;
    if (inReverse) {  // on the way out it fades as it was
      back.draw(s, drive);
      if (drive.mode == Drive::DEMO) { s.box(486, 72, 92, 34, 10, AMBER); s.text(532, 89, "DEMO", 21, BLACK); }
    }
    if (only) std::copy_n(s.column(KEYS), (size_t)(WIDE - KEYS) * TALL, c.column(KEYS));
    else {
      const uint32_t k = (uint32_t)(backing * std::max(0.0f, 1 - 2 * fromRoad()) * 256);
      for (size_t i = (size_t)KEYS * TALL; i < (size_t)WIDE * TALL; i++) c.px[i] = over(c.px[i], s.px[i], k);
    }
  }
  if (cut < TALL) {
    Canvas& s = cut > 0 ? below : c;
    drawSettings(s, health);
    if (cut > 0) {  // the settings glide up over the view, which falls back into the dark
      const int back = (int)lroundf(raised * 46);
      uint32_t dark[TALL];
      for (int y = 0; y < cut; y++) dark[y] = (uint32_t)(256 * (1 - 0.6f * raised) * (1 - 0.45f * std::max(0.0f, 1 - (cut - y) / 30.0f)));
      for (int x = KEYS; x < WIDE; x++) {
        uint32_t* p = c.column(x);
        for (int y = 0; y < cut; y++) p[y] = over(0, p[std::min(TALL - 1, y + back)], dark[y]);
        std::copy_n(s.column(x), TALL - cut, p + cut);
      }
    }
  }
  if (note > 0) {
    const float a = std::min(1.0f, note / 0.4f), w = Canvas::width(noteText.c_str(), 19, false) + 48;
    c.box(967 - w / 2, 252, w, 48, 12, {10, 14, 18}, 0.92f * a, 2, EDGE); c.text(967, 276, noteText.c_str(), 19, WHITE, false, MIDDLE, a);
  }
  const int now[12] = {drive.automatic, drive.offset, drive.set, drive.paused, (int)drive.limit * Drive::ZONES + drive.zone(), drive.mode, drive.chosen(), orders.busy(), pin == Link::RIGHT && !drive.off && drive.sunny, drive.sunny, flagKey(), open};
  if (memcmp(now, drawn, sizeof now)) {
    const bool swap = now[11] != drawn[11] || (now[10] < 0) != (drawn[10] < 0) || (now[10] > 0) != (drawn[10] > 0) || now[9] != drawn[9] || now[0] != drawn[0] || now[3] != drawn[3];  // a key that turns into another
    const bool onlyMenu = !memcmp(now, drawn, sizeof now - sizeof now[11]);
    memcpy(drawn, now, sizeof now);
    if (swap) { std::copy_n(keys.px.get(), (size_t)KEYS * TALL, keysBefore.px.get()); keyBlend = 0; }
    drawKeys(keys, onlyMenu);
    if (!onlyMenu && drive.mode != Drive::DEMO && !now[8]) {  // they can't do anything now
      const uint32_t left = drive.mode == Drive::LIVE ? 150 : 90;
      for (int x = 0; x < (drive.sunny && (drive.mode != Drive::LIVE || now[10] < 0) ? KEYS : (int)(8 + 4 * STEP - 4)); x++) {  // but Simple can, and Flag
        uint32_t* p = keys.column(x);
        for (int y = 0; y < (x > 8 + 4 * STEP - 4 ? (int)HALF : TALL); y++) p[y] = over(0, p[y], left);
      }
    }
  }
  if (keyBlend < 1) { const uint32_t k = (uint32_t)(keyBlend * 256); for (size_t i = 0; i < (size_t)KEYS * TALL; i++) c.px[i] = keysBefore.px[i] == keys.px[i] ? keys.px[i] : over(keysBefore.px[i], keys.px[i], k); }
  else std::copy_n(keys.px.get(), (size_t)KEYS * TALL, c.px.get());
  roundLeft(c);
  drawPress(c, dt);
  if (waking < WAKE_LASTS) { drawWaking(c, waking, settings.deviceName); waking += std::min(dt, 0.05f); }
}
