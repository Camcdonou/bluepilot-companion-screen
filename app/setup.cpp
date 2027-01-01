// Setup Hub overlays: Wi-Fi Hub (Home scanner + Forget/Disconnect + Hotspot setup), Bluetooth Hub, Device Hub, and QWERTY keyboard.
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <cstring>

#include "settings.h"

static const Rgb PANEL{24, 30, 38}, CARD{32, 40, 50}, FIELD{14, 18, 24}, FAINT{150, 162, 176};
static const Box CLOSE_BTN{1324, 14, 136, 54, 12};
static bool in(const Box& b, float x, float y) { return x >= b.x - 4 && x <= b.x + b.w + 4 && y >= b.y - 4 && y <= b.y + b.h + 4; }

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
  savedSpot = readWifiField(dir + "/hotspot", "name");
  savedSpotPass = readWifiField(dir + "/hotspot", "password");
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

// ===== Wi-Fi Hub =====
static const Box WF_SPOT{972, 14, 162, 54, 12}, WF_HOME{1142, 14, 162, 54, 12};
static const Box WF_SCAN{602, 252, 134, 52, 12}, WF_FORGET{744, 252, 152, 52, 12}, WF_EDIT{904, 252, 162, 52, 12};
static const Box WF_PREV{1202, 252, 122, 52, 12}, WF_NEXT{1332, 252, 126, 52, 12};
static const Box WF_SPOT_NAME{1298, 94, 148, 54, 12}, WF_SPOT_PASS{1298, 178, 148, 54, 12}, WF_BACK{602, 252, 164, 52, 12};
static const Box WF_ACT_MAIN{624, 170, 250, 54, 12}, WF_ACT_PASS{890, 170, 270, 54, 12}, WF_ACT_FORGET{1176, 170, 260, 54, 12};

static Box netBox(int k) { return {602.0f + (k % 3) * 288.0f, 82.0f + (k / 3) * 82.0f, 278.0f, 74.0f, 12.0f}; }

static const char* barsWord(int dbm) { return dbm >= -60 ? "Strong" : dbm >= -72 ? "Good" : dbm >= -82 ? "Fair" : "Weak"; }
static Rgb barsColour(int dbm) { return dbm >= -72 ? GREEN : dbm >= -82 ? AMBER : FAINT; }

