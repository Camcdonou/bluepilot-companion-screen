// Updates, under Setup: which versions Tina gets, confirmation before updating, and live download progress.
#include <cstdio>

#include "settings.h"

static const Rgb PANEL{24, 30, 38}, FAINT{150, 162, 176};
static const Box GO{1064, 214, 392, 90, 14};
static const float ASK_X = 644, ASK_Y = 30, ASK_W = 768, ASK_H = 260, YES_Y = ASK_Y + 158, YES_W = 360;
static Box channelBox(int k) { return {604 + k * 222.0f, 214, 214, 90, 14}; }
static bool in(const Box& b, float x, float y) { return x >= b.x - 4 && x <= b.x + b.w + 4 && y >= b.y - 4 && y <= b.y + b.h + 4; }

static std::string formatSize(long long bytes) {
  char t[24];
  if (bytes >= 1000000) snprintf(t, sizeof t, "%.1f MB", bytes / 1e6);
  else if (bytes >= 1000) snprintf(t, sizeof t, "%.0f KB", bytes / 1e3);
  else snprintf(t, sizeof t, "%lld B", bytes);
  return t;
}

static std::string formatSpeed(long long bps) {
  char t[24];
  if (bps >= 1000000) snprintf(t, sizeof t, "%.1f MB/s", bps / 1e6);
  else if (bps >= 1000) snprintf(t, sizeof t, "%.0f KB/s", bps / 1e3);
  else if (bps > 0) snprintf(t, sizeof t, "%lld B/s", bps);
  else return "";
  return t;
}

void Update::read(const std::string& line) {
  static const char* const names[] = {"", "checking", "nothing", "none", "ready", "getting", "installing", "restarting", "trying", "done", "failed"};
  const size_t a = line.find(' ');
  const std::string word = line.substr(0, a);
  state = UNKNOWN; version.clear(); more.clear(); releaseNote.clear();
  sizeMb = percent = 0; doneBytes = totalBytes = speedBps = 0;
  for (int i = 1; i <= FAILED; i++) if (word == names[i]) state = (State)i;
  if (a == std::string::npos || state == UNKNOWN) return;
  if (state == FAILED) { more = line.substr(a + 1); return; }
  const size_t b = line.find(' ', a + 1);
  version = line.substr(a + 1, b == std::string::npos ? b : b - a - 1);
  if (b != std::string::npos) more = line.substr(b + 1);
  if (state == READY) {
    sizeMb = std::max(0, atoi(more.c_str()));
    const size_t gap = more.find(' ');
    if (gap != std::string::npos && gap + 1 < more.size()) releaseNote = more.substr(gap + 1);
  } else if (state == GETTING) {
    int p = 0; long long done = 0, total = 0, bps = 0;
    const int got = sscanf(more.c_str(), "%d %lld %lld %lld", &p, &done, &total, &bps);
    if (got >= 1) percent = std::clamp(p, 0, 100);
    if (got >= 3 && done >= 0 && total > 0) { doneBytes = done; totalBytes = total; }
    if (got >= 4 && bps > 0) speedBps = bps;
  }
}

bool Update::older(const std::string& than) const {
  int a[3], b[3];
  if (sscanf(version.c_str(), "%d.%d.%d", a, a + 1, a + 2) != 3 || sscanf(than.c_str(), "%d.%d.%d", b, b + 1, b + 2) != 3) return false;
  for (int i = 0; i < 3; i++) if (a[i] != b[i]) return a[i] < b[i];
  return false;
}

void Settings::syncUpdate(const Health& hp, const Drive& d) {
  if (hp.updateNews != updateNews) { updateNews = hp.updateNews; update.read(hp.update); }
  version = hp.version;
  atHome = hp.wifi == "home";
  homeThere = atHome && hp.wifiSays == "Connected";
  rolling = d.mode == Drive::LIVE && d.mph > 0.5f;
}

bool Settings::shouldPromptUpdate() const {
  return homeThere && !rolling && update.state == Update::READY && !update.version.empty() &&
         !update.older(version) && update.version != promptedVersion;
}

void Settings::openUpdateConfirm(bool autoOpened) {
  promptedVersion = update.version;
  updateAutoOpened = autoOpened;
  question = CONFIRM_UPDATE;
}

const char* Settings::updateKey() const {
  if (update.busy()) return nullptr;
  if (!homeThere) return "Wi-Fi setup";
  switch (update.state) {
    case Update::READY: return update.older(version) ? "Go back" : "Update";
    case Update::FAILED: return "Try again";
    case Update::CHECKING: return nullptr;
    default: return "Check now";
  }
}

