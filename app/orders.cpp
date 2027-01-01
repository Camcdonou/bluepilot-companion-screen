#include "orders.h"

static const float SETTLE = 0.5f;   // after the last tap on plus or minus: shorter, and slow tapping goes out in pieces
static const float ANSWER = 3;      // the server's answer
static const float CONFIRM = 4;     // A-ICBM looks for it itself: ten times a second, once with an older aicbm_link.py

bool Orders::busy() const { return any(want) || any(sent); }

void Orders::ask(What what, int value, bool now) {
  if (what == PAUSE && value) { clear(want); clear(sent); }
  if (what == AUTO) { want[OFFSET].reset(); want[SPEED].reset(); }  // they were for how it was before
  want[what] = value;
  sendAt = clock + (!now && (what == OFFSET || what == SPEED) ? SETTLE : 0);
}

int Orders::due(std::string& f, bool& setting) {
  if (!any(want) || any(sent) || clock < sendAt) return 0;
  f.clear();
  seq = 0; giveUp = clock + ANSWER;
  setting = viaRoad = want[OFFSET] && !roadKey.empty();
  if (viaRoad) {  // by itself, and anything else after it
    f = "\"ver\":\"" + ver + "\",\"key\":\"" + roadKey + "\",\"value\":" + std::to_string(*want[OFFSET]);
    sent[OFFSET] = want[OFFSET]; want[OFFSET].reset();
    return ++last;
  }
  const auto add = [&](const std::string& s) { f += (f.empty() ? "" : ",") + s; };
  if (want[OFFSET]) add("\"autospeed_offset_mph\":" + std::to_string(*want[OFFSET]));
  if (want[SPEED]) add("\"cruise_mph\":" + std::to_string(*want[SPEED]));
  if (want[AUTO]) add(std::string("\"features\":{\"autospeed\":") + (*want[AUTO] ? "true}" : "false}"));
  if (want[PAUSE]) add(std::string("\"paused\":") + (*want[PAUSE] ? "true" : "false"));
  for (int i = 0; i < KINDS; i++) { sent[i] = want[i]; want[i].reset(); }
  return ++last;
}

void Orders::answered(int id, int code, const Json& body) {
  if (id != last || !any(sent)) return;  // about something that was given up
  if (viaRoad && code == 200) { seq = 1; giveUp = clock + CONFIRM; return; }  // saved; now A-ICBM has to pick it up
  if (viaRoad && code == 409 && !body["error"].text.empty()) { fail(body["error"].text); return; }
  if (code == 202 && body["seq"].kind == Json::NUMBER) { seq = body["seq"].number; giveUp = clock + CONFIRM; return; }
  fail(code == 403 ? "The comma didn't take the PIN" : code == 429 ? "Too many wrong PINs: wait a minute" : code ? "The comma didn't take that" : "The comma didn't answer: check the number");
}

void Orders::hear(const Json& answer) {
  if (viaRoad) {
    if (seq && sent[OFFSET] && answer["state"]["auto_speed"]["offset_mph"].value() == (float)*sent[OFFSET]) clear(sent);
    return;
  }
  const Json& said = answer["state"]["control"]["last"];
  if (!any(sent) || !seq || said["seq"].kind != Json::NUMBER || said["seq"].number < seq) return;
  const bool other = said["seq"].number > seq;  // someone else asked for something since, so this one's answer is gone
  clear(sent);
  if (other) return;
  for (const Json& r : said["rejected"].list) {
    const std::string& why = r["why"].text;
    const auto has = [&](const char* w) { return why.find(w) != std::string::npos; };
    note = has("cruise is on") ? (std::string) "First turn cruise off or stop, then try again" : has("paused") ? "A-ICBM is paused" : has("disabled") ? "A-ICBM is turned off"
         : has("dashcam") ? "A-ICBM is only watching right now" : has("restart") ? "AUTO is off in the comma's settings" : has("floor") || has("max") ? "That speed is out of range" : has("street") ? "Your street and highway amounts are on: try that again" : why.empty() ? "A-ICBM said no" : "A-ICBM said no: " + why;
  }
}

void Orders::show(Drive& d) const {
  for (const Set* s : {&sent, &want}) {
    if ((*s)[OFFSET]) d.offset = *(*s)[OFFSET];
    if ((*s)[SPEED]) d.set = *(*s)[SPEED];
    if ((*s)[AUTO]) d.automatic = *(*s)[AUTO];
    if ((*s)[PAUSE]) d.paused = *(*s)[PAUSE];
  }
}

void Orders::step(float dt, bool live) {
  clock += dt;
  if (!live) {
    if (busy()) note = "Lost the comma: that may not have worked";
    clear(want); clear(sent);
  } else if (any(sent) && clock > giveUp) fail(seq ? "A-ICBM didn't confirm: check the number" : "The comma didn't answer: check the number");
}

static const float STEADY_FOR = 2;  // A-ICBM itself takes a new limit after 1.5 s; a wrong one can flash by
static const float AGAIN = 10;      // when it didn't work
static const int TRIES = 3;         // on one stretch of road

bool Preset::step(Drive& d, float dt, bool busy, bool roads, bool may, int& kept) {
  if (d.mode != Drive::LIVE) { asked = false; zone = -1; return false; }
  if (roads) { asked = false; held = UNSEEN; d.preset = d.presetOf(d.offset); return false; }
  const int z = d.limitUsed > 0 ? d.zone() : -1;
  if (z != zone) { zone = z; zoneFor = wait = 0; tries = 0; }
  zoneFor += dt; wait -= dt;
  if (busy) return false;

  const int is = d.offsetSaid;
  if (asked && is == amount) { kept = slot; held = is; asked = false; }  // even when it came through late
  if (is != held) {  // changed somewhere else, or we just started: then the kept one counts if this can be it
    bool same = held == UNSEEN && kept == BY_HAND;
    for (int i = 0; i < Drive::ZONES; i++) same |= held == UNSEEN && kept >= 0 && Drive::amount(i, kept) == is;
    if (!same) kept = d.presetOf(is);
    held = is;
  }
  d.preset = kept;
  if (!may || kept < 0 || zone < 0 || zoneFor < STEADY_FOR || wait > 0 || tries >= TRIES || Drive::amount(zone, kept) == is) return false;
  tries++; wait = AGAIN;
  d.offset = Drive::amount(zone, kept);
  tapped(d);
  return true;
}
