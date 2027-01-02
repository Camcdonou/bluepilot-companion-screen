// What is going on: from the comma, or from a pretend drive while the demo is on.
#pragma once
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "json.h"

#if __FINITE_MATH_ONLY__
#error "Build with -fno-finite-math-only: what isn't known is NAN here, and without that it passes for a number"
#endif

struct Bend { float start, length, radius; };  // metres along the road; a negative radius turns left

// What the truck itself says. NAN, -1 or empty: it doesn't, and then the screen shows a dash.
struct Truck {
  float rpm = NAN, wheelKw = NAN;       // the engine; and the power at the wheels, below 0 while they feed the battery
  float gas = NAN;                      // % of a tank, evened out: the float splashes about. A full one says up to 104
  float outside = NAN, inside = NAN, engine = NAN;  // Fahrenheit
  float battery = NAN;                  // the hybrid one, %
  float tire[4] = {NAN, NAN, NAN, NAN};  // psi: left and right in front, then behind
  float faster = NAN, left = NAN;       // how hard it pushes: speeding up and to the left, in g
  float pedal = NAN, brake = NAN;       // gas pedal in %; brakes in Nm
  int braking = -1;                     // a foot on the brake: 1 yes, 0 no
  float rear = NAN;                     // how hard the rear wheels are coupled in, Nm
  int grip = -1;                        // 1 good, 0 some wheels turn much faster than others
  float odometer = NAN;                 // km
  std::string mode;                     // Normal, Eco, ...
  int hour = -1, minute = 0;            // the clock on its dash
  bool doors = false;                   // it says which are open:
  std::vector<std::string> open;        // tailgate, hood, driver, passenger, rear_left, rear_right
  const char* opened() const;           // the one to tell about, in words; nullptr: none
  int lowTire(float& psi, float& others) const;  // one well below the rest, or -1; Ford's own number for them isn't known
};

struct Drive {
  enum Mode { LOOKING, LIVE, LOST, DEMO } mode = LOOKING;  // LOST: it was there a moment ago
  float away = 0;                // seconds since the comma last answered, or since the start
  bool answers = false;          // the comma does, whether A-ICBM runs or not
  bool nativeOnly = false;       // true when receiving stock BluePilot 8 BLE only (no optional add-on)
  bool numbers() const { return mode == LIVE || mode == DEMO; }  // otherwise nothing on the screen may look like one

  float mph = 0, limit = 0;      // limit 0: not known
  float limitUsed = 0;  // the one A-ICBM goes by for its amount over the limit; 0: none
  bool automatic = true, paused = false, engaged = false, off = false, braking = false;  // off: A-ICBM's own switch
  bool sunny = true;             // sunnypilot is on, as far as is known; kept while the comma is away
  int offsetSaid = 0;            // the amount by A-ICBM's last word; `offset` can already be what was just asked for
  int preset = -1;               // which of the four amounts it is meant to be, whatever the limit; -1: one set by hand
  static constexpr int SLOWEST = 15, FASTEST = 85;  // that A-ICBM takes, in mph
  int offset = 0, set = 0;       // over the limit with AUTO on; my own speed with it off, 0: none yet
  float target = 0;              // what A-ICBM asks for, mph; 0: nothing
  enum Why { STEADY, CURVE, CAR, MODEL_SLOWS } why = STEADY;
  float curveIn = 0;             // seconds until the curve; NAN: not known
  int bends = 0;                 // the curve that is coming: 1 to the right, -1 to the left, 0 not known
  float lead = 0, leadSeconds = 0, leadMph = 0;  // metres to the car ahead, 0: none
  bool besideLeft = false, besideRight = false;
  // What BluePilot itself has to say. How serious it is decides how much of the strip it takes.
  struct Alert {
    enum Level { NONE, CARD, LOUD, FIRM, ALL } level = NONE;
    enum Icon { SIGN, EYE, WHEEL, BRAKE } icon = SIGN;
    std::string title, detail;
    bool amber = false;
  } alert;
  void hearAlert(const std::string& title, const std::string& detail, const std::string& status, const std::string& size, const std::string& event);  // after laneTo is known
  int laneTo = 0;                // the lane it changes to: -1 left, 1 right, 0 none
  bool laneWaits = false;        // for a nudge on the wheel
  bool laneBlocked = false;      // someone is there
  enum Notice { NO_NOTICE, GREEN_LIGHT, LEAD_LEFT } notice = NO_NOTICE;
  bool reverse = false, parked = false;
  float steer = NAN;             // degrees the wheel is turned, left is positive
  bool sensed = false;           // the truck's rear sensors work, and these are what they say:
  int near[4] = {15, 15, 15, 15};  // left corner, left, right, right corner: 14 far to 1 touching, 15 nothing
  bool crossLeft = false, crossRight = false;  // someone is about to pass behind
  std::string street;            // what you are on, from the map; empty: it doesn't say
  int nextLimit = 0;             // the speed limit that is coming, 0: none known
  float nextLimitIn = 0;         // metres
  int bendMph = 0;               // a tight bend on the map: what it is good for, 0: none
  float bendIn = 0;              // metres
  bool bendRight = false;
  // Where the truck is, for the map on Tina's own card: degrees, and the way it heads, radians from north to the right.
  struct Here { bool known = false; int news = 0; double lat = 0, lon = 0; float head = 0, age = 0; std::vector<std::pair<float, float>> way; } here;  // way: the road ahead, metres east and north of there
  bool oneWay = false;           // the road you are on
  float night = 0;               // 0 day to 1 night
  float outside = -1;            // how light it is, by the truck's sensor: 0 night to 5 day, in between while it changes; -1 not known yet
  double along = 0;              // metres driven
  float turned = 0;              // radians, for the sky
  float wants = NAN, does = NAN; // speeding up (or braking, below 0) asked for and really happening, m/s2
  float modelMph = NAN;          // the speed the model wants two seconds from now
  float clock = 0;               // seconds since the start
  Truck truck;
  float mpg = NAN;               // on this tank
  enum Power { UNKNOWN, STILL, ELECTRIC, GAS, CHARGING };
  Power power() const;           // what it runs on

