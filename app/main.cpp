// Tiny Tina's app. Run it from the folder with assets.bin and fonts/. For now it plays a pretend drive.
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#include "lamp.h"
#include "link.h"
#include "panel.h"
#include "screen.h"
#include "tank.h"

static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static std::string firstLine(const char* path) {
  char t[256] = "";
  if (FILE* f = fopen(path, "r")) { if (!fgets(t, sizeof t, f)) t[0] = 0; fclose(f); }
  std::string s = t;
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  return s;
}

static void run(const char* program, const char* word, const char* another = nullptr) {  // and don't wait for it
  if (fork()) return;
  setsid();
  execlp(program, program, word, another, (char*)nullptr);
  _exit(1);
}

static int powerState() {  // asks the board's own chip; -1 if it won't tell
  static const int box = open("/dev/vcio", O_RDONLY | O_CLOEXEC);
  alignas(16) uint32_t ask[7] = {sizeof ask, 0, 0x00030046, 4, 0, 0, 0};
  if (box < 0 || ioctl(box, _IOWR(100, 0, char*), ask) < 0 || ask[1] != 0x80000000) return -1;
  return (int)ask[5];
}

static std::string addressOf(const char* card) {
  std::string found;
  ifaddrs* all = nullptr;
  if (getifaddrs(&all)) return found;
  for (ifaddrs* a = all; a; a = a->ifa_next) {
    char t[INET_ADDRSTRLEN];
    if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET && !strcmp(a->ifa_name, card) && inet_ntop(AF_INET, &((sockaddr_in*)a->ifa_addr)->sin_addr, t, sizeof t)) found = t;
  }
  freeifaddrs(all);
  return found;
}

