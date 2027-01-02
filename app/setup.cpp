// Setup: its five cards, the pages they open (Connection with Bluetooth, Wi-Fi, This screen), and the QWERTY keyboard.
// Updates and Status have files of their own.
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <cstring>

#include "settings.h"

static const Rgb PANEL{24, 30, 38}, CARD{32, 40, 50}, FIELD{14, 18, 24}, FAINT{150, 162, 176};
static bool in(const Box& b, float x, float y) { return b.holds(x, y); }

static std::string wifiDir() { return access("/data", W_OK) == 0 ? "/data/wifi" : "/tmp/tina-wifi"; }

static std::string readWifiField(const std::string& file, const char* want) {
  FILE* f = fopen(file.c_str(), "r");
  if (!f) return "";
  std::string out;
  char line[256];
  const size_t n = strlen(want);
  while (fgets(line, sizeof line, f)) {
    std::string s = line;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    if (s.size() > n && !s.compare(0, n, want) && s[n] == '=') out = s.substr(n + 1);
  }
  fclose(f);
  return out;
}

static bool writeWifiFile(const std::string& file, const std::string& name, const std::string& pass) {
  mkdir(wifiDir().c_str(), 0700);
  const std::string next = file + ".new";
  const mode_t was = umask(077);
  FILE* f = fopen(next.c_str(), "w");
  umask(was);
  if (!f) return false;
  auto clean = [](const std::string& s) {
    std::string o;
    for (char c : s) if (c != '\n' && c != '\r') o += c;
    return o;
  };
  const std::string cn = clean(name), cp = clean(pass);
  const bool ok = fprintf(f, "name=%s\npassword=%s\n", cn.c_str(), cp.c_str()) > 0 && !fflush(f) && !fsync(fileno(f));
  return !fclose(f) && ok && !rename(next.c_str(), file.c_str());
}