void Settings::drawWifiHub(Canvas& c) const {
  c.box(584, 4, 888, 312, 18, PANEL);
  c.text(604, 29, "Wi-Fi", 24, WHITE, true, LEFT);
  std::string sub = wifiMode == "home" ? "Home" : wifiMode == "hotspot" ? "Hotspot" : "Off";
  if (!wifiSays.empty()) sub += "  \u00b7  " + wifiSays;
  if (wifiMode == "home" && !wifiSsid.empty()) sub += " (" + wifiSsid + ")";
  else if (wifiMode == "hotspot" && !savedSpot.empty()) sub += " (" + savedSpot + ")";
  fit(c, 604, 56, sub, 17, 356, SOFT, false, LEFT, 0.65f);

  const bool isSpot = wifiMode == "hotspot", isHome = wifiMode == "home";
  c.box(WF_SPOT.x, WF_SPOT.y, WF_SPOT.w, WF_SPOT.h, WF_SPOT.r, isSpot ? TEAL : KEY);
  c.text(WF_SPOT.x + WF_SPOT.w / 2, WF_SPOT.y + WF_SPOT.h / 2, "Hotspot", 22, isSpot ? BLACK : WHITE);
  c.box(WF_HOME.x, WF_HOME.y, WF_HOME.w, WF_HOME.h, WF_HOME.r, isHome ? TEAL : KEY);
  c.text(WF_HOME.x + WF_HOME.w / 2, WF_HOME.y + WF_HOME.h / 2, "Home", 22, isHome ? BLACK : WHITE);
  c.box(CLOSE_BTN.x, CLOSE_BTN.y, CLOSE_BTN.w, CLOSE_BTN.h, CLOSE_BTN.r, KEY);
  c.text(CLOSE_BTN.x + CLOSE_BTN.w / 2, CLOSE_BTN.y + CLOSE_BTN.h / 2, "Close", 22, WHITE);

  if (wifiSub == 1) {
    // Hotspot editor
    c.box(602, 84, 856, 74, 14, CARD);
    c.text(622, 108, "Hotspot name", 16, SOFT, false, LEFT);
    fit(c, 622, 137, savedSpot.empty() ? "Not set" : savedSpot, 24, 650, savedSpot.empty() ? AMBER : WHITE, true, LEFT, 0.7f);
    c.box(WF_SPOT_NAME.x, WF_SPOT_NAME.y, WF_SPOT_NAME.w, WF_SPOT_NAME.h, WF_SPOT_NAME.r, TEAL);
    c.text(WF_SPOT_NAME.x + WF_SPOT_NAME.w / 2, WF_SPOT_NAME.y + WF_SPOT_NAME.h / 2, "Edit", 22, BLACK);

    c.box(602, 168, 856, 74, 14, CARD);
    c.text(622, 192, "Hotspot password", 16, SOFT, false, LEFT);
    const std::string passDesc = savedSpotPass.empty() ? "Not set (8+ characters)" : "Saved (" + std::to_string(savedSpotPass.size()) + " characters)";
    fit(c, 622, 221, passDesc, 22, 650, savedSpotPass.empty() ? AMBER : WHITE, true, LEFT, 0.7f);
    c.box(WF_SPOT_PASS.x, WF_SPOT_PASS.y, WF_SPOT_PASS.w, WF_SPOT_PASS.h, WF_SPOT_PASS.r, TEAL);
    c.text(WF_SPOT_PASS.x + WF_SPOT_PASS.w / 2, WF_SPOT_PASS.y + WF_SPOT_PASS.h / 2, "Edit", 22, BLACK);

    c.box(WF_BACK.x, WF_BACK.y, WF_BACK.w, WF_BACK.h, WF_BACK.r, KEY);
    c.text(WF_BACK.x + WF_BACK.w / 2, WF_BACK.y + WF_BACK.h / 2, "Back", 22, WHITE);
    c.text(786, 278, "5 GHz network at 192.168.4.1 for your comma", 18, SOFT, false, LEFT);
    return;
  }

  if (wifiSub == 2) {
    // Saved / connected network actions: Connect or Disconnect, Change password, Forget
    const bool cur = !wifiSsid.empty() && joiningSsid == wifiSsid;
    c.box(602, 84, 856, 156, 14, CARD);
    fit(c, 624, 114, joiningSsid, 28, 810, WHITE, true, LEFT, 0.7f);
    c.text(624, 146, cur ? "Connected to this network" : "Saved home network  \u00b7  Not connected", 18, cur ? GREEN : TEAL, false, LEFT);
    c.box(WF_ACT_MAIN.x, WF_ACT_MAIN.y, WF_ACT_MAIN.w, WF_ACT_MAIN.h, WF_ACT_MAIN.r, cur ? KEY : TEAL);
    c.text(WF_ACT_MAIN.x + WF_ACT_MAIN.w / 2, WF_ACT_MAIN.y + WF_ACT_MAIN.h / 2, cur ? "Disconnect" : "Connect", 22, cur ? AMBER : BLACK);
    c.box(WF_ACT_PASS.x, WF_ACT_PASS.y, WF_ACT_PASS.w, WF_ACT_PASS.h, WF_ACT_PASS.r, KEY);
    c.text(WF_ACT_PASS.x + WF_ACT_PASS.w / 2, WF_ACT_PASS.y + WF_ACT_PASS.h / 2, "Change password", 21, WHITE);
    c.box(WF_ACT_FORGET.x, WF_ACT_FORGET.y, WF_ACT_FORGET.w, WF_ACT_FORGET.h, WF_ACT_FORGET.r, Rgb{66, 28, 34});
    c.text(WF_ACT_FORGET.x + WF_ACT_FORGET.w / 2, WF_ACT_FORGET.y + WF_ACT_FORGET.h / 2, "Forget", 22, RED);
    c.box(WF_BACK.x, WF_BACK.y, WF_BACK.w, WF_BACK.h, WF_BACK.r, KEY);
    c.text(WF_BACK.x + WF_BACK.w / 2, WF_BACK.y + WF_BACK.h / 2, "Back", 22, WHITE);
    c.text(786, 278, "Forget clears saved credentials so you can switch cleanly.", 17, SOFT, false, LEFT);
    return;
  }

  if (!isHome) {
    c.box(602, 84, 856, 156, 14, CARD);
    c.text(624, 118, savedSpot.empty() ? "Hotspot isn't set up yet" : ("Hotspot: " + savedSpot).c_str(), 26, savedSpot.empty() ? AMBER : WHITE, true, LEFT);
    c.text(624, 156, savedSpot.empty() ? "Tap Hotspot setup below to choose a name and password."
                                       : "Your comma joins this 5 GHz network for driving.", 19, SOFT, false, LEFT);
    c.text(624, 192, "Switch to Home above to scan for home Wi-Fi and install updates.", 18, FAINT, false, LEFT);
  } else if (wifiScanState == "scanning") {
    c.box(602, 84, 856, 156, 14, CARD);
    c.text(1030, 146, "Scanning for Wi-Fi networks\u2026", 26, TEAL);
    c.text(1030, 184, "This takes a few seconds.", 18, SOFT, false);
  } else if (wifiScan.empty()) {
    c.box(602, 84, 856, 156, 14, CARD);
    const std::string msg = !wifiScanState.empty() ? wifiScanState
                          : !savedHome.empty() ? "Saved home network: " + savedHome
                          : "No networks scanned yet";
    fit(c, 1030, 144, msg, 24, 800, !wifiScanState.empty() ? AMBER : WHITE, true, MIDDLE, 0.7f);
    c.text(1030, 184, "Tap Scan below to find nearby home Wi-Fi networks.", 18, SOFT, false);
  } else {
    const int pages = std::max(1, ((int)wifiScan.size() + 5) / 6);
    const int page = std::clamp(wifiPage, 0, pages - 1);
    const int start = page * 6;
    for (int k = 0; k < 6 && start + k < (int)wifiScan.size(); k++) {
      const WifiNet& n = wifiScan[(size_t)(start + k)];
      const Box b = netBox(k);
      const bool cur = !wifiSsid.empty() && n.ssid == wifiSsid;
      const bool saved = isSavedHome(n.ssid);
      c.box(b.x, b.y, b.w, b.h, b.r, cur ? Rgb{22, 52, 48} : CARD, 1, cur ? 2 : 0, TEAL);
      fit(c, b.x + 14, b.y + 25, n.ssid, 20, b.w - 44, WHITE, true, LEFT, 0.65f);
      c.dot(b.x + b.w - 18, b.y + 25, 6, cur ? GREEN : barsColour(n.dbm));
      std::string meta = cur ? "Connected" : saved ? "Saved" : barsWord(n.dbm);
      meta += n.secured ? "  \u00b7  WPA" : "  \u00b7  Open";
      fit(c, b.x + 14, b.y + 53, meta, 15, b.w - 28, cur ? GREEN : saved ? TEAL : SOFT, false, LEFT, 0.7f);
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

  const bool canScan = isHome && wifiScanState != "scanning";
  const bool hasSavedOrConn = isHome && (!wifiSsid.empty() || !savedHome.empty());
  c.box(WF_SCAN.x, WF_SCAN.y, WF_SCAN.w, WF_SCAN.h, WF_SCAN.r, canScan ? TEAL : KEY);
  c.text(WF_SCAN.x + WF_SCAN.w / 2, WF_SCAN.y + WF_SCAN.h / 2, wifiScanState == "scanning" ? "Scanning\u2026" : "Scan", 21, canScan ? BLACK : FAINT);
  if (hasSavedOrConn) {
    const bool conn = !wifiSsid.empty();
    c.box(WF_FORGET.x, WF_FORGET.y, WF_FORGET.w, WF_FORGET.h, WF_FORGET.r, conn ? KEY : Rgb{66, 28, 34});
    c.text(WF_FORGET.x + WF_FORGET.w / 2, WF_FORGET.y + WF_FORGET.h / 2, conn ? "Disconnect" : "Forget", 20, conn ? AMBER : RED);
  }
  const Box editB = hasSavedOrConn ? WF_EDIT : Box{744, 252, 224, 52, 12};
  c.box(editB.x, editB.y, editB.w, editB.h, editB.r, KEY);
  c.text(editB.x + editB.w / 2, editB.y + editB.h / 2, hasSavedOrConn ? "Hotspot" : "Hotspot setup", 20, WHITE);
}

bool Settings::wifiHubButton(float x, float y, Box& b) const {
  if (in(CLOSE_BTN, x, y)) { b = CLOSE_BTN; return true; }
  if (in(WF_SPOT, x, y)) { b = WF_SPOT; return true; }
  if (in(WF_HOME, x, y)) { b = WF_HOME; return true; }
  if (wifiSub == 1) {
    if (in(WF_SPOT_NAME, x, y)) { b = WF_SPOT_NAME; return true; }
    if (in(WF_SPOT_PASS, x, y)) { b = WF_SPOT_PASS; return true; }
    if (in(WF_BACK, x, y)) { b = WF_BACK; return true; }
    return false;
  }
  if (wifiSub == 2) {
    if (in(WF_ACT_MAIN, x, y)) { b = WF_ACT_MAIN; return true; }
    if (in(WF_ACT_PASS, x, y)) { b = WF_ACT_PASS; return true; }
    if (in(WF_ACT_FORGET, x, y)) { b = WF_ACT_FORGET; return true; }
    if (in(WF_BACK, x, y)) { b = WF_BACK; return true; }
    return false;
  }
  if (in(WF_SCAN, x, y)) { b = WF_SCAN; return wifiMode == "home" && wifiScanState != "scanning"; }
  const bool hasSavedOrConn = wifiMode == "home" && (!wifiSsid.empty() || !savedHome.empty());
  if (hasSavedOrConn && in(WF_FORGET, x, y)) { b = WF_FORGET; return true; }
  const Box editB = hasSavedOrConn ? WF_EDIT : Box{744, 252, 224, 52, 12};
  if (in(editB, x, y)) { b = editB; return true; }
  if (wifiMode == "home" && !wifiScan.empty() && wifiScanState != "scanning") {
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
  if (in(CLOSE_BTN, x, y)) { question = NOTHING; wifiSub = 0; return; }
  if (in(WF_SPOT, x, y)) {
    if (savedSpot.empty() || savedSpotPass.size() < 8) { wifiSub = 1; note = "Set a hotspot name and password first"; return; }
    if (wifiMode != "hotspot") { wifiAsked = 0; wifiSub = 0; note = "Switching to Hotspot"; }
    return;
  }
  if (in(WF_HOME, x, y)) {
    if (wifiMode != "home") { wifiAsked = 1; wifiSub = 0; note = "Switching to Home Wi-Fi"; }
    return;
  }
  if (wifiSub == 1) {
    if (in(WF_BACK, x, y)) { wifiSub = 0; return; }
    if (in(WF_SPOT_NAME, x, y)) { openKeyboard(KEY_SPOT_NAME, "Hotspot name", savedSpot.empty() ? deviceName : savedSpot, "Save", 1, 28); return; }
    if (in(WF_SPOT_PASS, x, y)) { openKeyboard(KEY_SPOT_PASS, "Hotspot pass", savedSpotPass, "Save", 8, 40); return; }
    return;
  }
  if (wifiSub == 2) {
    if (in(WF_BACK, x, y)) { wifiSub = 0; return; }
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
  const bool hasSavedOrConn = wifiMode == "home" && (!wifiSsid.empty() || !savedHome.empty());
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
      note = "Forgot saved home Wi-Fi";
    }
    return;
  }
  const Box editB = hasSavedOrConn ? WF_EDIT : Box{744, 252, 224, 52, 12};
  if (in(editB, x, y)) { readSavedWifi(); wifiSub = 1; return; }
  if (in(WF_SCAN, x, y)) {
    if (wifiMode != "home") { note = "Switch to Home mode to scan"; return; }
    if (wifiScanState != "scanning") { wifiScanAsked = true; wifiScanState = "scanning"; wifiPage = 0; }
    return;
  }
  if (wifiMode == "home" && !wifiScan.empty() && wifiScanState != "scanning") {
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
static const Box BT_SCAN{602, 252, 186, 52, 12}, BT_BOOKMARK{1064, 126, 194, 64, 12}, BT_FORGET{1270, 126, 168, 64, 12};

void Settings::drawBtHub(Canvas& c) const {
  c.box(584, 4, 888, 312, 18, PANEL);
  c.text(604, 29, "Bluetooth", 24, WHITE, true, LEFT);
  std::string sub = btState == "paired" ? ("Paired  \u00b7  " + btSays)
                  : btState == "ready"  ? "Ready  \u00b7  Native BluePilot 8 BLE"
                  : ("Off  \u00b7  " + btSays);
  fit(c, 604, 56, sub, 17, 500, btState == "paired" ? GREEN : SOFT, false, LEFT, 0.65f);
  if (!btAddr.empty()) c.text(1308, 41, btAddr.c_str(), 15, FAINT, false, RIGHT);
  c.box(CLOSE_BTN.x, CLOSE_BTN.y, CLOSE_BTN.w, CLOSE_BTN.h, CLOSE_BTN.r, KEY);
  c.text(CLOSE_BTN.x + CLOSE_BTN.w / 2, CLOSE_BTN.y + CLOSE_BTN.h / 2, "Close", 22, WHITE);

  if (btPairState == BpBle::PAIR_WORKING) {
    c.box(602, 84, 856, 156, 14, CARD);
    fit(c, 1030, 144, btPairMsg.empty() ? "Pairing\u2026" : btPairMsg, 26, 800, TEAL, true, MIDDLE, 0.7f);
    c.text(1030, 184, "Exchanging SPAKE2 key with BluePilot over BLE.", 18, SOFT, false);
  } else if (btState == "paired") {
    c.box(602, 84, 856, 156, 14, CARD);
    fit(c, 624, 122, "Paired: " + btSays, 28, btLive ? 420 : 620, GREEN, true, LEFT, 0.7f);
    c.text(624, 160, btLive ? "Live BluePilot 8 driving session active." : "Native BluePilot 8 BLE bond saved on this screen.", 19, SOFT, false, LEFT);
    c.text(624, 194, "Both your comma and screen can stay on normal Wi-Fi.", 18, FAINT, false, LEFT);
    if (btLive) {
      c.box(BT_BOOKMARK.x, BT_BOOKMARK.y, BT_BOOKMARK.w, BT_BOOKMARK.h, BT_BOOKMARK.r, TEAL);
      c.text(BT_BOOKMARK.x + BT_BOOKMARK.w / 2, BT_BOOKMARK.y + BT_BOOKMARK.h / 2, "Bookmark", 22, BLACK);
    }
    c.box(BT_FORGET.x, BT_FORGET.y, BT_FORGET.w, BT_FORGET.h, BT_FORGET.r, KEY);
    c.text(BT_FORGET.x + BT_FORGET.w / 2, BT_FORGET.y + BT_FORGET.h / 2, "Forget", 22, AMBER);
  } else if (btState == "off") {
    c.box(602, 84, 856, 156, 14, CARD);
    fit(c, 1030, 144, btSays == "Starting" ? "Starting Bluetooth\u2026" : btSays, 26, 800, AMBER, true, MIDDLE, 0.7f);
    c.text(1030, 184, "Onboard Pi 4 Bluetooth initializes in the background.", 18, SOFT, false);
  } else if (btScanState == "scanning") {
    c.box(602, 84, 856, 156, 14, CARD);
    c.text(1030, 144, "Scanning for BluePilot commas\u2026", 26, TEAL);
    c.text(1030, 184, "On your comma: Settings \u203a Companion \u203a Pair", 18, SOFT, false);
  } else if (btScan.empty()) {
    c.box(602, 84, 856, 156, 14, CARD);
    const std::string msg = !btScanState.empty() ? btScanState : "No commas found yet";
    fit(c, 1030, 144, msg, 24, 800, !btScanState.empty() ? AMBER : WHITE, true, MIDDLE, 0.7f);
    c.text(1030, 184, "Open Companion \u203a Pair on your comma, then tap Scan.", 18, SOFT, false);
  } else {
    const int pages = std::max(1, ((int)btScan.size() + 5) / 6);
    const int page = std::clamp(btPage, 0, pages - 1);
    const int start = page * 6;
    for (int k = 0; k < 6 && start + k < (int)btScan.size(); k++) {
      const BtDevice& d = btScan[(size_t)(start + k)];
      const Box b = netBox(k);
      const bool pairable = d.prio >= 2;
      c.box(b.x, b.y, b.w, b.h, b.r, pairable ? Rgb{22, 52, 48} : CARD, 1, pairable ? 2 : 0, TEAL);
      fit(c, b.x + 14, b.y + 25, d.name, 20, b.w - 44, WHITE, true, LEFT, 0.65f);
      c.dot(b.x + b.w - 18, b.y + 25, 6, pairable ? TEAL : d.prio == 1 ? GREEN : FAINT);
      const std::string meta = pairable ? "BluePilot \u00b7 Tap for code"
                             : d.prio == 1 ? ("BluePilot \u00b7 " + d.mac)
                             : d.mac;
      fit(c, b.x + 14, b.y + 53, meta, 15, b.w - 28, pairable ? TEAL : SOFT, false, LEFT, 0.7f);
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
    c.box(BT_SCAN.x, BT_SCAN.y, BT_SCAN.w, BT_SCAN.h, BT_SCAN.r, canScan ? TEAL : KEY);
    c.text(BT_SCAN.x + BT_SCAN.w / 2, BT_SCAN.y + BT_SCAN.h / 2, btScanState == "scanning" ? "Scanning\u2026" : "Scan", 22, canScan ? BLACK : FAINT);
    if (btScan.size() <= 6)
      c.text(808, 278, "Comma: Settings \u203a Companion \u203a Pair", 17, SOFT, false, LEFT);
  }
}

bool Settings::btHubButton(float x, float y, Box& b) const {
  if (in(CLOSE_BTN, x, y)) { b = CLOSE_BTN; return true; }
  if (btPairState == BpBle::PAIR_WORKING) return false;
  if (btState == "paired") {
    if (btLive && in(BT_BOOKMARK, x, y)) { b = BT_BOOKMARK; return true; }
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
  if (in(CLOSE_BTN, x, y)) { question = NOTHING; return; }
  if (btPairState == BpBle::PAIR_WORKING) return;
  if (btState == "paired") {
    if (btLive && in(BT_BOOKMARK, x, y)) {
      btBookmarkAsked = true;
      note = "Bookmarking drive moment\u2026";
      return;
    }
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
  c.text(604, 66, "6-digit code on comma", 17, SOFT, false, LEFT);
  for (int i = 0; i < 6; i++) {
    const float bx = 890 + i * 68.0f;
    const bool active = i == (int)typed.size();
    c.box(bx, 18, 56, 62, 10, FIELD, 1, active ? 2 : 1, active ? TEAL : Rgb{60, 72, 86});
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
    c.box(b.x, b.y, b.w, b.h, b.r, go && ready ? TEAL : KEY);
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

// ===== Device Hub =====
static const Box DEV_RENAME{1254, 98, 186, 64, 12};
static const Box DEV_MINUS{620, 234, 82, 54, 10}, DEV_PLUS{884, 234, 82, 54, 10}, DEV_EV{976, 234, 80, 54, 10};
static const Box DEV_WAKE_OFF{1102, 244, 162, 46, 10}, DEV_WAKE_ON{1274, 244, 168, 46, 10};

void Settings::drawDeviceHub(Canvas& c) const {
  c.box(584, 4, 888, 312, 18, PANEL);
  c.text(604, 29, "Device", 24, WHITE, true, LEFT);
  c.text(604, 56, "Customize this screen for your vehicle", 17, SOFT, false, LEFT);
  c.box(CLOSE_BTN.x, CLOSE_BTN.y, CLOSE_BTN.w, CLOSE_BTN.h, CLOSE_BTN.r, KEY);
  c.text(CLOSE_BTN.x + CLOSE_BTN.w / 2, CLOSE_BTN.y + CLOSE_BTN.h / 2, "Close", 22, WHITE);

  // Device Name card
  c.box(602, 82, 856, 96, 14, CARD);
  c.text(622, 102, "Device name", 16, SOFT, false, LEFT);
  fit(c, 622, 134, deviceName, 30, 610, WHITE, true, LEFT, 0.7f);
  const std::string host = hostSlug(deviceName) + ".local";
  c.text(622, 162, host.c_str(), 16, TEAL, false, LEFT);
  c.box(DEV_RENAME.x, DEV_RENAME.y, DEV_RENAME.w, DEV_RENAME.h, DEV_RENAME.r, TEAL);
  c.text(DEV_RENAME.x + DEV_RENAME.w / 2, DEV_RENAME.y + DEV_RENAME.h / 2, "Rename", 24, BLACK);

  // Fuel Tank card
  c.box(602, 190, 470, 112, 14, CARD);
  c.text(622, 212, "Fuel tank (for ~mpg)", 17, SOFT, false, LEFT);
  c.box(DEV_MINUS.x, DEV_MINUS.y, DEV_MINUS.w, DEV_MINUS.h, DEV_MINUS.r, KEY);
  c.box(DEV_MINUS.x + 25, DEV_MINUS.y + 24, 32, 6, 3, WHITE);
  char tankText[24];
  if (tankTenths <= 0) snprintf(tankText, sizeof tankText, "Off (EV)");
  else snprintf(tankText, sizeof tankText, "%.1f gal", tankTenths / 10.0f);
  fit(c, 793, 261, tankText, 28, 166, tankTenths <= 0 ? SOFT : WHITE, true, MIDDLE, 0.7f);
  c.box(DEV_PLUS.x, DEV_PLUS.y, DEV_PLUS.w, DEV_PLUS.h, DEV_PLUS.r, KEY);
  c.box(DEV_PLUS.x + 25, DEV_PLUS.y + 24, 32, 6, 3, WHITE);
  c.box(DEV_PLUS.x + 38, DEV_PLUS.y + 11, 6, 32, 3, WHITE);
  c.box(DEV_EV.x, DEV_EV.y, DEV_EV.w, DEV_EV.h, DEV_EV.r, tankTenths <= 0 ? TEAL : KEY);
  c.text(DEV_EV.x + DEV_EV.w / 2, DEV_EV.y + DEV_EV.h / 2, tankTenths <= 0 ? "Gas" : "EV", 20, tankTenths <= 0 ? BLACK : WHITE);

  // Startup Screen card
  c.box(1084, 190, 374, 112, 14, CARD);
  c.text(1102, 210, "Startup screen", 17, SOFT, false, LEFT);
  c.text(1102, 230, "BluePilot animation at power-on", 14, FAINT, false, LEFT);
  const bool wakeOn = get("wake") == 1;
  c.box(DEV_WAKE_OFF.x, DEV_WAKE_OFF.y, DEV_WAKE_OFF.w, DEV_WAKE_OFF.h, DEV_WAKE_OFF.r, !wakeOn ? TEAL : KEY);
  c.text(DEV_WAKE_OFF.x + DEV_WAKE_OFF.w / 2, DEV_WAKE_OFF.y + DEV_WAKE_OFF.h / 2, "Off", 20, !wakeOn ? BLACK : WHITE);
  c.box(DEV_WAKE_ON.x, DEV_WAKE_ON.y, DEV_WAKE_ON.w, DEV_WAKE_ON.h, DEV_WAKE_ON.r, wakeOn ? TEAL : KEY);
  c.text(DEV_WAKE_ON.x + DEV_WAKE_ON.w / 2, DEV_WAKE_ON.y + DEV_WAKE_ON.h / 2, "On", 20, wakeOn ? BLACK : WHITE);
}

bool Settings::deviceHubButton(float x, float y, Box& b) const {
  for (const Box& k : {CLOSE_BTN, DEV_RENAME, DEV_MINUS, DEV_PLUS, DEV_EV, DEV_WAKE_OFF, DEV_WAKE_ON})
    if (in(k, x, y)) { b = k; return true; }
  return false;
}

void Settings::tapDeviceHub(float x, float y) {
  if (in(CLOSE_BTN, x, y)) { question = NOTHING; return; }
  if (in(DEV_RENAME, x, y)) { openKeyboard(KEY_NAME, "Device name", deviceName, "Save", 1, 20); return; }
  if (in(DEV_MINUS, x, y)) {
    tankTenths = tankTenths <= 80 ? 0 : tankTenths - 2;
    save();
    return;
  }
  if (in(DEV_PLUS, x, y)) {
    tankTenths = tankTenths <= 0 ? 80 : std::min(360, tankTenths + 2);
    save();
    return;
  }
  if (in(DEV_EV, x, y)) {
    tankTenths = tankTenths <= 0 ? 138 : 0;
    save();
    return;
  }
  if (in(DEV_WAKE_OFF, x, y)) { at("wake").value = 0; save(); return; }
  if (in(DEV_WAKE_ON, x, y)) { at("wake").value = 1; save(); return; }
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
  c.box(824, 14, 488, 50, 10, FIELD, 1, 2, TEAL);
  const bool empty = typed.empty();
  const std::string shown = empty ? (keyMin >= 8 ? "8+ characters" : "Type here") : (typed + "|");
  fit(c, 838, 39, shown, 24, 460, empty ? FAINT : WHITE, !empty, LEFT, 0.65f);

  const bool ready = (int)typed.size() >= keyMin;
  for (const KeyDef& k : keyboardKeys(keyLayer, keyAction.c_str())) {
    const bool done = k.act == 5;
    const bool shiftLit = k.act == 1 && (keyLayer == 1 || keyLayer == 3);
    const Rgb bg = done ? (ready ? TEAL : Rgb{32, 38, 46}) : shiftLit ? TEAL : KEY;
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
      } else if (keyTarget == KEY_SPOT_NAME) {
        savedSpot = typed;
        writeWifiFile(wifiDir() + "/hotspot", savedSpot, savedSpotPass);
        if (savedSpotPass.size() >= 8 && wifiMode == "hotspot") wifiAsked = 0;
        tell("Hotspot name saved");
      } else if (keyTarget == KEY_SPOT_PASS) {
        savedSpotPass = typed;
        if (savedSpot.empty()) savedSpot = deviceName;
        if (writeWifiFile(wifiDir() + "/hotspot", savedSpot, savedSpotPass)) {
          if (wifiMode == "hotspot") wifiAsked = 0;
          tell("Hotspot password saved");
        } else note = "Could not save hotspot";
      }
      typed.clear();
      question = keyReturn;
      return;
    }
  }
}
