// Everything on the strip: the keys on the left, and on the right the views to swipe between or the settings.
#pragma once
#include "alerts.h"
#include "canvas.h"
#include "drive.h"
#include "history.h"
#include "map.h"
#include "settings.h"
#include "views.h"
#include "waking.h"

#include "orders.h"

constexpr int WIDE = 1480, TALL = 320, KEYS = 454;  // the keys take the first 454 columns

class Panel {
 public:
  Panel(Drive& d, History& h, Settings& s);
  void down(float x, float y);  // a finger lands; keys act right away, as a moving truck makes fingers slip
  void move(float x, float y);
  void up();
  void draw(Canvas& c, float dt, const Health& health);
  void wake() { waking = 0; }   // play the startup screen; a touch skips it
  void skipWake() { waking = WAKE_LASTS; }
  bool simple() const { return !drive.sunny && !more && drive.mode != Drive::DEMO && waking >= WAKE_LASTS; }  // the screen for when sunnypilot is off
  std::string where() const;    // for the log
  void talk(Link& link, float dt);  // takes what was tapped to the comma, and brings its settings; after the drive has heard the news
  Preset preset;                // and the one of the four amounts it keeps to
  Orders orders;                // what the keys ask of A-ICBM
  MapView map;
 private:
  struct Slider {  // pages side by side
    int pages, goal = 0;
    float at = 0, speed = 0;
    void step(float dt, bool held);
    void let(float enough = 0.5f);  // go: on to the next page if it came that far, or back
  };
  struct Page { Canvas c{WIDE, TALL}; float age = 1e9f; };  // as it was last drawn
  void drawAll(Canvas& c, float dt, const Health& health);  // the normal screens
  void drawPlain(Canvas& c, float dt);                      // the simple one
  void drawKeys(Canvas& c, bool onlyMenu);
  void drawAmount(Canvas& c);   // what is set, and the bar to choose it from
  void sleepy(Canvas& c, int x0, int x1, int y0, int y1);  // darker, where the keys can't do anything now
  void drawNumbers(Canvas& c);
  void drawRoadView(Canvas& c, bool map);  // the road, or the map; both with the same cards
  void drawPress(Canvas& c, float dt);
  void shift(float dt);        // into reverse and out of it
  void refresh(Page& p, bool settings, int i, const Health& health);
  void drawSettings(Canvas& c, const Health& health);
  void drawViews(Canvas& c, const Health& health);
  const Canvas& viewPage(int view, const Health& health);  // drawn again if it is too old
  void toView(int group, int row);  // right away
  void settle();               // which group is in sight, and its rows
  int view() const { return viewAt(group, std::clamp((int)lroundf(rows.at), 0, ROWS[group] - 1), drove); }  // the one in sight
  float fromRoad() const { return std::max(fabsf(views.at), group ? 1.0f : std::max(-rows.at, rows.at - (float)MAP)); }  // 0: the road, or the map, is all there is
  void scrollBy(float dt);
  bool drawTiles(Canvas& c, const Health& health);  // the settings while they change; false when they are at rest
  void openPage(int page);     // right away, however far it is
  void told(const std::string& what, float seconds = 2.5f) { note = seconds; noteText = what; }
  void pressed(int key, const char* name);  // tells A-ICBM and the history
  const char* cannot(int key) const;  // why a key can't do anything now, or nullptr
  Drive& drive;
  History& history;
  Settings& settings;
  Link::Pin pin = Link::NO_PIN;
  Canvas keys{KEYS, TALL}, below{WIDE, TALL};
  std::vector<Page> viewPages, settingPages;
  int flagKey() const;         // -1: Pause is there instead; 0: ready; from 1 up: how much is saved
  int drawn[12] = {-99};
  int held = -1;
  struct Bar {  // the four amounts side by side, and the bubble that slides over them; a finger can take it along
    float at = -1, speed = 0, full = 1, lift = 0;  // full: 1 the bubble on one of them, 0 only a mark below, for an amount in between
    bool held = false, moved = false, automatic = false;
    float from = 0, grab = 0, to = 0;  // where the finger landed, how far from the bubble's middle, and where it wants it
    int over = -1;             // the one that the finger would choose
  } bar;
  bool slideBar(float dt);     // false: nothing moved
  struct Strip {  // with AUTO off: every 5 mph, side by side, around how fast it goes. A swipe looks further, a tap sets one.
    float at = 0, speed = 0, goal = 0;  // the one in the middle, counted from the slowest
    float set = 0, setSpeed = 0, full = 1;  // where the bubble is, and what it is, as in Bar
    int near = -1;             // the one closest to how fast it goes; -1: not shown yet
    bool held = false, moved = false;
    float from = 0, fromAt = 0, last = 0, lastMoved = 0, let = -99;  // let: when a finger last left it
    float seen[4] = {-99};     // at, set, full and near as drawn: a finger moves it in between two pictures
  } strip;
  bool rollStrip(float dt);    // the same for it
  void drawStrip(Canvas& c);
  Slider views{GROUPS}, rows{ROWS[0]}, sets{Settings::PAGES};  // views goes sideways over the groups, rows up and down in one
  int group = 0;               // the one that rows is in; the others show their first
  bool drove = false;          // far enough to look back on, when parked
  enum { SIDEWAYS, UPDOWN, LIST_ } way = SIDEWAYS;  // what the finger moves: only one at a time
  float scroll = 0, scrollSpeed = 0, scrollFrom = 0, scrollDrawn = 0;  // the list of what happened
  int listed = 0;              // how many it had
  bool open = false;   // the settings
  float raised = 0, rising = 0;  // how far they have slid up, and how fast that is changing
  Canvas before{WIDE, TALL};     // a settings page as it was before a tap, to blend from
  int blendPage = -1;
  float blend = 1;
  int glide = 0;               // the tiles come in from the right (1) or the left (-1); 0: they change where they are
  float litTab = 0;            // where the tabs' light is
  Canvas keysBefore{KEYS, TALL};
  float keyBlend = 1;
  float waking = 99;             // seconds into the startup screen
  int ready = 0;                 // pages drawn ahead of time, so that the first look at one is as smooth as the rest
  bool finger = false, dragging = false;
  float fromX = 0, fromY = 0, fromAt = 0, lastX = 0, lastMoved = 0, clock = 0, touched = 0;
  float mapNight = -1;         // how dark the map is, 0 to 1; its setting can differ from the road's
  AlertShow alerts;            // BluePilot's, when they take more than a card
  float laneFor = 0, blockedL = 0, blockedR = 0;  // seconds of this lane change; how red each side is
  float sideL = 0, sideR = 0, reason = 0, note = 0;
  std::string noteText;
  float swipe = 0;             // across a list
  struct Press {  // the button under the finger
    Box box;
    float x = 0, y = 0, age = 0, depth = 0;  // depth: 0 up to 1 pushed in
    bool on = false, down = false, asking = false;
  } press;
  bool markAsked = false;      // a bookmark, under Setup
  bool lostIt = false;         // the comma went away on the road: no show then, it would only distract
  float cats = 0;              // seconds that the garage has been in sight
  Reversing back;
  Behind tail;                 // someone close behind, while driving
  float backing = 0;           // 0 up to 1 when the reverse picture has taken over
  bool inReverse = false;
  int groupBefore = 0, rowBefore = 0;
  Canvas behind{WIDE, TALL};
  bool more = false;           // the normal screens were asked for, for this drive
  bool plain = false;          // the simple one is what was drawn last
  bool clockRan = false;       // the truck was on: when its clock has been gone for a while, that drive is over
  float clockGone = 0, plainCats = 0, plainAge = 1e9f, fade = 1;
  Page plainPage;
  Canvas faded{WIDE, TALL};    // what was there before one took the other's place
  Canvas under{WIDE, TALL};  // the button, taken from the picture to draw it pushed in
  // What A-ICBM is doing and why, or what is wrong. kind: what it is about, as only something more urgent takes its place too soon.
  struct Reason { char title[40] = "", one[56] = "", two[56] = ""; Rgb colour = AMBER; int kind = 0, urgent = 0; float want = 0, least = 0; } why;
  enum { NOTHING, GONE, WARNING, OFF, PAUSED, SAYS, LANE_, FLAGGED, NOTICE, CURVE, CAR, ROAD_, SHARP, NEXT, LIMIT };
  static constexpr float READING = 6;  // seconds that it stays at least
  bool explain(float dt);      // which one to show; false: none
  bool routine() const { return why.kind > NOTICE; }  // it can wait while someone is close behind
  void says(Reason& r, const Drive::Alert& a) const;  // BluePilot's own words on it
  void news(Reason& r, float dt);  // what there is to tell now; kind NOTHING: nothing
  float shownFor = 0;
  float reasonX() const;       // where its card begins
  float limitWas = -1, limitNew = 0;  // seconds left to tell about a new speed limit
};