std::string Settings::hostSlug(const std::string& name) {
  std::string out;
  bool dash = false;
  for (char c : name) {
    if (isalnum((unsigned char)c)) {
      if (dash && !out.empty()) out += '-';
      out += (char)tolower((unsigned char)c);
      dash = false;
    } else if (!out.empty()) dash = true;
    if (out.size() >= 24) break;
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  return out.empty() ? "bluepilot" : out;
}

static bool writeHomeWifi(const std::string& name, const std::string& pass) {
  const std::string dir = wifiDir();
  mkdir(dir.c_str(), 0700);
  // Remove any older home* files so switching networks never fights stale credentials
  if (DIR* d = opendir(dir.c_str())) {
    while (dirent* e = readdir(d)) {
      if (!strncmp(e->d_name, "home", 4)) unlink((dir + "/" + e->d_name).c_str());
    }
    closedir(d);
  }
  if (FILE* nb = fopen((dir + "/no-boot").c_str(), "w")) fclose(nb);
  return writeWifiFile(dir + "/home1", name, pass);
}

void Settings::readSavedWifi() {
  const std::string dir = wifiDir();
  savedHomes.clear();
  auto add = [&](const std::string& s) {
    if (!s.empty() && std::find(savedHomes.begin(), savedHomes.end(), s) == savedHomes.end())
      savedHomes.push_back(s);
  };
  add(readWifiField(dir + "/home1", "name"));
  if (DIR* d = opendir(dir.c_str())) {
    while (dirent* e = readdir(d)) {
      if (!strncmp(e->d_name, "home", 4) && strcmp(e->d_name, "home1"))
        add(readWifiField(dir + "/" + e->d_name, "name"));
    }
    closedir(d);
  }
  if (access((dir + "/no-boot").c_str(), F_OK) != 0)
    add(readWifiField("/boot/wifi.txt", "name"));
  savedHome = savedHomes.empty() ? "" : savedHomes.front();
}

bool Settings::isSavedHome(const std::string& ssid) const {
  return !ssid.empty() && std::find(savedHomes.begin(), savedHomes.end(), ssid) != savedHomes.end();
}

void Settings::syncWifi(const Health& hp) {
  wifiMode = hp.wifi;
  wifiSays = hp.wifiSays;
  wifiSsid = hp.wifiSsid;
  if (hp.wifiScanNews != wifiScanNews) {
    wifiScanNews = hp.wifiScanNews;
    wifiScan = hp.wifiScan;
    wifiScanState = hp.wifiScanState;
  }
}

void Settings::syncBt(const Health& hp) {
  btState = hp.bt;
  btSays = hp.btSays;
  btAddr = hp.btAddr;
  btLive = hp.btLive;
  if (hp.btScanNews != btScanNews) {
    btScanNews = hp.btScanNews;
    btScan = hp.btScan;
    btScanState = hp.btScanState;
  }
  if (hp.btPairSeq != btPairSeq) {
    btPairSeq = hp.btPairSeq;
    btPairState = hp.btPairState;
    btPairMsg = hp.btPairMsg;
    if ((btPairState == BpBle::PAIR_OK || btPairState == BpBle::PAIR_FAIL) && !btPairMsg.empty())
      tell(btPairMsg);
  }
}

// ===== the cards, and what they share =====
Box setupBox(int k) { return {584 + k * 179.2f, 62, 171.2f, 244, 14}; }

void chevron(Canvas& c, float x, float y, Rgb k) { c.line(x - 5, y - 9, x + 4, y, 3.5f, k); c.line(x + 4, y, x - 5, y + 9, 3.5f, k); }

void subPage(Canvas& c, const std::string& title, const std::string& says, Rgb k) {
  c.box(584, 4, 888, 312, 18, PANEL);
  c.box(BACK_BTN.x, BACK_BTN.y, BACK_BTN.w, BACK_BTN.h, BACK_BTN.r, KEY); c.text(BACK_BTN.x + BACK_BTN.w / 2, BACK_BTN.y + BACK_BTN.h / 2, "Back", 22, WHITE);
  fit(c, 734, 29, title, 24, 560, WHITE, true, LEFT); fit(c, 734, 56, says, 17, 560, k, false, LEFT, 0.65f);
}

static const char* pinSays(Link::Pin p) {
  static const char* const says[] = {"PIN not entered", "PIN saved", "PIN works", "Wrong PIN", "PIN locked", "No PIN set"};
  return says[p];
}

void Settings::drawSetup(Canvas& c, const Health& hp) const {
  Rgb update = WHITE;
  const std::string updates = updateSays(update);
  const bool on = !wifiSsid.empty(), demo = get("demo") == 1;
  const std::string strength = !on ? "Tap to connect" : hp.signal ? std::string(signalWord(hp.signal)) + " signal" : "Connected";
  const struct { const char* name; std::string big, one, two; Rgb colour; } cards[5] = {
      {"Connection", conn.word, btState == "paired" ? btSays : "Bluetooth", pinSays(pinIs), conn.colour},
      {"Wi-Fi", on ? wifiSsid : wifiMode == "home" ? wifiSays : "Off", strength, "Only for updates", on ? GREEN : SOFT},
      {"Updates", updates, updateMore(), get("updates") ? "Dev versions" : "Stable versions", update},
      {"This screen", deviceName, demo ? "Demo is on" : "Name, gas tank,", demo ? "" : "direction, restart", WHITE},
      {"Status", health.word, "Flags, history,", "technical details", health.colour}};
  for (int k = 0; k < 5; k++) {
    const Box b = setupBox(k);
    const auto& o = cards[k];
    const float mid = b.x + b.w / 2;
    c.box(b.x, b.y, b.w, b.h, b.r, KEY);
    c.text(b.x + 16, 90, o.name, 20, WHITE, true, LEFT); chevron(c, b.x + 150, 90, SOFT);
    fit(c, mid, 160, o.big, 27, b.w - 18, o.colour, true, MIDDLE, 0.6f);
    fit(c, mid, 222, o.one, 17, b.w - 14, SOFT, false, MIDDLE); fit(c, mid, 248, o.two, 17, b.w - 14, SOFT, false, MIDDLE);
  }
}

void Settings::tapSetup(float x) {
  switch (tabUnder(x)) {
    case 0: question = CONNECTION; break;
    case 1: openWifi(NOTHING); break;
    case 2: question = UPDATES; break;
    case 3: question = DEVICE; break;
    default: question = STATUS;
  }
}

void Settings::openWifi(Question from) {
  readSavedWifi(); wifiSub = wifiPage = 0; wifiFrom = from; question = WIFI;
  if (wifiScan.empty() && wifiScanState != "scanning") { wifiScanAsked = true; wifiScanState = "scanning"; }
}

// ===== Connection: Bluetooth, and the comma's PIN =====
static const Box CN_PAIR{618, 224, 384, 62, 12}, CN_PIN{1054, 224, 384, 62, 12}, CN_MARK{618, 224, 150, 62, 12}, CN_OTHER{776, 224, 226, 62, 12};

void Settings::drawConnection(Canvas& c) const {
  const bool well = conn.colour.r == GREEN.r && conn.colour.g == GREEN.g;
  subPage(c, "Connection", well ? conn.says : btState == "ready" ? conn.title : conn.title + ". " + conn.says);
  const bool paired = btState == "paired", pairing = btPairState == BpBle::PAIR_WORKING;
  const auto card = [&](float x, const char* name, const std::string& big, const char* says, Rgb k) {
    c.box(x, 84, 424, 218, 14, CARD);
    c.text(x + 20, 112, name, 18, SOFT, false, LEFT); fit(c, x + 20, 148, big, 30, 384, k, true, LEFT, 0.6f); fit(c, x + 20, 184, says, 17, 384, SOFT, false, LEFT);
  };
  const auto button = [&](const Box& b, const char* says, bool first) { c.box(b.x, b.y, b.w, b.h, b.r, first ? ACCENT : KEY); fit(c, b.x + b.w / 2, b.y + b.h / 2, says, 22, b.w - 16, first ? BLACK : WHITE, true, MIDDLE); };
  if (pairing) card(598, "Bluetooth", "Pairing\u2026", "Keep the Pair screen open on your comma.", ACCENT);
  else if (paired) card(598, "Bluetooth", btSays, "This screen remembers your comma.", GREEN);
  else if (btState == "ready") card(598, "Bluetooth", "Not paired", "Pair your comma once, and it connects by itself.", AMBER);
  else card(598, "Bluetooth", btSays, btSays == "Starting" ? "This takes a few seconds." : "Restart this screen if it stays like this.", SOFT);
  if (paired && btLive) { button(CN_MARK, "Bookmark", true); button(CN_OTHER, "Pair a different comma", false); }
  else button(CN_PAIR, paired ? "Pair a different comma" : "Pair your comma", !paired);

  static const struct { const char *big, *says; Rgb k; } pins[] = {
      {"Not entered", "Needed to change settings from here.", AMBER}, {"Saved", "It is checked once the comma is there.", WHITE}, {"Works", "You can change settings from here.", GREEN},
      {"Wrong", "The comma has a different one.", RED}, {"Locked", "Too many wrong tries: wait a minute.", AMBER}, {"None set", "The comma has no PIN, so it takes no changes.", FAINT}};
  const auto& p = pins[pinIs];
  card(1034, "Control PIN", p.big, p.says, p.k);
  button(CN_PIN, pinIs == Link::NO_PIN || pinIs == Link::WRONG ? "Enter PIN" : "Change PIN", false);
}

bool Settings::connectionButton(float x, float y, Box& b) const {
  const bool mark = btState == "paired" && btLive;
  for (const Box& k : {BACK_BTN, CN_PIN}) if (in(k, x, y)) { b = k; return true; }
  if (mark && in(CN_MARK, x, y)) { b = CN_MARK; return true; }
  if (in(CN_PAIR, x, y)) { b = mark ? CN_OTHER : CN_PAIR; return true; }
  return false;
}

void Settings::tapConnection(float x, float y) {
  if (in(BACK_BTN, x, y)) question = NOTHING;
  else if (in(CN_PIN, x, y)) { typed.clear(); question = PIN; }
  else if (btState == "paired" && btLive && in(CN_MARK, x, y)) { btBookmarkAsked = true; note = "Bookmarking this moment\u2026"; }
  else if (in(CN_PAIR, x, y)) {
    btPage = 0; question = BLUETOOTH;
    if (btState == "ready" && btScan.empty() && btScanState != "scanning") { btScanAsked = true; btScanState = "scanning"; }
  }
}

// ===== Wi-Fi Hub =====
static const Box WF_SCAN{602, 252, 164, 52, 12}, WF_FORGET{776, 252, 178, 52, 12};
static const Box WF_PREV{1202, 252, 122, 52, 12}, WF_NEXT{1332, 252, 126, 52, 12};
static const Box WF_ACT_MAIN{624, 170, 250, 54, 12}, WF_ACT_PASS{890, 170, 270, 54, 12}, WF_ACT_FORGET{1176, 170, 260, 54, 12};

static Box netBox(int k) { return {602.0f + (k % 3) * 288.0f, 82.0f + (k / 3) * 82.0f, 278.0f, 74.0f, 12.0f}; }

static const char* barsWord(int dbm) { return dbm >= -60 ? "Strong" : dbm >= -72 ? "Good" : dbm >= -82 ? "Fair" : "Weak"; }
static Rgb barsColour(int dbm) { return dbm >= -72 ? GREEN : dbm >= -82 ? AMBER : FAINT; }

void Settings::drawWifiHub(Canvas& c) const {
  std::string sub = !wifiSsid.empty() ? ("Connected  \u00b7  " + wifiSsid)
                  : wifiMode == "home" ? wifiSays
                  : "Off";
  subPage(c, "Wi-Fi", sub, !wifiSsid.empty() ? GREEN : SOFT);

  if (wifiSub == 2) {
    // Saved / connected network actions: Connect or Disconnect, Change password, Forget
    const bool cur = !wifiSsid.empty() && joiningSsid == wifiSsid;
    c.box(602, 84, 856, 156, 14, CARD);
    fit(c, 624, 114, joiningSsid, 28, 810, WHITE, true, LEFT, 0.7f);
    c.text(624, 146, cur ? "Connected to this network" : "Saved Wi-Fi network  \u00b7  Not connected", 18, cur ? GREEN : WHITE, false, LEFT);
    c.box(WF_ACT_MAIN.x, WF_ACT_MAIN.y, WF_ACT_MAIN.w, WF_ACT_MAIN.h, WF_ACT_MAIN.r, cur ? KEY : ACCENT);
    c.text(WF_ACT_MAIN.x + WF_ACT_MAIN.w / 2, WF_ACT_MAIN.y + WF_ACT_MAIN.h / 2, cur ? "Disconnect" : "Connect", 22, cur ? AMBER : BLACK);
    c.box(WF_ACT_PASS.x, WF_ACT_PASS.y, WF_ACT_PASS.w, WF_ACT_PASS.h, WF_ACT_PASS.r, KEY);
    c.text(WF_ACT_PASS.x + WF_ACT_PASS.w / 2, WF_ACT_PASS.y + WF_ACT_PASS.h / 2, "Change password", 21, WHITE);
    c.box(WF_ACT_FORGET.x, WF_ACT_FORGET.y, WF_ACT_FORGET.w, WF_ACT_FORGET.h, WF_ACT_FORGET.r, Rgb{66, 28, 34});
    c.text(WF_ACT_FORGET.x + WF_ACT_FORGET.w / 2, WF_ACT_FORGET.y + WF_ACT_FORGET.h / 2, "Forget", 22, RED);
    c.text(624, 278, "Forget removes this network and its password.", 17, SOFT, false, LEFT);
    return;
  }

  int pages = 1;
  if (wifiScanState == "scanning") {
    c.box(602, 84, 856, 156, 14, CARD);
    c.text(1030, 146, "Scanning for Wi-Fi networks\u2026", 26, ACCENT);
    c.text(1030, 184, "This takes a few seconds.", 18, SOFT, false);
  } else if (wifiScan.empty()) {
    c.box(602, 84, 856, 156, 14, CARD);
    const std::string msg = !wifiScanState.empty() ? wifiScanState
                          : !savedHome.empty() ? "Saved network: " + savedHome
                          : "No networks scanned yet";
    fit(c, 1030, 144, msg, 24, 800, !wifiScanState.empty() ? AMBER : WHITE, true, MIDDLE, 0.7f);
    c.text(1030, 184, "Tap Scan to pick a network.", 18, SOFT, false);
  } else {
    pages = std::max(1, ((int)wifiScan.size() + 5) / 6);
    const int page = std::clamp(wifiPage, 0, pages - 1);
    const int start = page * 6;
    for (int k = 0; k < 6 && start + k < (int)wifiScan.size(); k++) {
      const WifiNet& n = wifiScan[(size_t)(start + k)];
      const Box b = netBox(k);
      const bool cur = !wifiSsid.empty() && n.ssid == wifiSsid;
      const bool saved = isSavedHome(n.ssid);
      c.box(b.x, b.y, b.w, b.h, b.r, cur ? Rgb{26, 54, 32} : CARD, 1, cur ? 2 : 0, ACCENT);
      fit(c, b.x + 14, b.y + 25, n.ssid, 20, b.w - 44, WHITE, true, LEFT, 0.65f);
      c.dot(b.x + b.w - 18, b.y + 25, 6, cur ? GREEN : barsColour(n.dbm));
      std::string meta = cur ? "Connected" : saved ? "Saved" : barsWord(n.dbm);
      meta += n.secured ? "  \u00b7  WPA" : "  \u00b7  Open";
      fit(c, b.x + 14, b.y + 53, meta, 15, b.w - 28, cur ? GREEN : saved ? WHITE : SOFT, false, LEFT, 0.7f);
    }
    if (pages > 1) {
      char pg[32]; snprintf(pg, sizeof pg, "Page %d of %d", page + 1, pages);
      c.text(1134, 278, pg, 16, SOFT, false);
      c.box(WF_PREV.x, WF_PREV.y, WF_PREV.w, WF_PREV.h, WF_PREV.r, page > 0 ? KEY : Rgb{28, 34, 42});
      c.text(WF_PREV.x + WF_PREV.w / 2, WF_PREV.y + WF_PREV.h / 2, "Prev", 20, page > 0 ? WHITE : FAINT);
      c.box(WF_NEXT.x, WF_NEXT.y, WF_NEXT.w, WF_NEXT.h, WF_NEXT.r, page + 1 < pages ? KEY : Rgb{28, 34, 42});
      c.text(WF_NEXT.x + WF_NEXT.w / 2, WF_NEXT.y + WF_NEXT.h / 2, "Next", 20, page + 1 < pages ? WHITE : FAINT);
    }
  }

  const bool canScan = wifiScanState != "scanning";
  const bool hasSavedOrConn = !wifiSsid.empty() || !savedHome.empty();
  c.box(WF_SCAN.x, WF_SCAN.y, WF_SCAN.w, WF_SCAN.h, WF_SCAN.r, canScan ? ACCENT : KEY);
  c.text(WF_SCAN.x + WF_SCAN.w / 2, WF_SCAN.y + WF_SCAN.h / 2, wifiScanState == "scanning" ? "Scanning\u2026" : "Scan", 21, canScan ? BLACK : FAINT);
  if (hasSavedOrConn) {
    const bool conn = !wifiSsid.empty();
    c.box(WF_FORGET.x, WF_FORGET.y, WF_FORGET.w, WF_FORGET.h, WF_FORGET.r, conn ? KEY : Rgb{66, 28, 34});
    c.text(WF_FORGET.x + WF_FORGET.w / 2, WF_FORGET.y + WF_FORGET.h / 2, conn ? "Disconnect" : "Forget", 20, conn ? AMBER : RED);
  }
  if (pages <= 1) {
    const float hintX = hasSavedOrConn ? 972.0f : 786.0f;
    fit(c, hintX, 278, "Wi-Fi is only for updates. The comma uses Bluetooth.", 16, 1458 - hintX, FAINT, false, LEFT, 0.7f);
  }
}

bool Settings::wifiHubButton(float x, float y, Box& b) const {
  if (in(BACK_BTN, x, y)) { b = BACK_BTN; return true; }
  if (wifiSub == 2) {
    if (in(WF_ACT_MAIN, x, y)) { b = WF_ACT_MAIN; return true; }
    if (in(WF_ACT_PASS, x, y)) { b = WF_ACT_PASS; return true; }
    if (in(WF_ACT_FORGET, x, y)) { b = WF_ACT_FORGET; return true; }
    return false;
  }
  if (in(WF_SCAN, x, y)) { b = WF_SCAN; return wifiScanState != "scanning"; }
  const bool hasSavedOrConn = !wifiSsid.empty() || !savedHome.empty();
  if (hasSavedOrConn && in(WF_FORGET, x, y)) { b = WF_FORGET; return true; }
  if (!wifiScan.empty() && wifiScanState != "scanning") {
    const int pages = std::max(1, ((int)wifiScan.size() + 5) / 6);
    const int page = std::clamp(wifiPage, 0, pages - 1);
    const int start = page * 6;
    for (int k = 0; k < 6 && start + k < (int)wifiScan.size(); k++) if (in(netBox(k), x, y)) { b = netBox(k); return true; }
    if (pages > 1 && page > 0 && in(WF_PREV, x, y)) { b = WF_PREV; return true; }
    if (pages > 1 && page + 1 < pages && in(WF_NEXT, x, y)) { b = WF_NEXT; return true; }
  }
  return false;
}

void Settings::tapWifiHub(float x, float y) {
  if (in(BACK_BTN, x, y)) { if (wifiSub) wifiSub = 0; else question = wifiFrom; return; }
  if (wifiSub == 2) {
    const bool cur = !wifiSsid.empty() && joiningSsid == wifiSsid;
    if (in(WF_ACT_MAIN, x, y)) {
      if (cur) { wifiAsked = 2; wifiSsid.clear(); tell("Disconnecting from " + joiningSsid); }
      else { wifiAsked = 1; tell("Connecting to " + joiningSsid); }
      wifiSub = 0;
      return;
    }
    if (in(WF_ACT_PASS, x, y)) {
      wifiSub = 0;
      openKeyboard(KEY_WIFI_PASS, joiningSsid, "", "Join", 8, 63);
      return;
    }
    if (in(WF_ACT_FORGET, x, y)) {
      wifiForgetSsid = joiningSsid;
      wifiForgetAsked = true;
      savedHomes.erase(std::remove(savedHomes.begin(), savedHomes.end(), joiningSsid), savedHomes.end());
      savedHome = savedHomes.empty() ? "" : savedHomes.front();
      if (wifiSsid == joiningSsid) wifiSsid.clear();
      tell("Forgot " + joiningSsid);
      wifiSub = 0;
      return;
    }
    return;
  }
  const bool hasSavedOrConn = !wifiSsid.empty() || !savedHome.empty();
  if (hasSavedOrConn && in(WF_FORGET, x, y)) {
    if (!wifiSsid.empty()) {
      wifiAsked = 2;
      tell("Disconnecting from " + wifiSsid);
      wifiSsid.clear();
    } else {
      wifiForgetSsid.clear();
      wifiForgetAsked = true;
      savedHomes.clear();
      savedHome.clear();
      note = "Forgot saved Wi-Fi";
    }
    return;
  }
  if (in(WF_SCAN, x, y)) {
    if (wifiScanState != "scanning") { wifiScanAsked = true; wifiScanState = "scanning"; wifiPage = 0; }
    return;
  }
  if (!wifiScan.empty() && wifiScanState != "scanning") {
    const int pages = std::max(1, ((int)wifiScan.size() + 5) / 6);
    const int page = std::clamp(wifiPage, 0, pages - 1);
    if (pages > 1 && page > 0 && in(WF_PREV, x, y)) { wifiPage = page - 1; return; }
    if (pages > 1 && page + 1 < pages && in(WF_NEXT, x, y)) { wifiPage = page + 1; return; }
    const int start = page * 6;
    for (int k = 0; k < 6 && start + k < (int)wifiScan.size(); k++) {
      if (!in(netBox(k), x, y)) continue;
      const WifiNet& n = wifiScan[(size_t)(start + k)];
      joiningSsid = n.ssid;
      const bool cur = !wifiSsid.empty() && n.ssid == wifiSsid;
      if (cur || isSavedHome(n.ssid)) {
        wifiSub = 2;
        return;
      }
      if (!n.secured) {
        if (writeHomeWifi(n.ssid, "")) {
          savedHomes = {n.ssid}; savedHome = n.ssid; wifiAsked = 1;
          tell("Joining " + n.ssid);
        } else note = "Could not save Wi-Fi";
      } else {
        openKeyboard(KEY_WIFI_PASS, joiningSsid, "", "Join", 8, 63);
      }
      return;
    }
  }
}

// ===== Bluetooth Hub =====
static const Box BT_SCAN{602, 252, 186, 52, 12}, BT_FORGET{1270, 126, 168, 64, 12};

void Settings::drawBtHub(Canvas& c) const {
  std::string sub = btState == "paired" ? ("Paired  \u00b7  " + btSays)
                  : btState == "ready"  ? "Ready to pair"
                  : ("Off  \u00b7  " + btSays);
  subPage(c, "Bluetooth", sub, btState == "paired" ? GREEN : SOFT);
  if (!btAddr.empty()) c.text(1456, 41, btAddr.c_str(), 15, FAINT, false, RIGHT);

  if (btPairState == BpBle::PAIR_WORKING) {
    c.box(602, 84, 856, 156, 14, CARD);
    fit(c, 1030, 144, btPairMsg.empty() ? "Pairing\u2026" : btPairMsg, 26, 800, ACCENT, true, MIDDLE, 0.7f);
    c.text(1030, 184, "This takes a few seconds.", 18, SOFT, false);
  } else if (btState == "paired") {
    c.box(602, 84, 856, 156, 14, CARD);
    fit(c, 624, 122, "Paired: " + btSays, 28, 620, GREEN, true, LEFT, 0.7f);
    c.text(624, 160, btLive ? "Getting live data from your comma." : "This screen remembers your comma.", 19, SOFT, false, LEFT);
    c.text(624, 194, "Both your comma and screen can stay on normal Wi-Fi.", 18, FAINT, false, LEFT);
    c.box(BT_FORGET.x, BT_FORGET.y, BT_FORGET.w, BT_FORGET.h, BT_FORGET.r, KEY);
    c.text(BT_FORGET.x + BT_FORGET.w / 2, BT_FORGET.y + BT_FORGET.h / 2, "Forget", 22, AMBER);
  } else if (btState == "off") {
    c.box(602, 84, 856, 156, 14, CARD);
    fit(c, 1030, 144, btSays == "Starting" ? "Starting Bluetooth\u2026" : btSays, 26, 800, AMBER, true, MIDDLE, 0.7f);
    c.text(1030, 184, "This takes a few seconds.", 18, SOFT, false);
  } else if (btScanState == "scanning") {
    c.box(602, 84, 856, 156, 14, CARD);
    c.text(1030, 144, "Scanning for BluePilot commas\u2026", 26, ACCENT);
    c.text(1030, 184, "Turn the truck off. On the comma, open Companion \u203a Pair.", 18, SOFT, false);
  } else if (btScan.empty()) {
    c.box(602, 84, 856, 156, 14, CARD);
    const std::string msg = !btScanState.empty() ? btScanState : "No commas found yet";
    fit(c, 1030, 144, msg, 24, 800, !btScanState.empty() ? AMBER : WHITE, true, MIDDLE, 0.7f);
    c.text(1030, 184, "Turn the truck off. On the comma, open Companion \u203a Pair. Then tap Scan.", 18, SOFT, false);
  } else {
    const int pages = std::max(1, ((int)btScan.size() + 5) / 6);
    const int page = std::clamp(btPage, 0, pages - 1);
    const int start = page * 6;
    for (int k = 0; k < 6 && start + k < (int)btScan.size(); k++) {
      const BtDevice& d = btScan[(size_t)(start + k)];
      const Box b = netBox(k);
      const bool pairable = d.prio >= 2;
      c.box(b.x, b.y, b.w, b.h, b.r, pairable ? Rgb{26, 54, 32} : CARD, 1, pairable ? 2 : 0, ACCENT);
      fit(c, b.x + 14, b.y + 25, d.name, 20, b.w - 44, WHITE, true, LEFT, 0.65f);
      c.dot(b.x + b.w - 18, b.y + 25, 6, pairable ? ACCENT : d.prio == 1 ? GREEN : FAINT);
      const std::string meta = pairable ? "BluePilot \u00b7 Tap for code"
                             : d.prio == 1 ? ("BluePilot \u00b7 " + d.mac)
                             : d.mac;
      fit(c, b.x + 14, b.y + 53, meta, 15, b.w - 28, pairable ? ACCENT : SOFT, false, LEFT, 0.7f);
    }
    if (pages > 1) {
      char pg[32]; snprintf(pg, sizeof pg, "Page %d of %d", page + 1, pages);
      c.text(1110, 278, pg, 17, SOFT, false);
      c.box(WF_PREV.x, WF_PREV.y, WF_PREV.w, WF_PREV.h, WF_PREV.r, page > 0 ? KEY : Rgb{28, 34, 42});
      c.text(WF_PREV.x + WF_PREV.w / 2, WF_PREV.y + WF_PREV.h / 2, "Prev", 20, page > 0 ? WHITE : FAINT);
      c.box(WF_NEXT.x, WF_NEXT.y, WF_NEXT.w, WF_NEXT.h, WF_NEXT.r, page + 1 < pages ? KEY : Rgb{28, 34, 42});
      c.text(WF_NEXT.x + WF_NEXT.w / 2, WF_NEXT.y + WF_NEXT.h / 2, "Next", 20, page + 1 < pages ? WHITE : FAINT);
    }
  }

  if (btPairState == BpBle::PAIR_WORKING) {
    c.text(604, 278, "Keep the Pair screen open on your comma until this finishes.", 17, SOFT, false, LEFT);
  } else if (btState == "paired") {
    c.text(604, 278, "Tap Forget above to pair with a different comma.", 17, SOFT, false, LEFT);
  } else {
    const bool canScan = btState != "off" && btScanState != "scanning";
    c.box(BT_SCAN.x, BT_SCAN.y, BT_SCAN.w, BT_SCAN.h, BT_SCAN.r, canScan ? ACCENT : KEY);
    c.text(BT_SCAN.x + BT_SCAN.w / 2, BT_SCAN.y + BT_SCAN.h / 2, btScanState == "scanning" ? "Scanning\u2026" : "Scan", 22, canScan ? BLACK : FAINT);
    if (btState == "off" || (btScanState != "scanning" && !btScan.empty() && btScan.size() <= 6))  // else the card says it
      c.text(808, 278, "Turn the truck off. On the comma, open Companion \u203a Pair.", 17, SOFT, false, LEFT);
  }
}

bool Settings::btHubButton(float x, float y, Box& b) const {
  if (in(BACK_BTN, x, y)) { b = BACK_BTN; return true; }
  if (btPairState == BpBle::PAIR_WORKING) return false;
  if (btState == "paired") {
    if (in(BT_FORGET, x, y)) { b = BT_FORGET; return true; }
    return false;
  }
  if (in(BT_SCAN, x, y)) { b = BT_SCAN; return btState != "off" && btScanState != "scanning"; }
  if (btState == "ready" && !btScan.empty() && btScanState != "scanning") {
    const int pages = std::max(1, ((int)btScan.size() + 5) / 6);
    const int page = std::clamp(btPage, 0, pages - 1);
    const int start = page * 6;
    for (int k = 0; k < 6 && start + k < (int)btScan.size(); k++) if (in(netBox(k), x, y)) { b = netBox(k); return true; }
    if (pages > 1 && page > 0 && in(WF_PREV, x, y)) { b = WF_PREV; return true; }
    if (pages > 1 && page + 1 < pages && in(WF_NEXT, x, y)) { b = WF_NEXT; return true; }
  }
  return false;
}

void Settings::tapBtHub(float x, float y) {
  if (in(BACK_BTN, x, y)) { question = CONNECTION; return; }
  if (btPairState == BpBle::PAIR_WORKING) return;
  if (btState == "paired") {
    if (in(BT_FORGET, x, y)) {
      btForgetAsked = true;
      btState = "ready";
      btSays = "Ready";
      note = "Forgot paired comma";
    }
    return;
  }
  if (in(BT_SCAN, x, y)) {
    if (btState == "off") { note = "Bluetooth radio isn't ready yet"; return; }
    if (btScanState != "scanning") { btScanAsked = true; btScanState = "scanning"; btPage = 0; }
    return;
  }
  if (btState == "ready" && !btScan.empty() && btScanState != "scanning") {
    const int pages = std::max(1, ((int)btScan.size() + 5) / 6);
    const int page = std::clamp(btPage, 0, pages - 1);
    if (pages > 1 && page > 0 && in(WF_PREV, x, y)) { btPage = page - 1; return; }
    if (pages > 1 && page + 1 < pages && in(WF_NEXT, x, y)) { btPage = page + 1; return; }
    const int start = page * 6;
    for (int k = 0; k < 6 && start + k < (int)btScan.size(); k++) {
      if (!in(netBox(k), x, y)) continue;
      const BtDevice& d = btScan[(size_t)(start + k)];
      if (d.prio >= 1) {
        btTargetMac = d.mac;
        btTargetName = d.name;
        btPairMac = d.mac;
        btPairName = d.name;
        btCodeAsked = true;
        btPairState = BpBle::PAIR_CODE_WAIT;
        btPairMsg = "Requesting code\u2026";
        typed.clear();
        question = BT_CODE;
      } else {
        note = "Open Companion \u203a Pair on your comma to see BP-XXXX";
      }
      return;
    }
  }
}

// ===== 6-Digit BluePilot Pairing Code Pad =====
static Box btPadKey(int k) { return k == 12 ? Box{1324, 14, 140, 70, 12} : Box{592 + k % 6 * 146.0f, 94 + k / 6 * 110.0f, 138, 102, 14}; }
static int btPadAt(float x, float y) {
  for (int k = 0; k < 13; k++) if (in(btPadKey(k), x, y)) return k;
  return -1;
}

void Settings::drawBtCode(Canvas& c) const {
  c.box(584, 4, 888, 312, 18, PANEL);
  fit(c, 604, 34, "Pair " + btTargetName, 24, 270, WHITE, true, LEFT, 0.7f);
  const std::string sub = btPairState == BpBle::PAIR_CODE_WAIT  ? "Requesting code\u2026"
                        : btPairState == BpBle::PAIR_CODE_READY ? "6-digit code on comma"
                        : btPairState == BpBle::PAIR_FAIL       ? btPairMsg
                        : "6-digit code on comma";
  const Rgb subC = btPairState == BpBle::PAIR_CODE_WAIT  ? ACCENT
                 : btPairState == BpBle::PAIR_CODE_READY ? GREEN
                 : btPairState == BpBle::PAIR_FAIL       ? AMBER
                 : SOFT;
  fit(c, 604, 66, sub, 16, 276, subC, false, LEFT, 0.6f);
  for (int i = 0; i < 6; i++) {
    const float bx = 890 + i * 68.0f;
    const bool active = i == (int)typed.size();
    c.box(bx, 18, 56, 62, 10, FIELD, 1, active ? 2 : 1, active ? ACCENT : Rgb{60, 72, 86});
    if (i < (int)typed.size()) {
      const char ch[2] = {typed[(size_t)i], 0};
      c.text(bx + 28, 49, ch, 36, WHITE);
    }
  }
  static const char* const names[13] = {"1", "2", "3", "4", "5", "Back", "6", "7", "8", "9", "0", "Pair", "Cancel"};
  const bool ready = typed.size() == 6;
  for (int k = 0; k < 13; k++) {
    const Box b = btPadKey(k);
    const bool go = k == 11;
    c.box(b.x, b.y, b.w, b.h, b.r, go && ready ? ACCENT : KEY);
    c.text(b.x + b.w / 2, b.y + b.h / 2, names[k], names[k][1] ? 25 : 42, go ? (ready ? BLACK : FAINT) : WHITE);
  }
}

bool Settings::btCodeButton(float x, float y, Box& b) const {
  const int k = btPadAt(x, y);
  if (k < 0) return false;
  b = btPadKey(k);
  return k != 11 || typed.size() == 6;
}

void Settings::tapBtCode(float x, float y) {
  const int k = btPadAt(x, y);
  if (k == 12) { typed.clear(); question = BLUETOOTH; return; }
  if (k == 5) { if (!typed.empty()) typed.pop_back(); return; }
  if (k == 11) {
    if (typed.size() < 6) { note = "Enter all 6 digits from your comma"; return; }
    btPairMac = btTargetMac;
    btPairName = btTargetName;
    btPairCode = typed;
    btPairAsked = true;
    btPairState = BpBle::PAIR_WORKING;
    btPairMsg = "Pairing with " + btTargetName + "\u2026";
    typed.clear();
    question = BLUETOOTH;
    return;
  }
  if (k >= 0 && typed.size() < 6) typed += (char)(k < 5 ? '1' + k : k == 10 ? '0' : '0' + k);
}

// ===== This screen =====
static Box deviceCard(int k) { return {598 + k % 3 * 289.0f, 78 + k / 3 * 116.0f, 282, 108, 14}; }
static Box half(int card, int k) { const Box b = deviceCard(card); return {b.x + 14 + k * 130, b.y + 44, 124, 52, 10}; }  // one of two choices
static const Box DEV_RENAME{756, 122, 110, 52, 10};
static const Box DEV_MINUS{901, 122, 56, 52, 10}, DEV_PLUS{1043, 122, 56, 52, 10}, DEV_EV{1105, 122, 54, 52, 10};
static const Box DEV_RESTART{1190, 238, 254, 52, 10};
static const struct { int card; const char* key; } CHOICES[3] = {{2, "wake"}, {3, "flip"}, {4, "demo"}};

void Settings::drawDeviceHub(Canvas& c) const {
  subPage(c, "This screen", "Name, gas tank and how it starts");
  static const char* const names[6] = {"Name", "Gas tank (for average mpg)", "Startup animation", "Screen direction", "Demo drive", "Takes about 11 seconds"};
  for (int k = 0; k < 6; k++) { const Box b = deviceCard(k); c.box(b.x, b.y, b.w, b.h, b.r, CARD); c.text(b.x + 16, b.y + 24, names[k], 17, SOFT, false, LEFT); }
  const auto button = [&](const Box& b, const char* says, float size, Rgb k = KEY, Rgb ink = WHITE) { c.box(b.x, b.y, b.w, b.h, b.r, k); fit(c, b.x + b.w / 2, b.y + b.h / 2, says, size, b.w - 12, ink, true, MIDDLE); };

  fit(c, 614, 140, deviceName, 24, 134, WHITE, true, LEFT, 0.6f);
  fit(c, 614, 166, hostSlug(deviceName) + ".local", 14, 134, FAINT, false, LEFT, 0.7f);
  button(DEV_RENAME, "Rename", 19);

  const bool gas = tankTenths > 0;
  char tank[24]; if (gas) snprintf(tank, sizeof tank, "%.1f gal", tankTenths / 10.0f); else snprintf(tank, sizeof tank, "None");
  for (const Box& b : {DEV_MINUS, DEV_PLUS}) { c.box(b.x, b.y, b.w, b.h, b.r, KEY); c.box(b.x + 15, b.y + 23, 26, 6, 3, WHITE); }
  c.box(DEV_PLUS.x + 25, DEV_PLUS.y + 13, 6, 26, 3, WHITE);
  fit(c, 1000, 148, tank, 21, 80, gas ? WHITE : SOFT, true, MIDDLE, 0.6f);
  button(DEV_EV, "EV", 19, gas ? KEY : ACCENT, gas ? WHITE : BLACK);

  for (const auto& o : CHOICES) {
    const Setting& s = at(o.key);
    for (int k = 0; k < 2; k++) button(half(o.card, k), s.options[(size_t)k], 19, s.value == k ? ACCENT : KEY, s.value == k ? BLACK : WHITE);
  }
  button(DEV_RESTART, "Restart this screen", 20, AMBER, BLACK);
}

bool Settings::deviceHubButton(float x, float y, Box& b) const {
  for (const Box& k : {BACK_BTN, DEV_RENAME, DEV_MINUS, DEV_PLUS, DEV_EV, DEV_RESTART}) if (in(k, x, y)) { b = k; return true; }
  for (const auto& o : CHOICES) for (int k = 0; k < 2; k++) if (in(half(o.card, k), x, y)) { b = half(o.card, k); return true; }
  return false;
}

void Settings::tapDeviceHub(float x, float y) {
  if (in(BACK_BTN, x, y)) { question = NOTHING; return; }
  if (in(DEV_RENAME, x, y)) { openKeyboard(KEY_NAME, "Name", deviceName, "Save", 1, 20); return; }
  if (in(DEV_RESTART, x, y)) { question = RESTART; return; }
  const int tank = in(DEV_MINUS, x, y) ? (tankTenths <= 80 ? 0 : tankTenths - 2) : in(DEV_PLUS, x, y) ? (tankTenths <= 0 ? 80 : std::min(360, tankTenths + 2))
                 : in(DEV_EV, x, y) ? (tankTenths <= 0 ? 138 : 0) : tankTenths;
  if (tank != tankTenths) { tankTenths = tank; save(); return; }
  for (const auto& o : CHOICES) for (int k = 0; k < 2; k++) if (in(half(o.card, k), x, y) && get(o.key) != k) { at(o.key).value = k; save(); return; }
}

// ===== Shared On-Screen QWERTY Keyboard =====
static const Box KB_CANCEL{1322, 14, 138, 50, 10};
static const char* const KB_R0[4] = {"qwertyuiop", "QWERTYUIOP", "1234567890", "[]{}#%^*+="};
static const char* const KB_R1[4] = {"asdfghjkl",  "ASDFGHJKL",  "-/:;()$&@",  "_\\|~<>!?."};
static const char* const KB_R2[4] = {"zxcvbnm",    "ZXCVBNM",    ".,?!'\"_",    ",;:'\"-/"};

struct KeyDef { Box box; const char* label; char ch; int act; };  // act: 0 char, 1 shift/sym, 2 back, 3 mode, 4 space, 5 done, 6 cancel

static std::vector<KeyDef> keyboardKeys(int layer, const char* action) {
  std::vector<KeyDef> out;
  out.push_back({KB_CANCEL, "Cancel", 0, 6});
  for (int i = 0; i < 10; i++) out.push_back({{598.0f + i * 86.4f, 74, 81.4f, 53, 10}, nullptr, KB_R0[layer][i], 0});
  for (int i = 0; i < 9; i++) out.push_back({{641.0f + i * 86.4f, 133, 81.4f, 53, 10}, nullptr, KB_R1[layer][i], 0});
  const char* shiftLabel = layer == 0 ? "Shift" : layer == 1 ? "SHIFT" : layer == 2 ? "#+=" : "123";
  out.push_back({{598, 192, 116, 53, 10}, shiftLabel, 0, 1});
  for (int i = 0; i < 7; i++) out.push_back({{720.0f + i * 86.4f, 192, 81.4f, 53, 10}, nullptr, KB_R2[layer][i], 0});
  out.push_back({{1326, 192, 132, 53, 10}, "Del", 0, 2});
  out.push_back({{598, 251, 164, 53, 10}, layer >= 2 ? "ABC" : "123", 0, 3});
  out.push_back({{768, 251, 410, 53, 10}, "Space", ' ', 4});
  out.push_back({{1184, 251, 274, 53, 10}, action, 0, 5});
  return out;
}

void Settings::openKeyboard(int target, const std::string& title, const std::string& initial, const char* action, int minLen, int maxLen) {
  keyReturn = question;
  keyTarget = target;
  keyTitle = title;
  keyAction = action;
  keyMin = minLen;
  keyMax = maxLen;
  keyLayer = target == KEY_NAME && initial.empty() ? 1 : 0;
  typed = initial;
  question = KEYBOARD;
}

void Settings::drawKeyboard(Canvas& c) const {
  c.box(584, 4, 888, 312, 18, PANEL);
  fit(c, 602, 39, keyTitle, 20, 214, SOFT, true, LEFT, 0.65f);
  c.box(824, 14, 488, 50, 10, FIELD, 1, 2, ACCENT);
  const bool empty = typed.empty();
  const std::string shown = empty ? (keyMin >= 8 ? "8+ characters" : "Type here") : (typed + "|");
  fit(c, 838, 39, shown, 24, 460, empty ? FAINT : WHITE, !empty, LEFT, 0.65f);

  const bool ready = (int)typed.size() >= keyMin;
  for (const KeyDef& k : keyboardKeys(keyLayer, keyAction.c_str())) {
    const bool done = k.act == 5;
    const bool shiftLit = k.act == 1 && (keyLayer == 1 || keyLayer == 3);
    const Rgb bg = done ? (ready ? ACCENT : Rgb{32, 38, 46}) : shiftLit ? ACCENT : KEY;
    const Rgb fg = done ? (ready ? BLACK : FAINT) : shiftLit ? BLACK : WHITE;
    c.box(k.box.x, k.box.y, k.box.w, k.box.h, k.box.r, bg);
    if (k.label) c.text(k.box.x + k.box.w / 2, k.box.y + k.box.h / 2, k.label, k.act == 5 ? 23 : 20, fg);
    else { const char s[2] = {k.ch, 0}; c.text(k.box.x + k.box.w / 2, k.box.y + k.box.h / 2, s, 26, fg); }
  }
}

bool Settings::keyboardButton(float x, float y, Box& b) const {
  const bool ready = (int)typed.size() >= keyMin;
  for (const KeyDef& k : keyboardKeys(keyLayer, keyAction.c_str())) {
    if (!in(k.box, x, y)) continue;
    b = k.box;
    return k.act != 5 || ready;
  }
  return false;
}

void Settings::tapKeyboard(float x, float y) {
  for (const KeyDef& k : keyboardKeys(keyLayer, keyAction.c_str())) {
    if (!in(k.box, x, y)) continue;
    if (k.act == 6) { typed.clear(); question = keyReturn; return; }
    if (k.act == 2) { if (!typed.empty()) typed.pop_back(); return; }
    if (k.act == 1) { keyLayer = keyLayer == 0 ? 1 : keyLayer == 1 ? 0 : keyLayer == 2 ? 3 : 2; return; }
    if (k.act == 3) { keyLayer = keyLayer >= 2 ? 0 : 2; return; }
    if (k.act == 0 || k.act == 4) {
      if ((int)typed.size() < keyMax) {
        typed += k.ch;
        if (keyLayer == 1) keyLayer = 0;  // auto-unshift after one capital letter
      }
      return;
    }
    if (k.act == 5) {
      while (!typed.empty() && typed.front() == ' ' && keyTarget == KEY_NAME) typed.erase(typed.begin());
      while (!typed.empty() && typed.back() == ' ' && keyTarget == KEY_NAME) typed.pop_back();
      if ((int)typed.size() < keyMin) {
        tell(keyMin >= 8 ? "Needs at least 8 characters" : "Enter a name first");
        return;
      }
      if (keyTarget == KEY_NAME) {
        deviceName = typed;
        save();
        nameChanged = true;
        tell("Named " + deviceName);
      } else if (keyTarget == KEY_WIFI_PASS) {
        if (writeHomeWifi(joiningSsid, typed)) {
          savedHomes = {joiningSsid};
          savedHome = joiningSsid;
          wifiAsked = 1;
          tell("Joining " + joiningSsid);
        } else note = "Could not save Wi-Fi";
      }
      typed.clear();
      question = keyReturn;
      return;
    }
  }
}
