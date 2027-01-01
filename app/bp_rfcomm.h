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
  bool hasMenu() const { return !noMenu; }
  void setTarget(const std::string& mac, uint8_t addrType, const std::string& name);
  void forget() { resetReq = true; }

 private:
  void loop();
  struct Letter { int id = 0; std::string fields, digits; double at = 0; } letter[PLACES];
  Reply said[PLACES];
  Json newest, menu, values;
  bool fresh = false;
  std::string menuVer, pinToTry, peerLabel, targetMac, targetName;
  uint8_t targetAddrType = 2;
  double answeredAt = -1e9;
  std::atomic<Pin> pinIs{NO_PIN};
  std::atomic<int> every{10};
  std::atomic<bool> noMenu{false}, resetReq{false}, wakeReq{false}, sockOpen{false}, quit{false};
  mutable std::mutex m;
  std::thread worker;
};
