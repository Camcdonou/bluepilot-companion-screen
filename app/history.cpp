#include "history.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

static const Rgb CYAN{70, 200, 255}, VIOLET{180, 145, 255}, GRAY{170, 182, 196};

static std::string words(const char* format, ...) {
  char t[80];
  va_list a; va_start(a, format); vsnprintf(t, sizeof t, format, a); va_end(a);
  return t;
}
static std::string over(int v) { return v > 0 ? words("+%d", v) : v < 0 ? words("\u2212%d", -v) : "0"; }

void History::say(float at, Rgb c, const char* format, ...) {
  char t[80];
  va_list a; va_start(a, format); vsnprintf(t, sizeof t, format, a); va_end(a);
  lines.push_front({at, c, t});
  if (lines.size() > 40) lines.pop_back();
}

History::Entry& History::add(const Drive& d, int kind, Rgb c, const std::string& title, const std::string& why, float from, float to) {
  entries.push_front({kind, c, d.clock, d.clock, title, why, from, to});
  added++;
  if (entries.size() > 400) entries.pop_back();
  return entries.front();
}
History::Entry* History::going(int kind) {
  for (Entry& e : entries) if (e.open && (e.kind == kind || (kind == Drive::STEADY && e.kind < YOU))) return &e;
  return nullptr;
}

void History::pressed(const Drive& d, const char* what) {
  char t[80];
  if (d.automatic) snprintf(t, sizeof t, "%s|%s%d over|%.0f mph", what, d.offset > 0 ? "+" : "", d.offset, d.wanted());
  else snprintf(t, sizeof t, "%s|my speed|%d mph", what, d.set);
  presses.push_front({d.clock, WHITE, t});
  if (presses.size() > 20) presses.pop_back();

  if (!strcmp(what, "AUTO")) {
    if (d.automatic) add(d, YOU, VIOLET, "You turned AUTO on", "It follows the speed limit"); else add(d, YOU, VIOLET, "You turned AUTO off", words("Staying at your %d", d.set));
    automatic = d.automatic;
    return;
  }
  Entry* e = !entries.empty() && entries.front().kind == YOU && entries.front().title.compare(0, 8, "You set ") == 0 && d.clock - entries.front().until < 6 ? &entries.front() : nullptr;
  if (!e) { e = &add(d, YOU, VIOLET, "", "", wanted); offsetFirst = offset; setFirst = set; }  // a few taps in a row are one
  e->until = d.clock; e->to = d.wanted();
  if (d.automatic) { e->title = "You set " + over(d.offset); e->why = "It was " + over(offsetFirst); if (d.limit <= 0) e->from = e->to = 0; }
  else { e->title = words("You set %d", d.set); e->why = setFirst > 0 ? words("It was %d", setFirst) : ""; }
  wanted = d.wanted(); offset = d.offset; set = d.set;
}

void History::slowdown(const Drive& d) {
  Entry* now = going(Drive::STEADY);
  if (now && d.why != now->kind && (d.clock - now->until > 2.5f || d.why != Drive::STEADY)) {  // for a shorter while it is still the same one
    now->open = false;
    if (now->kind == Drive::CURVE) now->why = words("A-ICBM took it at %.0f", now->low); else if (now->kind == Drive::MODEL_SLOWS) now->why = words("The model wanted %.0f", now->low);
    say(d.clock, AMBER, now->kind == Drive::CURVE ? "Curve, %.0f to %.0f" : now->kind == Drive::CAR ? "Slower car, %.0f to %.0f" : "Road ahead, %.0f to %.0f", now->from, now->to);
    if (now->kind == Drive::CURVE) curves++; else if (now->kind == Drive::CAR) cars++;
    now = nullptr;
  }
  if (d.why == Drive::STEADY) return;
  if (!now) {
    now = &add(d, d.why, d.why == Drive::CURVE ? AMBER : d.why == Drive::CAR ? CYAN : BLUE, d.why == Drive::CURVE ? "Curve" : d.why == Drive::CAR ? "Slower car ahead" : "Slowed for the road", "", d.mph, d.mph);
    now->open = true; now->low = 999;
  }
  now->until = d.clock; now->to = std::min(now->to, d.mph);
  if (d.why == Drive::CURVE) { if (d.bends) now->title = d.bends > 0 ? "Curve to the right" : "Curve to the left"; now->low = std::min(now->low, d.target); now->why = words("A-ICBM slows to %.0f for it", d.target); }
  else if (d.why == Drive::CAR) { if (d.leadMph > 0 && d.leadMph < now->low) { now->low = d.leadMph; now->why = words("It was doing %.0f", d.leadMph); } }
  else { now->low = std::min(now->low, d.target); now->why = words("The model wants %.0f", d.target); }
}

