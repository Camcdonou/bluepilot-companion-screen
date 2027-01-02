// Finds the comma and keeps asking it how things are, ten times a second. Also takes
// it what the keys and the settings ask for, with the PIN, and asks whether that is the right one.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "bp_ble.h"
#include "bp_rfcomm.h"
#include "json.h"

class Link {
 public:
  Link() : side([this] { loop(); }) {}
  ~Link() { quit = true; side.join(); }
  bool take(Json& out);            // the newest answer, once
  float silence() const;           // seconds since the comma last answered
  std::string address() const;     // "" until it is found
  enum Pin { NO_PIN, WAITING, RIGHT, WRONG, LOCKED, NOT_WANTED };  // waiting: for the comma to be there; not wanted: it has no PIN of its own
  void tryPin(const std::string& digits);  // once, as soon as the comma is there: it locks after a few wrong ones
  Pin pin() const;
  enum To { CONTROL, ROAD, SETTINGS, PLACES };   // what the keys ask of A-ICBM, right away or as one of the settings, or what the menu changes
  void send(To to, int id, const std::string& fields, const std::string& digits);  // once; a newer one replaces one that is still waiting
  struct Reply { int id = 0, code = 0; Json body; };  // code 0: no answer
  bool reply(To to, Reply& out);
  void watch(bool close) { every = close ? 2 : 10; ble.watch(every); rfcomm.watch(every); }   // how often to ask for the comma's settings, in seconds
  bool takeMenu(Json& out);                // the list of them, when it is new
  bool takeValues(Json& out);              // and what they are
  bool hasMenu() const { return !noMenu || rfcomm.alive() || ble.connected(); } // false: this comma said it has none
  bool settingsOnline() const { return silence() < 3 || ble.connected(); }
  // Native BluePilot 8 BLE pairing & status
  void requestBleCode(const std::string& mac, const std::string& name) { ble.requestCode(mac, name); }
  void pairBle(const std::string& mac, const std::string& name, const std::string& digits, const std::string& deviceName) {
    ble.pair(mac, name, digits, deviceName);
  }
  void forgetBle() { ble.forget(); rfcomm.forget(); }
  void bookmark() { if (rfcomm.alive()) rfcomm.mark(); else ble.bookmark(); }  // in the comma's recording of the drive
  int takeMark();                  // 1 done, -1 it didn't work, 0 nothing to say
  void closely(bool close) { rfcomm.closely(close); }
  bool takeMachine(Json& out) { return rfcomm.takeMachine(out); }  // how the comma itself is doing; null: its add-on doesn't say
  bool addOn() const { return rfcomm.alive(); }
  bool bleLive() const { return ble.live(); }
  BpBle::PairStatus blePairStatus() const { return ble.pairStatus(); }
 private:
  float wifiSilence() const;
  bool wifiAlive() const { return wifiSilence() < 3.0f; }
  void loop();
  static int ask(const std::string& ip, int port, const std::string& request, std::string& body, double most = 1.2);  // what it answered with, 200 is good; 0: nothing
  void post(To to, const std::string& where, int port);
  void settings(const std::string& where, int port);
  struct Letter { int id = 0; std::string fields, digits; double at = 0; } letter[PLACES];
  Reply said[PLACES];
  Json menu, values;
  std::string menuVer;             // of the list we have
  double nextSettings = 0;
  std::atomic<int> every{10};
  std::atomic<bool> noMenu{false};
  int slow = 0;                    // how often that was when it last asked
  std::string pinToTry;
  std::atomic<Pin> pinIs{NO_PIN};
  mutable std::mutex m;
  Json newest;
  bool fresh = false;
  double answered = -1e9;
  std::string ip;
  std::atomic<bool> quit{false};
  BpBle ble;
  BpRfcomm rfcomm;
  std::thread side;  // last: it uses everything above
};