// Looks after the slow things on the side, so that the picture never waits.
class Watcher {
 public:
  Watcher() : side([this] { loop(); }) {}
  ~Watcher() { quit = true; side.join(); }
  void copyTo(Health& h) { std::lock_guard<std::mutex> l(m); static_cast<Pi&>(h) = seen; }
 private:
  void loop() {
    Pi h;
    for (; !quit; std::this_thread::sleep_for(std::chrono::seconds(1))) {
      h.hot = (float)atof(firstLine("/sys/class/thermal/thermal_zone0/temp").c_str()) / 1000;
      h.minutes = (int)(atof(firstLine("/proc/uptime").c_str()) / 60);
      const std::string w = firstLine("/run/wifi-status");
      if (const size_t gap = w.find(' '); gap != std::string::npos) { h.wifi = w.substr(0, gap); h.wifiSays = w.substr(gap + 1); } else { h.wifi = Pi().wifi; h.wifiSays = Pi().wifiSays; }
      h.wifiSsid = h.wifi == "home" ? firstLine("/run/wifi-ssid") : "";
      if (struct stat s; !stat("/run/wifi-scan", &s)) {
        const long long mt = s.st_mtim.tv_sec * 1000000000LL + s.st_mtim.tv_nsec;
        if (mt != h.wifiScanNews) {
          h.wifiScanNews = mt;
          h.wifiScan.clear(); h.wifiScanState.clear();
          if (FILE* f = fopen("/run/wifi-scan", "r")) {
            char line[256];
            while (fgets(line, sizeof line, f)) {
              std::string r = line;
              while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
              if (r == "SCANNING") { h.wifiScanState = "scanning"; break; }
              if (r.size() > 4 && !r.compare(0, 4, "ERR ")) { h.wifiScanState = r.substr(4); break; }
              const size_t t1 = r.find('\t'), t2 = t1 == std::string::npos ? t1 : r.find('\t', t1 + 1);
              if (t2 != std::string::npos && t2 + 1 < r.size())
                h.wifiScan.push_back({r.substr(t2 + 1), atoi(r.c_str()), atoi(r.c_str() + t1 + 1) != 0});
            }
            fclose(f);
          }
        }
      }
      const std::string b = firstLine("/run/bt-status");
      if (const size_t gap = b.find(' '); gap != std::string::npos) { h.bt = b.substr(0, gap); h.btSays = b.substr(gap + 1); } else { h.bt = Pi().bt; h.btSays = Pi().btSays; }
      h.btAddr = firstLine("/run/bt-addr");
      if (struct stat s; !stat("/run/bt-scan", &s)) {
        const long long mt = s.st_mtim.tv_sec * 1000000000LL + s.st_mtim.tv_nsec;
        if (mt != h.btScanNews) {
          h.btScanNews = mt;
          h.btScan.clear(); h.btScanState.clear();
          if (FILE* f = fopen("/run/bt-scan", "r")) {
            char line[256];
            while (fgets(line, sizeof line, f)) {
              std::string r = line;
              while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
              if (r == "SCANNING") { h.btScanState = "scanning"; break; }
              if (r.size() > 4 && !r.compare(0, 4, "ERR ")) { h.btScanState = r.substr(4); break; }
              const size_t t1 = r.find('\t'), t2 = t1 == std::string::npos ? t1 : r.find('\t', t1 + 1);
              if (t2 != std::string::npos && t2 + 1 < r.size())
                h.btScan.push_back({r.substr(t1 + 1, t2 - t1 - 1), r.substr(t2 + 1), atoi(r.c_str())});
            }
            fclose(f);
          }
        }
      }
      if (struct stat u; !stat("/run/update", &u)) { h.updateNews = u.st_mtim.tv_sec * 1000000000LL + u.st_mtim.tv_nsec; h.update = firstLine("/run/update"); }
      if (const int p = powerState(); p != h.power) { h.power = p; printf("power 0x%x\n", (unsigned)p); }
      h.address = addressOf("wlan0");
      h.mhz = atoi(firstLine("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq").c_str()) / 1000;
      processor(h);
      h.signal = 0;
      if (FILE* f = fopen("/proc/net/wireless", "r")) {
        char t[256]; float level;
        while (h.wifi == "home" && fgets(t, sizeof t, f)) if (sscanf(t, " wlan0: %*s %*f %f", &level) == 1 && level < 0 && level > -120) h.signal = (int)level;
        fclose(f);
      }
      long all = 0, free_ = 0;
      if (FILE* f = fopen("/proc/meminfo", "r")) {
        char t[128];
        while (fgets(t, sizeof t, f)) { sscanf(t, "MemTotal: %ld", &all); sscanf(t, "MemAvailable: %ld", &free_); }
        fclose(f);
      }
      h.memoryAll = (int)(all / 1024); h.memoryUsed = all ? (int)((all - free_) / 1024) : -1;
      h.filesUsed = -1;
      if (struct stat root, data; !stat("/", &root) && !stat("/data", &data) && root.st_dev != data.st_dev)
        if (struct statvfs v; !statvfs("/data", &v)) { const float mb = (float)v.f_frsize / (1 << 20); h.filesAll = (float)v.f_blocks * mb; h.filesUsed = (float)(v.f_blocks - v.f_bfree) * mb; }
      h.card = (float)(atof(firstLine("/sys/block/mmcblk0/size").c_str()) * 512 / 1e9);
      const auto keep = [](std::vector<float>& v, float x) { v.push_back(x); if (v.size() > Pi::KEEPS) v.erase(v.begin()); };
      if (h.busy >= 0) keep(h.busyWas, (float)h.busy);
      if (h.hot > 0) keep(h.hotWas, h.hot);
      while (waitpid(-1, nullptr, WNOHANG) > 0) {}
      std::lock_guard<std::mutex> l(m);
      seen = h;
    }
  }
  void processor(Pi& h) {  // how much of the time since the last look it was at work: all of it, and its four parts
    FILE* f = fopen("/proc/stat", "r");
    if (!f) return;
    char t[256];
    for (int i = 0; i < 5 && fgets(t, sizeof t, f); i++) {
      long long v[8] = {}; char name[16];
      if (sscanf(t, "%15s %lld %lld %lld %lld %lld %lld %lld %lld", name, v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7) != 9 || strncmp(name, "cpu", 3)) break;
      long long sum = 0; for (const long long x : v) sum += x;
      const long long rest = v[3] + v[4];
      if (wasSum[i] && sum > wasSum[i]) (i ? h.cores[i - 1] : h.busy) = std::clamp((int)(100 - (rest - wasRest[i]) * 100 / (sum - wasSum[i])), 0, 100);
      wasSum[i] = sum; wasRest[i] = rest;
    }
    fclose(f);
  }
  std::mutex m;
  Pi seen;
  long long wasSum[5] = {}, wasRest[5] = {};
  std::atomic<bool> quit{false};
  std::thread side;
};

