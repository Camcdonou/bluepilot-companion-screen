// Updates, under Setup: which versions Tina gets, and the button for one. tina-update does the work and says how it goes.
#include <cstdio>

#include "settings.h"

static const Rgb PANEL{24, 30, 38}, FAINT{150, 162, 176};
static const Box CLOSE{1324, 14, 140, 70, 12}, GO{1064, 214, 392, 90, 14};
static Box channelBox(int k) { return {604 + k * 222.0f, 214, 214, 90, 14}; }
static bool in(const Box& b, float x, float y) { return x >= b.x - 4 && x <= b.x + b.w + 4 && y >= b.y - 4 && y <= b.y + b.h + 4; }

void Update::read(const std::string& line) {
  static const char* const names[] = {"", "checking", "nothing", "none", "ready", "getting", "installing", "restarting", "trying", "done", "failed"};
  const size_t a = line.find(' ');
  const std::string word = line.substr(0, a);
  state = UNKNOWN; version.clear(); more.clear();
  for (int i = 1; i <= FAILED; i++) if (word == names[i]) state = (State)i;
  if (a == std::string::npos || state == UNKNOWN) return;
  if (state == FAILED) { more = line.substr(a + 1); return; }
  const size_t b = line.find(' ', a + 1);
  version = line.substr(a + 1, b == std::string::npos ? b : b - a - 1);
  if (b != std::string::npos) more = line.substr(b + 1);
}
bool Update::older(const std::string& than) const {
  int a[3], b[3];
  if (sscanf(version.c_str(), "%d.%d.%d", a, a + 1, a + 2) != 3 || sscanf(than.c_str(), "%d.%d.%d", b, b + 1, b + 2) != 3) return false;
  for (int i = 0; i < 3; i++) if (a[i] != b[i]) return a[i] < b[i];
  return false;
}

const char* Settings::updateKey() const {
  if (update.busy()) return nullptr;
  if (!homeThere) return atHome ? nullptr : "Switch to Home";
  switch (update.state) {
    case Update::READY: return update.older(version) ? "Go back" : "Update";
    case Update::FAILED: return "Try again";
    case Update::CHECKING: return nullptr;
    default: return "Check now";
  }
}

void Settings::updateTile(Canvas& c) const {
  char t[40]; Rgb k = WHITE;
  snprintf(t, sizeof t, "%s", version.c_str());
  if (update.state == Update::GETTING) { snprintf(t, sizeof t, "Getting it, %d%%", atoi(update.more.c_str())); k = TEAL; }
  else if (update.busy()) { snprintf(t, sizeof t, update.state == Update::TRYING ? "Trying it out" : "Installing"); k = TEAL; }
  else if (update.state == Update::READY && !update.older(version)) { snprintf(t, sizeof t, "%s is ready", update.version.c_str()); k = TEAL; }
  else if (update.state == Update::FAILED) { snprintf(t, sizeof t, "Didn't work"); k = AMBER; }
  tile(c, cellBox(6), "Updates", t, k);
}

