// Miles and gas since the last fill-up, for the average. Kept in a file, as a tank lasts longer than a drive.
#pragma once
#include <cstdio>
#include <string>
#include <unistd.h>

#include "drive.h"

class Tank {
 public:
  void open(const std::string& file) {
    path = file;
    if (FILE* f = fopen(path.c_str(), "r")) {
      float a, b, c;
      if (fscanf(f, "%f %f %f", &a, &b, &c) == 3 && a > 0 && b <= 110 && c <= b) { odometer = a; from = b; low = c; }
      fclose(f);
    }
  }
  void step(const Drive& d, float dt) {  // only for a real drive
    const float km = d.truck.odometer, gas = d.truck.gas;
    if (d.mode != Drive::LIVE || !std::isfinite(km) || !std::isfinite(gas)) { steady = 0; return; }
    if ((steady += dt) < 60) return;  // the float needs a moment
    if (!odometer || km < odometer || gas > low + 8) { odometer = km; from = low = gas; save(); }  // filled up, or the first time
    else if (km - odometer < 5 && gas > from) from = low = gas;  // still settling
    else if (gas < low - 1) { low = gas; save(); }  // now and then
  }
  float mpg(const Drive& d) const {  // NAN until enough of the tank is gone to tell
    static constexpr float GALLONS = 13.8f;  // Ford's own number for the 2025 Maverick hybrid
    const float used = from - d.truck.gas;
    if (!odometer || steady < 60 || !(used >= 8)) return NAN;
    return (d.truck.odometer - odometer) * 0.621371f / (used / 100 * GALLONS);
  }
 private:
  void save() const {
    if (path.empty()) return;
    const std::string next = path + ".new";
    FILE* f = fopen(next.c_str(), "w");
    if (!f) return;
    const bool ok = fprintf(f, "%.0f %.1f %.1f\n", odometer, from, low) > 0 && !fflush(f) && !fsync(fileno(f));
    if (!fclose(f) && ok) rename(next.c_str(), path.c_str());
  }
  std::string path;
  float odometer = 0, from = 0, low = 0;  // at the fill-up: km and %; and the least gas since
  float steady = 0;
};
