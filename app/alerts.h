// BluePilot's own alerts, louder the more serious they are. There is no speaker here, so they have to be seen.
#pragma once
#include "canvas.h"
#include "drive.h"

// What it takes the place of: CARD is a message on the road view, LOUD and FIRM everything beside the keys, ALL the keys too.
void drawAlert(Canvas& c, const Drive& d, const Drive::Alert& a, float age);  // LOUD and up
void drawBlocked(Canvas& c, int side, float much, float age);  // a car is in the lane you want: -1 left, 1 right
void drawLaneArrows(Canvas& c, int side, bool blocked, float age);

// Keeps an alert long enough to be seen, and lets a more serious one in right away.
class AlertShow {
 public:
  void step(const Drive& d, float dt);
  const Drive::Alert& now() const { return shown; }
  float age = 0;
 private:
  Drive::Alert shown;
};
