// The lamp behind the strip, once it is wired to pin 12 (GPIO18). How much signal
// makes it dim or bright depends on that wiring and its resistor, so the two ends
// are found by eye with tina-lamp and kept in a file. Without it the lamp is left alone.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

class Lamp {
 public:
  explicit Lamp(std::string pwm = "/sys/class/pwm/pwmchip0") : chip(std::move(pwm)), pin(chip + "/pwm0") {}

  // file: how often a second, then the signal in % at its dimmest and at its brightest (which may be the lower one)
  bool open(const std::string& file) {
    ready = false; was = -1;
    FILE* f = fopen(file.c_str(), "r");
    if (!f) return false;
    float hz = 0, a = 0, b = 0;
    const bool read = fscanf(f, "%f %f %f", &hz, &a, &b) == 3;
    fclose(f);
    if (!read || !(hz >= 50 && hz <= 50000) || !(a >= 0 && a <= 100) || !(b >= 0 && b <= 100) || std::fabs(a - b) < 1) return false;
    if (hz == 1000) hz = 200;  // what tina-lamp kept before 0.6.1, and it makes the strip whine
    period = std::lround(1e9 / hz); dim = a / 100; bright = b / 100;
    write(chip + "/export", 0);  // fails when it already is, which is fine
    write(pin + "/duty_cycle", 0);  // a period shorter than the signal still set is refused
    if (!write(pin + "/period", period)) return false;
    return ready = write(pin + "/duty_cycle", duty(1)) && write(pin + "/enable", 1);
  }

  // Sets the lamp for how bright it should look, 0 to 1. Returns how much the
  // picture itself still has to be darkened: all of it when there is no lamp to turn down.
  float set(float look) {
    if (!ready) return look;
    look = std::clamp(look, 0.0f, 1.0f);
    const float lamp = std::max(std::pow(look, 2.2f), LEAST);  // the eye sees half the light as much more than half
    const long d = duty((lamp - LEAST) / (1 - LEAST));
    if (d != was) { if (!write(pin + "/duty_cycle", d)) { ready = false; return look; } was = d; }
    return std::min(1.0f, look / std::pow(lamp, 1 / 2.2f));
  }

 private:
  static constexpr float LEAST = 0.05f;  // about how much light is left at the dim end
  long duty(float k) const { return std::lround(period * (double)(dim + (bright - dim) * k)); }
  static bool write(const std::string& path, long v) {
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    const bool ok = fprintf(f, "%ld", v) > 0;
    return !fclose(f) && ok;
  }
  std::string chip, pin;
  long period = 0, was = -1;
  float dim = 0, bright = 1;
  bool ready = false;
};
