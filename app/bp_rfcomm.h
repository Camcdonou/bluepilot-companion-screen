// Optional Tier 2 Bluetooth RFCOMM client (channel 22) asking in JSON lines
// (the answers come packed) from comma/bp_rfcomm_bridge.py for full map, A-ICBM controls, and vehicle CAN telemetry over Bluetooth.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "json.h"

class BpRfcomm {
 public:
  enum Pin { NO_PIN, WAITING, RIGHT, WRONG, LOCKED, NOT_WANTED };
  enum To { CONTROL, ROAD, SETTINGS, PLACES };
  struct Reply { int id = 0, code = 0; Json body; };

  BpRfcomm();
  ~BpRfcomm();

  bool take(Json& out);
  float silence() const;
  bool alive() const { return silence() < 3.0f; }
  bool connected() const { return sockOpen.load(); }
  std::string label() const;
  void tryPin(const std::string& digits);
  Pin pin() const { return pinIs; }
  void send(To to, int id, const std::string& fields, const std::string& digits);
  bool reply(To to, Reply& out);
  void watch(int everySeconds) { every = everySeconds; }
  bool takeMenu(Json& out);
  bool takeValues(Json& out);
  void closely(bool close) { machineEvery = close ? 1 : 10; }  // how often to ask how the comma itself is doing, in seconds
  bool takeMachine(Json& out);     // null: this add-on doesn't say
  void mark() { marking = 1; }     // a bookmark in the comma's recording
  int takeMark() { return markSaid.exchange(0); }  // 1 done, -1 it didn't work, 2 this add-on can't; 0 nothing to say
  bool hasMenu() const { return !noMenu; }
  void setTarget(const std::string& mac, uint8_t addrType, const std::string& name);
  void forget() { resetReq = true; }

 private:
  void loop();
  struct Letter { int id = 0; std::string fields, digits; double at = 0; } letter[PLACES];
  Reply said[PLACES];
  Json newest, menu, values, machine;
  bool fresh = false, machineNews = false;
  std::atomic<int> machineEvery{10}, marking{0}, markSaid{0};
  std::string menuVer, pinToTry, peerLabel, targetMac, targetName;
  uint8_t targetAddrType = 2;
  double answeredAt = -1e9;
  std::atomic<Pin> pinIs{NO_PIN};
  std::atomic<int> every{10};
  std::atomic<bool> noMenu{false}, resetReq{false}, wakeReq{false}, sockOpen{false}, quit{false};
  mutable std::mutex m;
  std::thread worker;
};