void History::others(const Drive& d) {
  if (d.limit > 0 && (int)d.limit != limit) {
    if (limit > 0) {
      say(d.clock, BLUE, "Speed limit %d to %.0f", limit, d.limit);
      const bool goes = d.automatic && d.engaged && !d.paused && !d.off;
      add(d, LIMIT, ACCENT, words("Speed limit %.0f", d.limit), goes ? "" : !d.engaged ? "Cruise was off" : d.paused || d.off ? "A-ICBM wasn't on" : "AUTO was off", goes ? wanted : 0, 0);
      limitAt = goes ? d.clock : -99;
    }
    limit = (int)d.limit;
  }
  if (d.clock - limitAt < 4) for (Entry& e : entries) if (e.kind == LIMIT) {  // your amount can change with it, a moment later
    e.to = d.wanted();
    e.why = std::string(e.to > e.from ? "Sped up to " : e.to < e.from ? "Slowed to " : "Kept to ") + (d.offset ? "your " + over(d.offset) : "the limit");
    break;
  }
  if (fresh) { paused = d.paused; off = d.off; engaged = d.engaged; }
  if (d.paused != paused) {
    paused = d.paused; say(d.clock, paused ? RED : GREEN, paused ? "A-ICBM paused" : "A-ICBM going again");
    if (paused) add(d, PAUSE, RED, "A-ICBM paused", "It left your speed alone").open = true;
    else if (Entry* e = going(PAUSE)) { e->open = false; const int s = std::max(1, (int)(d.clock - e->at)); e->title = s < 60 ? words("Paused for %d sec", s) : words("Paused for %d min", (s + 30) / 60); }
    else add(d, PAUSE, GREEN, "A-ICBM going again");
  }
  if (d.off != off) { off = d.off; add(d, SWITCH, off ? RED : GREEN, off ? "A-ICBM turned off" : "A-ICBM turned on", "On the comma"); }
  if (d.engaged != engaged) {
    engaged = d.engaged;
    if (engaged) add(d, CRUISE, GREEN, "Cruise on"); else add(d, CRUISE, GRAY, "Cruise off", d.truck.braking == 1 ? "You braked" : "");
  }
}

void History::look(const Drive& d, float dt) {
  float psi = 0, rest = 0;
  const int low = d.truck.lowTire(psi, rest);
  const char* open = d.mph > 3 || (warn.id & 16) ? d.truck.opened() : nullptr;  // stopping doesn't close it
  Warning found;
  static const char* const where[4] = {"front left", "front right", "rear left", "rear right"};
  for (int i = 0; i < 6; i++) {
    const bool bad = i < 4 ? i == low : i == 4 ? open != nullptr : commaHot;
    const float was = badFor[i];
    badFor[i] = bad ? was + dt : 0;
    if (!bad) { if (was > 0) hidden &= ~(1 << i); continue; }  // the next time it is told again
    if (badFor[i] < 3) continue;
    Warning w{1 << i, i < 4 ? words("Low %s tire", where[i]) : i == 4 ? words("%s is open", open) : "Comma is getting hot", i < 4 ? words("%.0f psi. The others: %.0f", psi, rest) : i == 4 ? "Stop and close it when you can" : words("%.0f\u00b0C. At %.0f it stops driving", commaIs, commaStops)};
    if (was < 3) { say(d.clock, AMBER, "%s", w.title.c_str()); add(d, WARN, AMBER, w.title, i == 4 ? "" : w.text); }
    if (!(hidden & w.id) && !found.id) found = w;
  }
  warn = found;
}

void History::step(const Drive& d) {
  const float dt = d.clock - last;
  last = d.clock;
  if (d.mode != mode) {
    if (d.mode == Drive::LIVE) say(d.clock, GREEN, "Comma connected"); else if (d.mode == Drive::LOST) { say(d.clock, RED, "Lost the comma"); add(d, LINK, RED, d.answers ? "A-ICBM went quiet" : "Lost the comma", "").open = true; }
    if (d.mode == Drive::LIVE) if (Entry* e = going(LINK)) { e->open = false; e->why = words("It was gone for %.0f sec", d.clock - e->at); }
    mode = d.mode;
  }
  if (!d.numbers() || d.reverse) {
    wasAlong = d.along; fresh = true; limit = 0; limitAt = -99; warn = Warning(); pushes.clear();
    for (Entry& e : entries) if (e.kind != LINK) e.open = false;
    return;
  }
  const double went = (d.along - wasAlong) / 1609.344; wasAlong = d.along;
  miles += went; seconds += dt;
  if (d.cruising()) driven += dt;
  if (d.mpg > 0) mpg = d.mpg;
  const Drive::Power runs = d.power();
  if (runs != Drive::UNKNOWN) { milesKnown += went; if (d.truck.rpm <= 300) milesElectric += went; }
  if (std::isfinite(d.truck.wheelKw)) { slowingKnown = true; if (d.truck.wheelKw < 0 && d.mph > 1) wonBack -= d.truck.wheelKw * dt / 3600; }
  if (d.clock >= nextMoment) {
    nextMoment = d.clock + 0.5f;
    moments.push_back({d.mph, std::isfinite(d.modelMph) ? d.modelMph : 0, d.cruising() ? d.target : 0});
    if (moments.size() > 60) moments.pop_front();
  }
  if (d.clock >= nextPower) { nextPower = d.clock + 1; power.push_back((uint8_t)runs); if (power.size() > SECONDS) power.pop_front(); }
  if (!std::isfinite(d.truck.faster) || !std::isfinite(d.truck.left)) pushes.clear();
  else if (d.clock >= nextPush) { nextPush = d.clock + 0.05f; pushes.push_back({-d.truck.left, d.truck.faster}); if (pushes.size() > 30) pushes.pop_front(); }

  slowdown(d);
  others(d);
  look(d, dt);
  fresh = false;
  wanted = d.wanted(); offset = d.offset; set = d.set; automatic = d.automatic;
}
