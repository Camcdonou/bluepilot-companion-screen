// "That was weird": a tap keeps the 30 seconds before it and the 30 after it, to look at later. They stay on Tina's card.
#pragma once
#include <deque>
#include <string>
#include <vector>

#include "drive.h"

class Flags {
 public:
  static constexpr int HALF = 60, ALL = 2 * HALF;  // twice a second
  static constexpr size_t KEEPS = 50;
  struct At { float mph = NAN, target = 0, model = NAN; int why = Drive::STEADY; };  // target 0: none; NAN: not known
  struct Flag {
    int id = 0, drive = 0;
    int hour = -1, minute = 0;          // by the truck's clock: Tina doesn't know the date on the road
    int why = Drive::STEADY, bends = 0;
    float from = 0, to = 0;             // what A-ICBM's target did, 0: nothing to tell
    bool cruising = false, demo = false;
    float limit = 0, model = NAN, leadMph = NAN, leadSeconds = 0;
    std::string street;
    At at[ALL];                         // the tap is between the two halves
    std::string title() const, line() const, when(int driveNow) const;
  };
  void open(const std::string& folder);  // reads what was kept, and keeps it there from now on
  void step(const Drive& d, float dt);
  bool tap(const Drive& d);              // false: still busy with the last one
  void drop(size_t i);
  void newDrive() { fresh = true; }
  bool saving() const { return taken >= 0; }
  float done() const { return taken < 0 ? 0 : (float)taken / HALF; }
  float told() const { return tell; }    // seconds left to say that it worked
  const char* kept() const;              // where, in words
  void marked(bool ok) { if (mark == ASKED) mark = ok ? YES : NO; }  // the comma's recording too
  bool markAsked = false;
  int driveNow() const { return drive + fresh; }
  std::vector<Flag> all;                 // newest first
 private:
  bool write(const Flag& f) const;
  void begin();                          // this drive counts
  std::string file(int id) const { return path + "/" + std::to_string(id); }
  std::string path;
  std::deque<At> before;
  int taken = -1;                        // of the second half
  float next = 0, tell = 0, markFor = 0;
  enum { NOT_ASKED, ASKED, YES, NO } mark = NOT_ASKED;
  bool stored = false, demo = false;
  int drive = 0;
  bool fresh = true;                     // the next time it moves is another drive
};