std::string Settings::updateSays(Rgb& k) const {
  char t[48];
  snprintf(t, sizeof t, "%s", version.c_str());
  if (update.state == Update::GETTING) {
    const std::string spd = formatSpeed(update.speedBps);
    if (!spd.empty()) snprintf(t, sizeof t, "%d%%, %s", update.percent, spd.c_str());
    else snprintf(t, sizeof t, "Downloading, %d%%", update.percent);
    k = ACCENT;
  } else if (update.busy()) { snprintf(t, sizeof t, update.state == Update::TRYING ? "Trying it out" : "Installing"); k = ACCENT; }
  else if (update.state == Update::READY && !update.older(version)) {
    if (update.sizeMb > 0) snprintf(t, sizeof t, "%s (%d MB)", update.version.c_str(), update.sizeMb);
    else snprintf(t, sizeof t, "%s is ready", update.version.c_str());
    k = ACCENT;
  } else if (update.state == Update::FAILED) { snprintf(t, sizeof t, "Didn't work"); k = AMBER; }
  return t;
}

const char* Settings::updateMore() const {  // and what goes under it
  if (update.busy()) return "Keep the power on";
  if (!homeThere) return "Needs Wi-Fi";
  switch (update.state) {
    case Update::READY: return update.older(version) ? "An older one is out" : "Ready to install";
    case Update::NONE: case Update::DONE: return "Up to date";
    case Update::CHECKING: return "Checking\u2026";
    case Update::FAILED: return "Tap to see why";
    case Update::NOTHING: return "None out yet";
    default: return "Not checked yet";
  }
}

void Settings::drawUpdates(Canvas& c) const {
  subPage(c, "Updates", "You have " + version);

  const bool dev = get("updates") == 1;
  const std::string& v = update.version;
  std::string big, small; Rgb k = WHITE; float part = -1;
  switch (update.state) {
    case Update::GETTING: {
      part = update.totalBytes > 0 ? (float)update.doneBytes / (float)update.totalBytes : update.percent / 100.0f;
      big = "Downloading " + v + ", " + std::to_string(update.percent) + "%";
      const std::string spd = formatSpeed(update.speedBps);
      if (update.totalBytes > 0) {
        small = formatSize(update.doneBytes) + " of " + formatSize(update.totalBytes);
        small += spd.empty() ? " \u2013 starting\u2026" : "  \u00b7  " + spd;
      } else if (update.sizeMb > 0) small = "Starting " + std::to_string(update.sizeMb) + " MB download\u2026";
      else small = "You can close this. It goes on where it was if it gets cut off.";
      break;
    }
    case Update::INSTALLING: big = "Installing " + v; small = "The screen restarts by itself in about a minute."; break;
    case Update::RESTARTING: big = "Restarting into " + v; small = "Back in about 11 seconds."; break;
    case Update::TRYING: big = "Trying out " + v; small = "It stays once the picture and Wi-Fi have worked for a minute."; break;
    default:
      if (!homeThere) {
        big = savedHome.empty() ? "Connect to Wi-Fi for updates" : "Looking for your Wi-Fi";
        small = "Open Wi-Fi setup to pick a network. Your comma stays on Bluetooth.";
        if (update.state == Update::FAILED) { big = update.more; k = AMBER; }
        break;
      }
      switch (update.state) {
        case Update::READY: {
          const std::string sz = update.sizeMb > 0 ? " (" + std::to_string(update.sizeMb) + " MB)" : "";
          if (update.older(version)) {
            big = std::string("The newest ") + (dev ? "Dev" : "Stable") + " is older: " + v + sz;
            small = "Going back keeps your settings.";
          } else {
            big = v + " is ready" + sz; k = ACCENT;
            small = !update.releaseNote.empty() ? update.releaseNote : "The screen restarts after installing.";
          }
          break;
        }
        case Update::NONE: big = "You're up to date"; small = dev ? "This is the newest Dev version." : "This is the newest Stable version."; k = GREEN; break;
        case Update::NOTHING: big = dev ? "No Dev version is out yet" : "No Stable version is out yet"; small = "Current version stays installed."; break;
        case Update::DONE: big = "Updated to " + v; small = "Everything works, so it stays."; k = GREEN; break;
        case Update::FAILED: big = update.more; small = "You still have " + version + "."; k = AMBER; break;
        case Update::CHECKING: big = "Looking for updates"; break;
        default: big = "Not checked yet"; break;
      }
  }
  fit(c, 604, 120, big, 34, 852, k, true, LEFT, 0.5f);
  if (part >= 0) { c.box(604, 178, 852, 16, 8, KEY); if (part > 0) c.box(604, 178, std::max(16.0f, 852 * std::min(1.0f, part)), 16, 8, ACCENT); }
  fit(c, 604, 156, small, 20, 852, SOFT, false, LEFT, 0.6f);

  static const char* const what[2][2] = {{"Stable", "Road tested"}, {"Dev", "Newest, can have bugs"}};
  for (int i = 0; i < 2; i++) {
    const Box b = channelBox(i); const bool on = i == (dev ? 1 : 0);
    c.box(b.x, b.y, b.w, b.h, b.r, on ? ACCENT : KEY);
    c.text(b.x + b.w / 2, b.y + 33, what[i][0], 26, on ? BLACK : WHITE); c.text(b.x + b.w / 2, b.y + 65, what[i][1], 17, on ? BLACK : SOFT, false);
  }
  if (const char* key = updateKey()) { c.box(GO.x, GO.y, GO.w, GO.h, GO.r, ACCENT); c.text(GO.x + GO.w / 2, GO.y + GO.h / 2, key, 30, BLACK); }
  else { c.box(GO.x, GO.y, GO.w, GO.h, GO.r, KEY); c.text(GO.x + GO.w / 2, GO.y + GO.h / 2, "Please wait", 26, FAINT); }
}

