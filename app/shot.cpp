// Pictures and timings without a screen, for checking on a Mac or in a build.
// It plays the demo, or with LIVE=1 listens for a comma, in real time.
// shot <folder> <step>...   a step: 12.5 (drive on for that long), tap:x,y, press:x,y (and hold), touch:x,y (caught 0.08 s after letting go) swipe:x,y,x2 or slide:x,y,y2 (up or down)
// After every step it saves a picture, numbered in order.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "link.h"
#include "panel.h"

int main(int n, char** v) {
  if (n < 3 || !loadPictures("assets.bin") || !loadFonts("fonts")) { fprintf(stderr, "shot <folder> <step>..., from the app's folder\n"); return 1; }
  Drive d; History h; Settings s; Panel p(d, h, s); Canvas c(WIDE, TALL); Health health;
  health.wifi = "home"; health.wifiSays = getenv("HOME_WIFI") ? "Connected" : "Not connected"; health.hot = 54; health.fps = 58; health.drawMs = 9.8f; health.minutes = 72;
  if (getenv("HOME_WIFI")) {
    health.wifiSsid = "GarageWiFi";
    health.wifiScan = {{"GarageWiFi", -46, true}, {"Home-5G", -58, true}, {"GuestNet", -68, false}, {"Neighbors", -79, true}, {"ShopAP", -84, true}};
  }
  health.bt = getenv("BT_PAIRED") ? "paired" : "ready";
  health.btSays = getenv("BT_PAIRED") ? getenv("BT_PAIRED") : "Ready";
  health.btAddr = "DC:A6:32:1A:2B:3C";
  health.btLive = getenv("BT_LIVE") != nullptr;
  if (getenv("BT_PAIRED")) health.comma = std::string("BLE \u00b7 ") + getenv("BT_PAIRED") + (health.btLive ? "" : " (Parked)");
  if (getenv("BT_DEMO")) {
    health.btScan = {{"02:00:4E:E5:9E:B3", "BP-4E9B", 2}, {"02:00:AA:11:22:33", "BluePilot", 1}, {"6C:4A:85:10:22:99", "Ford SYNC", 0}};
    health.btScanNews = 1;
  }
  health.busy = 31; health.mhz = 1500; health.address = getenv("HOME_WIFI") ? "192.168.0.142" : ""; health.touchX = 1173; health.touchY = 161;
  health.memoryUsed = 137; health.memoryAll = 3855; health.filesUsed = 0.2f; health.filesAll = 487; health.card = 31; health.signal = getenv("HOME_WIFI") ? -46 : 0;
  for (int i = 0; i < 4; i++) health.cores[i] = 18 + i * 9;
  for (int i = 0; i < Pi::KEEPS; i++) { health.busyWas.push_back(31 + 9 * sinf(i * 0.7f)); health.hotWas.push_back(47 + i * 0.12f); }
  health.power = getenv("POWER") ? (int)strtol(getenv("POWER"), nullptr, 0) : 0;
  if (getenv("UPDATE")) health.update = getenv("UPDATE");
  if (getenv("VERSION")) health.version = getenv("VERSION");
  if (getenv("SETTINGS")) s.open(getenv("SETTINGS"));
  if (getenv("FLAGS")) s.flags.open(getenv("FLAGS"));
  if (getenv("MAP")) p.map.open(getenv("MAP"));
  if (getenv("WAKE")) p.wake();
  const float dt = 1 / 60.0f;
  double worst = 0, sum = 0; int count = 0;
  const std::unique_ptr<Link> link(getenv("LIVE") ? new Link : nullptr);
  Json heard;
  if (link && getenv("PIN")) link->tryPin(s.pin = getenv("PIN"));
  const auto frame = [&](bool draw) {
    if (link) {
      std::this_thread::sleep_for(std::chrono::milliseconds(12));
      if (link->take(heard)) { d.hear(heard); p.orders.hear(heard); }
      d.follow(dt, link->silence()); p.talk(*link, dt); health.pin = link->pin(); health.comma = link->address();
      draw = true;
    } else d.pretend(dt);
    h.step(d);
    if (!draw) return;
    const auto a = std::chrono::steady_clock::now();
    p.draw(c, dt, health);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
    sum += ms; count++; worst = std::max(worst, ms);
  };
  bool held = false;
  for (int i = 2; i < n; i++) {
    float x, y, x2;
    if (held) { p.up(); held = false; for (int k = 0; k < 40; k++) frame(true); }
    if (sscanf(v[i], "tap:%f,%f", &x, &y) == 2) { p.down(x, y); frame(true); p.up(); for (int k = 0; k < 50; k++) frame(true); }
    else if (sscanf(v[i], "touch:%f,%f", &x, &y) == 2) { p.down(x, y); frame(true); p.up(); for (int k = 0; k < 5; k++) frame(true); }
    else if (sscanf(v[i], "press:%f,%f", &x, &y) == 2) { p.down(x, y); for (int k = 0; k < 8; k++) frame(true); held = true; }
    else if (sscanf(v[i], "swipe:%f,%f,%f", &x, &y, &x2) == 3) {
      p.down(x, y);
      for (int k = 1; k <= 8; k++) { p.move(x + (x2 - x) * k / 8, y); frame(true); }
      p.up(); for (int k = 0; k < 50; k++) frame(true);
    } else if (sscanf(v[i], "slide:%f,%f,%f", &x, &y, &x2) == 3) {
      p.down(x, y);
      for (int k = 1; k <= 8; k++) { p.move(x, y + (x2 - y) * k / 8); frame(true); }
      p.up(); for (int k = 0; k < 50; k++) frame(true);
    } else { const int all = (int)(atof(v[i]) / dt + 0.5); for (int k = 0; k < all; k++) frame(all - k < 60); }
    char name[300]; snprintf(name, sizeof name, "%s/%02d.ppm", v[1], i - 1);
    if (FILE* f = fopen(name, "wb")) {
      fprintf(f, "P6 %d %d 255\n", WIDE, TALL);
      for (int q = 0; q < TALL; q++) for (int k = 0; k < WIDE; k++) { const uint32_t o = c.column(k)[q]; const uint8_t b[3] = {(uint8_t)(o >> 16), (uint8_t)(o >> 8), (uint8_t)o}; fwrite(b, 1, 3, f); }
      fclose(f);
    }
    if (s.updateAsked) { printf("   asked: %s\n", s.updateAsked); s.updateAsked = nullptr; }
    if (s.wifiAsked >= 0 || s.restartAsked) { printf("   asked: wifi %d, restart %d\n", s.wifiAsked, s.restartAsked); s.wifiAsked = -1; s.restartAsked = false; }
    printf("%02d %-22s %5.0f s, %4.1f mph: %s\n", i - 1, v[i], d.clock, d.mph, p.where().c_str());
  }
  printf("%.2f ms a picture, worst %.2f\n", sum / count, worst);
}
