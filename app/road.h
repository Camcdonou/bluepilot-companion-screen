// The road, drawn afresh for every picture from above and behind the truck.
#pragma once
#include "canvas.h"
#include "drive.h"
class Behind;

void drawRoad(Canvas& c, const Drive& d, const Behind& behind, int x0);  // from column x0 to the right edge
