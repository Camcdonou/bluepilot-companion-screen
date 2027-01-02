// The views to swipe between, besides the road.
#pragma once
#include "canvas.h"
#include "drive.h"
#include "history.h"
#include "settings.h"

enum View_ { ROAD, MAP, MODEL, WHY, TRUCK, POWER, MOTION, BEFORE, AFTER, VIEWS };
// Side by side are the groups, and in each the views are below one another.
constexpr int GROUPS = 3;
constexpr int ROWS[GROUPS] = {4, 3, 2};
int viewAt(int group, int row, bool drove);  // drove: then the drive is on top when parked, and not the check before it
constexpr float ENTRY = 70, LIST = 288;      // the list of what happened: how tall one is, and all that is in sight
// cats: seconds since the garage came in sight; the lamp flickers on, and they come up out of the bed
constexpr float CATS_UP = 3;
struct Look { float cats = 0, scroll = 0; bool drove = false; };  // scroll: how far down the list of what happened, in pixels
void drawView(Canvas& c, int view, const Drive& d, const History& h, const Look& look);
void drawCat(Canvas& c, const char* name, int x, int y, int rail, float t);  // comes up from behind the rail; t: seconds since it began to
// The whole strip while sunnypilot is off: no keys, nothing to set. cats: seconds since it came in sight.
void drawSimple(Canvas& c, const Drive& d, const History& h, float cats);
std::string clockText(const Truck& t);  // 5:42, or a dash
constexpr Box MORE{1364, 176, 92, 40, 12}, GOT_IT{1090, 232, 150, 56, 14};  // its only buttons, the second under a warning
void drawLooking(Canvas& c, const Drive& d, const Health& health, float cats);  // instead of the road, until the comma is there
class Reversing {  // instead of any view while the truck is in reverse
 public:
  void step(const Drive& d, float dt);
  void draw(Canvas& c, const Drive& d) const;
 private:
  float steer = 0, left = 0, right = 0, closer = 0;  // seconds left to say that something gets closer
  int near[4] = {15, 15, 15, 15};
  bool was = false;
};
// Someone close behind while driving slowly: bands on the road behind the truck, and the reverse picture, small, in the corner.
class Behind {
 public:
  void step(const Drive& d, float dt);
  float lift() const { return on; }            // 0 to 1: how far the truck has moved up the road to make room
  void drawBands(Canvas& c, float foot) const;  // foot: where its rear wheels stand
  void drawCard(Canvas& c, float alpha);
  static constexpr Box CARD{1236, 8, 232, 134, 14};  // as wide as the speed limit and the target below it
 private:
  float held[4] = {}, seen = 0, on = 0, clock = 0;  // held: seconds that a sensor's last word still counts, as they drop out for a moment
  int near[4] = {15, 15, 15, 15}, small[4] = {};     // small: what the card was last drawn for
  struct Side { float near = 15, on = 0; } side[2];  // left and right, smoothly
  Canvas full{1480, 320}, card{232, 134};
};
void viewDots(Canvas& c, int view, bool drove = false);