void Settings::drawUpdateConfirm(Canvas& c) const {
  if (!updateAutoOpened) drawUpdates(c);
  for (int x = 454; x < c.w; x++) { uint32_t* p = c.column(x); for (int y = 0; y < c.h; y++) p[y] = over(p[y], 0, 178); }
  c.box(ASK_X, ASK_Y, ASK_W, ASK_H, 18, PANEL, 1, 2, {92, 106, 124});
  const bool back = update.older(version);
  const bool dev = get("updates") == 1;
  const float mid = ASK_X + ASK_W / 2;
  const std::string title = (back ? "Go back to " : "Update to ") + update.version + "?";
  std::string one = dev ? "Dev" : "Stable";
  if (update.sizeMb > 0) one += "  \u00b7  " + std::to_string(update.sizeMb) + " MB";
  if (!update.releaseNote.empty()) one += "  \u2013  " + update.releaseNote;
  const char* two = back ? "Going back keeps your settings. The screen restarts to try it."
                         : "Downloads now and restarts to try it.";
  fit(c, mid, ASK_Y + 40, title, 31, ASK_W - 40, WHITE, true, MIDDLE, 0.6f);
  fit(c, mid, ASK_Y + 86, one, 21, ASK_W - 40, SOFT, false, MIDDLE, 0.6f);
  fit(c, mid, ASK_Y + 118, two, 20, ASK_W - 40, SOFT, false, MIDDLE, 0.6f);
  c.box(ASK_X + 16, YES_Y, YES_W, 86, 14, KEY);
  c.text(ASK_X + 16 + YES_W / 2, YES_Y + 43, updateAutoOpened ? "Not now" : "Cancel", 27, WHITE);
  c.box(ASK_X + ASK_W - 16 - YES_W, YES_Y, YES_W, 86, 14, ACCENT);
  c.text(ASK_X + ASK_W - 16 - YES_W / 2, YES_Y + 43, back ? "Go back" : "Update", 27, BLACK);
}

bool Settings::updateButton(float x, float y, Box& b) const {
  if (in(BACK_BTN, x, y)) { b = BACK_BTN; return true; }
  if (in(GO, x, y)) { b = GO; return updateKey(); }
  for (int i = 0; i < 2; i++) if (in(channelBox(i), x, y)) { b = channelBox(i); return !update.busy(); }
  return false;
}

bool Settings::updateConfirmButton(float x, float y, Box& b) const {
  if (y < YES_Y || y > YES_Y + 86) return false;
  const float no = ASK_X + 16, yes = ASK_X + ASK_W - 16 - YES_W;
  if (x >= no && x <= no + YES_W) { b = {no, YES_Y, YES_W, 86, 14}; return true; }
  if (x >= yes && x <= yes + YES_W) { b = {yes, YES_Y, YES_W, 86, 14}; return true; }
  return false;
}

void Settings::tapUpdates(float x, float y) {
  if (in(BACK_BTN, x, y)) { question = NOTHING; return; }
  const char* const key = updateKey();
  if (in(GO, x, y) && key) {
    if (!homeThere) { openWifi(UPDATES); return; }
    if (update.state != Update::READY) { promptedVersion.clear(); updateAsked = "look"; update.state = Update::CHECKING; return; }
    if (rolling) { note = "Park first: the screen goes dark for a moment"; return; }
    openUpdateConfirm(false);
    return;
  }
  for (int i = 0; i < 2; i++) if (in(channelBox(i), x, y)) {
    if (update.busy()) { note = "Wait until this one is done"; return; }
    if (at("updates").value == i) return;
    at("updates").value = i; save();
    promptedVersion.clear();
    if (homeThere) { updateAsked = "look"; update.state = Update::CHECKING; } else if (update.state != Update::FAILED) update.state = Update::UNKNOWN;
  }
}

void Settings::tapUpdateConfirm(float x, float y) {
  const bool yes = y >= YES_Y - 4 && y <= YES_Y + 90 && x >= ASK_X + ASK_W - 20 - YES_W && x <= ASK_X + ASK_W;
  const bool no = x < ASK_X || x > ASK_X + ASK_W || (y >= YES_Y - 4 && x <= ASK_X + 20 + YES_W);
  if (yes) {
    if (rolling) { note = "Park first: the screen goes dark for a moment"; return; }
    promptedVersion = update.version;
    updateAutoOpened = false;
    updateAsked = "get";
    update.state = Update::GETTING;
    update.percent = 0;
    update.doneBytes = 0;
    update.totalBytes = (long long)update.sizeMb * 1000000;
    update.speedBps = 0;
    update.more = "0";
    question = UPDATES;
    return;
  }
  if (no) {
    promptedVersion = update.version;
    const bool close = updateAutoOpened;
    updateAutoOpened = false;
    question = close ? NOTHING : UPDATES;
    if (close) closeAfterUpdate = true;
  }
}
