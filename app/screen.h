// The strip itself: pictures out, fingers in.
#pragma once
#include <cstdint>

#include "canvas.h"

class Screen {
 public:
  bool open(int wide, int tall);  // waits until another program lets go of it
  // light: 0 to 1, darkens the picture; the lamp behind the strip is lamp.h
  void show(const Canvas& c, float light = 1, bool upsideDown = false, float lift = 0);     // in time with the screen, about 58 a second; returns while it is still on its way
  // lift: 0 to 1, see lifted()
  enum Touch { NONE, DOWN, MOVE, UP };
  Touch touch(float& x, float& y);  // the next thing a finger did
 private:
  struct Page { uint32_t id = 0, pitch = 0; uint8_t* px = nullptr; } page[2];
  int fd = -1, finger = -1, back = 1, wide = 0, tall = 0;
  uint32_t crtc = 0;
  bool waiting = false;
  int minX = 0, maxX = 1, minY = 0, maxY = 1, rawX = 0, rawY = 0, pressed = 0, was = 0;
  bool moved = false;
};
