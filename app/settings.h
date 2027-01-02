// The settings: what they are, what they are set to, and their pages.
#pragma once
#include <algorithm>
#include <string>
#include <vector>

#include "canvas.h"
#include "drive.h"
#include "flags.h"
#include "history.h"
#include "link.h"
#include "menu.h"

struct Setting {  // one of Tina's own; the comma's are in Menu
  const char *key, *name;
  std::vector<const char*> options;
  int value;
};

struct Update {  // what tina-update says it is doing, see its /run/update
  enum State { UNKNOWN, CHECKING, NOTHING, NONE, READY, GETTING, INSTALLING, RESTARTING, TRYING, DONE, FAILED } state = UNKNOWN;
  std::string version, more, releaseNote;
  int sizeMb = 0, percent = 0;
  long long doneBytes = 0, totalBytes = 0, speedBps = 0;
  void read(const std::string& line);
  bool busy() const { return state >= GETTING && state <= TRYING; }  // with one that can't be stopped
  bool older(const std::string& than) const;
};

struct WifiNet {
  std::string ssid;
  int dbm = -90;
  bool secured = true;
};

struct BtDevice {
  std::string mac, name;
  int prio = 0;  // 2: BP-XXXX pairing window, 1: BluePilot/comma, 0: other BLE
};

struct Pi {  // about the computer itself; a dash on the screen for what isn't known
  float hot = 0;              // the processor, in Celsius
  int busy = -1, mhz = 0;     // the processor, all four parts of it together, in %
  int cores[4] = {-1, -1, -1, -1};  // and each by itself
  std::vector<float> busyWas, hotWas;  // over the last minute, oldest first
  static constexpr int KEEPS = 60;     // a second apart
  int memoryUsed = -1, memoryAll = 0;  // MB
  float filesUsed = -1, filesAll = 0;  // MB, where Tina keeps settings
  float card = 0;             // the whole SD card, GB
  int minutes = 0;            // since it was turned on
  int power = -1;             // what the board says: bit 0 too little now, 1 to 3 slowed down now, 16 and up the same since it started; -1 not known
  bool lowNow() const { return power > 0 && (power & 1); }
  bool lowBefore() const { return power > 0 && (power & 1 << 16); }
  bool slowed() const { return power > 0 && (power & 0xe); }
  int signal = 0;             // of the Wi-Fi at home, dBm; 0: not known
  std::string update;         // the line in /run/update
  long long updateNews = 0;   // and when it was written: it can say the same thing again
  std::string address, wifi = "off", wifiSays = "Starting", wifiSsid;
  std::vector<WifiNet> wifiScan;
  std::string wifiScanState;  // "", "scanning", or error text
  long long wifiScanNews = 0;
  std::string bt = "off", btSays = "Starting", btAddr;
  std::vector<BtDevice> btScan;
  std::string btScanState;    // "", "scanning", or error text
  long long btScanNews = 0;
};
struct Health : Pi {  // and about Tina, for Status
  float fps = 0, drawMs = 0;
  int touchX = -1, touchY = -1;  // where the last finger landed
  std::string comma;  // its address
  Link::Pin pin = Link::NO_PIN;  // what it said about the PIN
  std::string version = "desk build";
  int btPairState = 0, btPairSeq = 0;  // BpBle::PairState
  std::string btPairMsg;
  bool btLive = false;
};

struct Machine {  // the comma's own computer, as it says itself; a dash for what it doesn't
  enum { NOT_YET, SAYS, OLD } is = NOT_YET;  // old: the add-on on it is from before this
  float age = 1e9f;                     // seconds since it last said so
  std::vector<float> cores;             // %
  float busy = NAN, graphics = NAN, memory = NAN, fan = NAN;  // %
  float processorHot = NAN, graphicsHot = NAN, memoryHot = NAN, hottest = NAN, stops = NAN;  // Celsius; stops: from there it won't drive
  float memoryAll = NAN, disk = NAN, free = NAN;  // MB, GB, GB
  int heat = -1, minutes = -1;          // heat: 0 fine, 1 and up too hot
  std::string bluepilot;
  std::vector<float> busyWas, hotWas;   // the last ten minutes, oldest first
  bool nearly = false;                  // almost too hot
  void hear(const Json& j);
  void step(float dt);
 private:
  float next = 0;
};