int main() {
  if (!loadPictures("assets.bin") || !loadFonts("fonts")) { fprintf(stderr, "assets.bin or fonts/ is missing\n"); return 1; }
  Screen screen;
  if (!screen.open(WIDE, TALL)) { fprintf(stderr, "no %d x %d screen\n", TALL, WIDE); return 1; }
  if (FILE* f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", "w")) { fputs("performance", f); fclose(f); }
  setvbuf(stdout, nullptr, _IOLBF, 0);
  Drive drive;
  History history;
  Settings settings;
  Tank tank;
  bool remembers = false, first = true;  // the settings are read once the storage is there, a moment after the picture
  Panel panel(drive, history, settings);
  if (access("/run/tina-woke", F_OK)) {  // once after power-on, not every time the app starts
    panel.wake();
    if (FILE* f = fopen("/run/tina-woke", "w")) fclose(f);
  }
  Canvas canvas(WIDE, TALL);
  Watcher watcher;
  Link link;
  Json heard;
  bool demo = false, wasHome = false;
  Health health;
  char here[64] = "";
  health.version = "being tried";
  if (const std::string v = firstLine("/etc/tina-version"); getcwd(here, sizeof here) && strncmp(here, "/tmp", 4) && !v.empty()) health.version = v;
  double last = now(), told = last, busy = 0, most = 0;
  int count = 0, pictures = 0;
  float light = settings.light(-1);
  Lamp lamp;
  for (;;) {
    if (struct stat root, data; !remembers && !stat("/", &root) && !stat("/data", &data) && root.st_dev != data.st_dev) {
      remembers = true;
      mkdir("/data/tina", 0755);
      settings.open("/data/tina/settings");
      if (!settings.get("wake")) panel.skipWake();
      tank.open("/data/tina/tank");
      printf("map: %s\n", panel.map.open("/data/tina/map") ? "there" : "none");
      printf("the lamp is %s\n", lamp.open("/data/tina/lamp") ? "ours to dim" : "left alone");
    }
    const bool flip = settings.get("flip");
    float x, y;
    for (Screen::Touch t; (t = screen.touch(x, y)) != Screen::NONE;) {
      if (flip) { x = WIDE - 1 - x; y = TALL - 1 - y; }
      const bool ours = settings.typing();  // a PIN stays out of the log
      if (t == Screen::DOWN) { if (!ours) { health.touchX = (int)x; health.touchY = (int)y; } panel.down(x, y); } else if (t == Screen::MOVE) panel.move(x, y); else panel.up();
      if (t != Screen::MOVE && !ours) printf("%s %.0f %.0f: %s\n", t == Screen::DOWN ? "down" : "up", x, y, panel.where().c_str());
    }
    if (settings.wifiAsked >= 0) {
      const int w = settings.wifiAsked; settings.wifiAsked = -1;
      run("tina-wifi", w == 2 ? "disconnect" : "home");
    }
    if (settings.wifiForgetAsked) {
      settings.wifiForgetAsked = false;
      const std::string ssid = settings.wifiForgetSsid;
      settings.wifiForgetSsid.clear();
      run("tina-wifi", "forget", ssid.empty() ? nullptr : ssid.c_str());
    }
    if (settings.wifiScanAsked) { settings.wifiScanAsked = false; run("tina-wifi", "scan"); }
    if (settings.btScanAsked) { settings.btScanAsked = false; run("tina-bt", "scan"); }
    if (settings.btCodeAsked) {
      settings.btCodeAsked = false;
      link.requestBleCode(settings.btPairMac, settings.btPairName);
    }
    if (settings.btPairAsked) {
      settings.btPairAsked = false;
      link.pairBle(settings.btPairMac, settings.btPairName, settings.btPairCode, settings.deviceName);
      settings.btPairCode.clear();
    }
    if (settings.btForgetAsked) { settings.btForgetAsked = false; link.forgetBle(); run("tina-bt", "forget"); }
    if (settings.btBookmarkAsked) { settings.btBookmarkAsked = false; link.bookmarkBle(); }
    if (std::string bm; link.takeBookmarkNote(bm)) settings.tell(bm);
    if (settings.nameChanged) {
      settings.nameChanged = false;
      const std::string slug = Settings::hostSlug(settings.deviceName);
      if (FILE* f = fopen("/data/tina/hostname.new", "w")) {
        const bool ok = fprintf(f, "%s\n", slug.c_str()) > 0 && !fflush(f) && !fsync(fileno(f));
        if (!fclose(f) && ok) rename("/data/tina/hostname.new", "/data/tina/hostname");
      }
      if (!sethostname(slug.c_str(), slug.size())) run("sh", "-c", "killall mdnsd 2>/dev/null; mdnsd");
    }
    if (settings.pinTyped) { settings.pinTyped = false; link.tryPin(settings.pin); }
    if (const Link::Pin is = link.pin(); is != health.pin) {
      health.pin = is;
      if (is == Link::WRONG) { settings.pin.clear(); settings.keepPin(false); }  // not again at every start: the comma locks after a few
    }
    const bool homeNow = remembers && health.wifi == "home" && health.wifiSays == "Connected";
    if (homeNow && !wasHome) {  // check whenever Tina joins home Wi-Fi, unless an update is already running
      Update u; u.read(health.update);
      if (!u.busy() && u.state != Update::CHECKING && u.state != Update::DONE) settings.updateAsked = "look";
    }
    wasHome = homeNow;
    if (settings.updateAsked) { run("tina-update", settings.updateAsked, settings.get("updates") ? "dev" : "stable"); settings.updateAsked = nullptr; }
    if (settings.restartAsked) { settings.restartAsked = false; run("reboot", nullptr); }

    const double at = now();
    const float dt = (float)std::min(0.1, at - last);
    last = at;
    if (settings.get("demo") != demo) { demo = !demo; drive = Drive(); history = History(); }  // never one mixed with the other
    if (demo) drive.pretend(dt);
    else {
      if (link.take(heard)) {
        if (drive.mode != Drive::LIVE && drive.away > 600) history = History();  // another drive
        drive.hear(heard);
        panel.orders.hear(heard);
      }
      drive.follow(dt, link.silence());
      panel.talk(link, dt);
      tank.step(drive, dt); drive.mpg = tank.mpg(drive, settings.tankGallons());
    }
    if (const int when = settings.get("when"); when == Settings::DAY || when == Settings::NIGHT) drive.night = when == Settings::NIGHT;
    history.step(drive);
    watcher.copyTo(health);
    health.comma = link.address();
    health.btLive = link.bleLive();
    if (const BpBle::PairStatus ps = link.blePairStatus(); ps.seq != health.btPairSeq) {
      health.btPairSeq = ps.seq;
      health.btPairState = ps.state;
      health.btPairMsg = ps.message;
    }
    panel.draw(canvas, dt, health);
    const double took = now() - at;
    busy += took; most = std::max(most, took); count++; pictures++;
    light += (settings.light(drive.outside, panel.simple()) - light) * std::min(1.0f, dt * 5);
    screen.show(canvas, lamp.set(light), flip, Settings::lift(light));
    if (first) {  // how long it took, and a sign to update.sh that this system works
      first = false;
      const std::string up = firstLine("/proc/uptime");
      if (FILE* f = fopen("/run/tina-first-picture", "w")) { fprintf(f, "%s\n", up.substr(0, up.find(' ')).c_str()); fclose(f); }
    }
    if (at - told > 2) {
      health.fps = (float)(count / (at - told)); health.drawMs = (float)(busy / count * 1000);
      if (pictures > 1200) { pictures = 0; printf("%.1f pictures a second, drawing takes %.1f ms, at most %.1f\n", health.fps, health.drawMs, most * 1000); most = 0; }
      told = at; busy = 0; count = 0;
    }
  }
}