void Settings::drawUpdates(Canvas& c) const {
  c.box(584, 4, 888, 312, 18, PANEL);
  c.text(604, 34, "Updates", 24, WHITE, true, LEFT);
  c.text(604, 66, ("You have " + version).c_str(), 18, SOFT, false, LEFT);
  c.box(CLOSE.x, CLOSE.y, CLOSE.w, CLOSE.h, CLOSE.r, KEY); c.text(CLOSE.x + CLOSE.w / 2, CLOSE.y + CLOSE.h / 2, "Close", 25, WHITE);

  const bool dev = get("updates") == 1;
  const std::string& v = update.version;
  std::string big, small; Rgb k = WHITE; float part = -1;
  switch (update.state) {
    case Update::GETTING: part = (float)atof(update.more.c_str()) / 100; big = "Downloading " + v + ", " + std::to_string(atoi(update.more.c_str())) + "%"; small = "You can close this. It goes on where it was if it gets cut off."; break;
    case Update::INSTALLING: big = "Installing " + v; small = "Tina restarts by itself in about a minute."; break;
    case Update::RESTARTING: big = "Restarting into " + v; small = "Back in about 11 seconds."; break;
    case Update::TRYING: big = "Trying out " + v; small = "It stays once the picture and Wi-Fi have worked for a minute."; break;
    default:
      if (!homeThere) {
        big = atHome ? "Looking for your home Wi-Fi" : "Updates come over your home Wi-Fi";
        small = atHome ? "Updates need it." : "The comma can't join Tina until you switch back to Hotspot.";
        if (update.state == Update::FAILED) { big = update.more; k = AMBER; }
        break;
      }
      switch (update.state) {
        case Update::READY:
          if (update.older(version)) { big = std::string("The newest ") + (dev ? "Dev" : "Stable") + " is older: " + v; small = "Going back keeps your settings."; }
          else {
            big = v + " is ready"; k = TEAL;
            const size_t gap = update.more.find(' ');  // how many MB, and what's new
            small = gap != std::string::npos && gap + 1 < update.more.size() ? update.more.substr(gap + 1) : update.more.substr(0, gap) + " MB to download. Tina restarts after that.";
          }
          break;
        case Update::NONE: big = "You're up to date"; small = dev ? "This is the newest Dev version." : "This is the newest Stable version."; k = GREEN; break;
        case Update::NOTHING: big = dev ? "No Dev version is out yet" : "No Stable version is out yet"; small = "Tina keeps what it has."; break;
        case Update::DONE: big = "Updated to " + v; small = "Everything works, so it stays."; k = GREEN; break;
        case Update::FAILED: big = update.more; small = "You still have " + version + "."; k = AMBER; break;
        case Update::CHECKING: big = "Looking for updates"; break;
        default: big = "Not checked yet"; break;
      }
  }
  fit(c, 604, 120, big, 34, 852, k, true, LEFT, 0.5f);
  if (part >= 0) { c.box(604, 178, 852, 16, 8, KEY); if (part > 0) c.box(604, 178, std::max(16.0f, 852 * std::min(1.0f, part)), 16, 8, TEAL); }
  fit(c, 604, 158, small, 20, 852, SOFT, false, LEFT, 0.6f);

  static const char* const what[2][2] = {{"Stable", "Tried on drives first"}, {"Dev", "Newest, can have bugs"}};
  for (int i = 0; i < 2; i++) {
    const Box b = channelBox(i); const bool on = i == (dev ? 1 : 0);
    c.box(b.x, b.y, b.w, b.h, b.r, on ? TEAL : KEY);
    c.text(b.x + b.w / 2, b.y + 33, what[i][0], 26, on ? BLACK : WHITE); c.text(b.x + b.w / 2, b.y + 65, what[i][1], 17, on ? BLACK : SOFT, false);
  }
  if (const char* key = updateKey()) { c.box(GO.x, GO.y, GO.w, GO.h, GO.r, TEAL); c.text(GO.x + GO.w / 2, GO.y + GO.h / 2, key, 30, BLACK); }
  else { c.box(GO.x, GO.y, GO.w, GO.h, GO.r, KEY); c.text(GO.x + GO.w / 2, GO.y + GO.h / 2, "Please wait", 26, FAINT); }
}

bool Settings::updateButton(float x, float y, Box& b) const {
  if (in(CLOSE, x, y)) { b = CLOSE; return true; }
  if (in(GO, x, y)) { b = GO; return updateKey(); }
  for (int i = 0; i < 2; i++) if (in(channelBox(i), x, y)) { b = channelBox(i); return !update.busy(); }
  return false;
}

void Settings::tapUpdates(float x, float y) {
  if (in(CLOSE, x, y)) { question = NOTHING; return; }
  const char* const key = updateKey();
  if (in(GO, x, y) && key) {
    if (!homeThere) { wifiAsked = 1; return; }
    if (update.state != Update::READY) { updateAsked = "look"; update.state = Update::CHECKING; return; }
    if (rolling) { note = "Park first: Tina goes dark for a moment"; return; }
    updateAsked = "get"; update.state = Update::GETTING; update.more = "0";
    return;
  }
  for (int i = 0; i < 2; i++) if (in(channelBox(i), x, y)) {
    if (update.busy()) { note = "Wait until this one is done"; return; }
    if (at("updates").value == i) return;
    at("updates").value = i; save();
    if (homeThere) { updateAsked = "look"; update.state = Update::CHECKING; } else if (update.state != Update::FAILED) update.state = Update::UNKNOWN;
  }
}