const char* pinProblem(Link::Pin pin);  // why the comma would take nothing now, or nullptr

class Settings {
 public:
  Settings();
  void open(const std::string& file);  // reads what was saved, and saves there from now on
  int get(const char* key) const;
  void save() const;
  int preset = -2;                     // of the four amounts over the limit, see Preset
  enum When { AUTO, DAY, NIGHT, MANUAL };  // what "when" can be
  enum MapLook { AS_OUTSIDE, DARK, LIGHT };  // what "map" can be
  // What the slider shows, 0 to 1, and to 1.2 with the picture lifted; outside as in Drive. itself: by the truck's sensor, whatever was set.
  float bright(float outside, bool itself = false) const;
  float light(float outside, bool itself = false) const;    // how bright it should look, 0 to 1, and past it when lifted
  static float lift(float light);      // how much of that is the picture's part, 0 to 1

  static constexpr int PAGES = 5, CELLS = 10, FAVORITES = CELLS;  // tiles on a page
  void draw(Canvas& c, int page, const Drive& d, const History& h, const Health& health);
  bool tap(int page, float x, float y);  // true if something changed
  bool buttonAt(int page, float x, float y, Box& b) const;  // what a finger is on, to show it being pressed
  static void drawTabs(Canvas& c, float lit);  // lit: which tab, also in between two
  static int tabAt(float x, float y);  // or -1
  bool restartAsked = false;           // said yes to
  const char* updateAsked = nullptr;   // "look" or "get", for tina-update
  int wifiAsked = -1;                  // 1 home, 2 disconnect
  bool wifiScanAsked = false;          // run tina-wifi scan
  bool wifiForgetAsked = false;        // run tina-wifi forget
  std::string wifiForgetSsid;          // empty = forget all saved home networks
  bool btScanAsked = false;            // run tina-bt scan
  bool btForgetAsked = false;          // run tina-bt forget
  bool btBookmarkAsked = false;        // send native BP8 bookmark (op 12)
  bool btCodeAsked = false;            // send 0x01 over BLE so comma displays its 6-digit code
  bool btPairAsked = false;            // pair native BP8 BLE with 6-digit code
  std::string btPairMac, btPairName, btPairCode;
  bool nameChanged = false;            // deviceName changed; apply hostname live
  std::string deviceName = "BluePilot";
  int tankTenths = 138;                // tenths of a gallon for ~mpg (0 = off / EV)
  float tankGallons() const { return tankTenths / 10.0f; }
  static std::string hostSlug(const std::string& name);
  bool asking() const { return question != NOTHING; }  // "are you sure" is up, and takes every tap
  void forget() { question = NOTHING; typed.clear(); updateAutoOpened = flagSure = false; wifiSub = 0; flagAt = 0; btTargetMac.clear(); btTargetName.clear(); }
  Menu menu;                           // the comma's own settings
  Flags flags;
  Machine machine;
  bool commaOpen() const { return question == DETAILS && commaTab; }
  void flagged() { flagAt = 0; flagSure = false; }  // a new one is on top
  enum Where { AWAY, DEMO, ASKING, NO_MENU, THERE } where = AWAY;  // is the comma there with them
  Link::Pin pinIs = Link::NO_PIN;
  bool listing(int page) const { return where == THERE && page <= 2 && (inside(page) || sheets(page) > 1); }  // then a swipe turns its sheets
  void turn(int page, int by);         // to the next sheet, or the one before
  void closeList() { for (Place& p : places) p = Place(); }
  bool updating() const { return question == UPDATES || question == CONFIRM_UPDATE; }
  bool autoUpdateOpen() const { return question == CONFIRM_UPDATE && updateAutoOpened; }
  void syncUpdate(const Health& hp, const Drive& d);
  bool shouldPromptUpdate() const;
  void openUpdateConfirm(bool autoOpened);
  bool closeAfterUpdate = false;       // close settings after dismissing an auto-opened update prompt
  bool typing() const { return question == PIN || question == KEYBOARD || question == BT_CODE; }  // keep where the fingers go to ourselves
  std::string pin;                     // the comma's, as typed here; kept beside the settings
  bool pinTyped = false;               // there is a new one to try
  void keepPin(bool keep) const;       // or throw the file away
  const char* note = nullptr;          // something to tell, set by a tap
  void tell(const std::string& what) { told = what; note = told.c_str(); }
 private:
  enum Question { NOTHING, RESTART, PIN, PICK, UPDATES, CONFIRM_UPDATE, WIFI, DEVICE, KEYBOARD, BLUETOOTH, BT_CODE, CONNECTION, STATUS, LOG, PRESSES, DETAILS, FLAGS };  // those from STATUS on are Status
  Question question = NOTHING, wifiFrom = NOTHING;  // what is up over the page; and what Wi-Fi goes back to
  Setting& at(const char* key);
  const Setting& at(const char* key) const;
  void tile(Canvas& c, const Box& b, const char* name, const char* value, Rgb colour, bool plain = false, int choices = 0, int on = 0) const;
  static int tabUnder(float x);        // the tab that is there or right above
  void ask(Canvas& c, const Drive& d, const History& h, const Health& hp) const;
  void pad(Canvas& c) const;
  // updates.cpp:
  const char* updateKey() const;       // what the big button does now, or nullptr
  std::string updateSays(Rgb& k) const;  // on the card under Setup
  const char* updateMore() const;
  void drawUpdates(Canvas& c) const;
  bool updateButton(float x, float y, Box& b) const;
  void tapUpdates(float x, float y);
  void drawUpdateConfirm(Canvas& c) const;
  bool updateConfirmButton(float x, float y, Box& b) const;
  void tapUpdateConfirm(float x, float y);
  // setup.cpp: the cards, what they open, and the keyboard they share
  void drawSetup(Canvas& c, const Health& hp) const;
  void tapSetup(float x);
  void openWifi(Question from);
  void drawConnection(Canvas& c) const;
  bool connectionButton(float x, float y, Box& b) const;
  void tapConnection(float x, float y);
  void syncWifi(const Health& hp);
  void readSavedWifi();
  void drawWifiHub(Canvas& c) const;
  bool wifiHubButton(float x, float y, Box& b) const;
  void tapWifiHub(float x, float y);
  void syncBt(const Health& hp);
  void drawBtHub(Canvas& c) const;
  bool btHubButton(float x, float y, Box& b) const;
  void tapBtHub(float x, float y);
  void drawBtCode(Canvas& c) const;
  bool btCodeButton(float x, float y, Box& b) const;
  void tapBtCode(float x, float y);
  void drawDeviceHub(Canvas& c) const;
  bool deviceHubButton(float x, float y, Box& b) const;
  void tapDeviceHub(float x, float y);
  void openKeyboard(int target, const std::string& title, const std::string& initial, const char* action, int minLen, int maxLen);
  void drawKeyboard(Canvas& c) const;
  bool keyboardButton(float x, float y, Box& b) const;
  void tapKeyboard(float x, float y);
  // status.cpp:
  struct Said { const char* word; Rgb colour; std::string title, says; };
  Said conn{"Starting", SOFT, "", ""}, health = conn;  // the link to the comma; and that, or what is wrong with the screen itself
  void syncStatus(const Drive& d, const Health& hp);
  void drawStatus(Canvas& c, const Drive& d, const Health& hp) const;
  void drawLog(Canvas& c, const History& h, bool presses) const;
  bool commaTab = false;    // of Details
  void drawDetails(Canvas& c, const Drive& d, const Health& hp) const;
  void drawMachine(Canvas& c, const Drive& d) const;
  // flags.cpp:
  int flagAt = 0;           // the one that is open
  bool flagSure = false;    // a second tap deletes it
  int flagRows() const;
  void drawFlags(Canvas& c) const;
  bool flagsButton(float x, float y, Box& b) const;
  void tapFlags(float x, float y);
  bool statusButton(float x, float y, Box& b) const;
  void tapStatus(float x, float y);
  // comma.cpp, for pages 0 to 2:
  struct Line { int item; std::string name; int count; };  // a setting; or -1 and what opens to so many of them; or GONE and which favorite
  struct Place { std::string section, group; int sheet = 0, before[2] = {0, 0}; } places[3];  // what is open; before: the sheets it came from
  enum { NONE = -1, BACK = -2, MORE = -3, GONE = -4 };
  std::vector<Menu::Section> sections(bool aicbm) const;
  std::vector<Line> lines(int page) const;
  bool inside(int page) const;
  void back(int page);
  int perSheet(int page, int all) const;
  int sheets(int page) const;
  int cell(int page, int k, const std::vector<Line>& all) const;
  void drawComma(Canvas& c, int page);
  bool commaButton(int page, float x, float y, Box& b) const;
  void tapComma(int page, float x, float y);
  int pickAt(float x, float y, Box& b) const;
  void drawPick(Canvas& c) const;
  void tapPick(float x, float y);
  const char* notThere() const;
  struct Star { std::string key, name; };
  std::vector<Star> stars;             // the favorites, kept in Tina's file; the name is for when the comma no longer has it
  std::vector<Star>::iterator starred(const std::string& key) { return std::find_if(stars.begin(), stars.end(), [&](const Star& s) { return s.key == key; }); }
  std::string picked, told;
  float draft = 0;
  std::vector<Setting> all;
  std::string path, typed;
  float level = 1;          // the slider when it was last drawn
  enum KeyTarget { KEY_NAME, KEY_WIFI_PASS };
  Update update;
  std::string version, promptedVersion;
  long long updateNews = -1;
  bool homeThere = false, rolling = false;  // the home Wi-Fi works; the truck is moving
  bool atHome = false;      // the Wi-Fi mode when the page was last drawn
  bool updateAutoOpened = false;
  // setup.cpp state
  std::string wifiMode = "off", wifiSays = "Starting", wifiSsid, wifiScanState;
  std::vector<WifiNet> wifiScan;
  long long wifiScanNews = -1;
  std::string savedHome, joiningSsid;
  std::vector<std::string> savedHomes;
  bool isSavedHome(const std::string& ssid) const;
  int wifiSub = 0, wifiPage = 0;  // wifiSub: 0 networks, 2 saved network actions
  std::string btState = "off", btSays = "Starting", btAddr, btScanState;
  std::vector<BtDevice> btScan;
  long long btScanNews = -1;
  int btPage = 0;
  int btPairState = 0, btPairSeq = 0;
  std::string btPairMsg;
  bool btLive = false;
  std::string btTargetMac, btTargetName;
  int keyTarget = KEY_NAME, keyLayer = 0, keyMin = 1, keyMax = 32;  // keyLayer: 0 lower, 1 upper, 2 nums, 3 syms
  std::string keyTitle, keyAction;
  Question keyReturn = NOTHING;
};

void star(Canvas& c, float x, float y, float size, bool full, Rgb under);
Box cellBox(int k);               // of the ten tiles
int cellAt(float x, float y);     // or -1
void fit(Canvas& c, float x, float y, const std::string& s, float size, float wide, Rgb k, bool bold = true, Align a = LEFT, float least = 0.74f);
inline constexpr Box BACK_BTN{598, 14, 118, 54, 12};  // on every page that Setup opens
void subPage(Canvas& c, const std::string& title, const std::string& says, Rgb k = SOFT);  // such a page, still empty
void chevron(Canvas& c, float x, float y, Rgb k);
Box setupBox(int k);              // of the five cards
const char* signalWord(int dbm);  // of the Wi-Fi
void dots(Canvas& c, float mid, float y, int n, int on);
void numbersColumn(Canvas& c, const Drive& d);  // speed, limit and target, beside every page but the road
