// What happened on this drive, for the views that look back.
#pragma once
#include <deque>
#include <string>

#include "canvas.h"
#include "drive.h"

class History {
 public:
  struct Moment { float mph, model, target; };  // twice a second; model and target 0: not known
  struct Entry {  // for the list of what happened and why
    int kind; Rgb colour;
    float at, until;             // seconds, as Drive::clock
    std::string title, why;
    float from = 0, to = 0;      // speeds, 0: none to tell
    bool open = false;           // it goes on
    float low = 0;               // the least that was asked for, or that the car ahead did
  };
  struct Line { float at; Rgb colour; std::string text; };
  struct Warning { int id = 0; std::string title, text; };  // id 0: none
  enum { YOU = 9, LIMIT, PAUSE, CRUISE, SWITCH, LINK, WARN };  // kinds of entries, after those of Drive::Why
  static constexpr int SECONDS = 300;

  void step(const Drive& d);
  void pressed(const Drive& d, const char* what);     // one of your keys
  void say(float at, Rgb c, const char* format, ...);
  const Warning& warning() const { return warn; }     // about the truck, until it is over or hidden
  void hot(bool nearly, float is, float stops) { commaHot = nearly; commaIs = is; commaStops = stops; }  // the comma itself
  void hide() { hidden |= warn.id; warn = Warning(); }

  std::deque<Moment> moments;
  std::deque<Entry> entries;                          // newest first, the whole drive
  int added = 0;                                      // how many there ever were
  std::deque<Line> lines, presses;
  std::deque<uint8_t> power;                          // Drive::Power, one a second
  std::deque<std::pair<float, float>> pushes;         // g to the right and forward, the last second and a half
  // the trip
  double miles = 0, seconds = 0, driven = 0;          // driven: seconds A-ICBM was at work
  double milesKnown = 0, milesElectric = 0;           // where the truck said what it ran on; and those with the engine off
  double wonBack = 0;                                 // kWh the wheels gave back while slowing
  bool slowingKnown = false;
  float mpg = NAN;                                    // the last that was known, on this tank
  int curves = 0, cars = 0;
 private:
  Entry& add(const Drive& d, int kind, Rgb c, const std::string& title, const std::string& why = "", float from = 0, float to = 0);
  Entry* going(int kind);                             // the one of this kind that is still open
  void slowdown(const Drive& d);
  void others(const Drive& d);
  void look(const Drive& d, float dt);                // for something to warn about
  float nextMoment = 0, nextPower = 0, nextPush = 0, last = 0;
  double wasAlong = 0;
  int limit = 0;
  float limitAt = -99;
  bool paused = false, off = false, engaged = false, automatic = false, fresh = true;
  int offset = 0, set = 0;                            // as they were a picture ago
  float wanted = 0;
  int offsetFirst = 0, setFirst = 0;                  // before the first of a few taps
  int mode = -1;
  Warning warn;
  int hidden = 0;
  float badFor[6] = {};
  bool commaHot = false;
  float commaIs = NAN, commaStops = NAN;
};