  // What the model sees: points as metres ahead and metres to the left. The road's own lines are drawn from `way`.
  struct Line { std::vector<std::pair<float, float>> at; float sure = 1; };
  std::vector<Line> lanes, edges;
  Line path;

  bool cruising() const { return engaged && !paused && !off && target > 0; }
  float wanted() const { return automatic && limit > 0 ? limit + offset : (float)set; }
  // The four amounts, by the limit: below 35, below 55 and from there up.
  static constexpr int ZONES = 3;
  static int amount(int zone, int preset);
  int zone() const;              // by the limit A-ICBM adds it to
  int presetOf(int amount) const;  // on this road, or -1
  void shortcuts(int (&v)[4]) const;  // the four amounts over the limit
  int chosen() const;            // which shortcut is on, or -1

  void plus(int by);
  void pick(int shortcut);
  void toggleAuto();
  void togglePause() { paused = !paused; }

  static constexpr int FAR = 320;
  using Way = float[FAR + 2];                 // metres to the left of the truck, a metre at a time
  void wayAhead(Way& w) const;
  struct Shape { float left, right, coming; };  // lanes beside mine, and those for the other direction (0: a road apart)
  Shape shape(double at) const;
  bool highway(double at) const;              // what kind of road it is there

  float bend(double at) const { return mode == DEMO ? bendAt(at) : 0; }  // of the demo's road
  void pretend(float dt);                     // the demo
  void hear(const Json& answer);              // what the comma said
  void follow(float dt, float silence);       // the time between two answers
 private:
  void hearTruck(const Json& t);
  Truck said;                                 // its latest words; `truck` follows them smoothly
  float gasFor = 0, slipFor = 0;              // seconds that the gas was heard; left to tell about a slip
  bool backOut();                             // the demo begins with it; false when that is done
  float bendAt(double at) const;              // the demo's road: 1 / radius, right is positive
  float ms = 0, leadMs = 0;
  bool wasGas = false;
  double leadAt = -1, lightAt = 0;
  void seeLanes(const Json& model, const Json& map);
  float seen[2] = {0, 0}, trust[2] = {0.1f, 0.1f};  // lanes to the left and right by the camera, and how sure that is
  int count[3] = {0, 0, 1}, maybe[3] = {0, 0, 1};
  float maybeFor = 0, lanesAt = 0, limitFor = 0;
  bool first = true;
  Shape drawn = {0, 0, 1};
  int limitHeard = 0;
  float limitSaid = -1;
  bool mapped = false, bigRoad = false;
  // live
  float heard = 0;                            // mph
  int light = -1;                             // the truck's light sensor: 5 day to 0 night
  float darkFor = 0, lightFor = 0, otherFor = 0;
  bool isDark = false, onHighway = false;
  bool inCurve = false;                       // it has reached the one it slows for
  double changesAt = -1e9;                    // the road is another kind from there on
  Way now = {}, next = {};
  float sleeping = 1e9f;                      // seconds since A-ICBM last wrote something
};
