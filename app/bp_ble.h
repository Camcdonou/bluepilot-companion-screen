// Native BluePilot 8 BLE GATT client over BlueZ 5 D-Bus (Linux) with clean no-op stub on macOS host builds.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include "bp_crypto.h"
#include "json.h"

class BpBle {
 public:
  enum PairState { PAIR_IDLE, PAIR_CODE_WAIT, PAIR_CODE_READY, PAIR_WORKING, PAIR_OK, PAIR_FAIL };
  struct PairStatus {
    PairState state = PAIR_IDLE;
    std::string message;
    int seq = 0;  // increments on every status change
  };
  struct WriteReply {
    int id = 0, code = 0;
    Json body;
  };

  BpBle();
  ~BpBle();

  // Request 6-digit code display on comma (writes 0x01) and complete SPAKE2 pairing from Setup Hub.
  void requestCode(const std::string& mac, const std::string& name);
  void pair(const std::string& mac, const std::string& name, const std::string& digits6, const std::string& deviceName);
  void forget();
  void bookmark();
  int takeMark() { return markSaid.exchange(0); }  // 1 done, -1 it didn't work, 0 nothing to say
  void pauseLive(bool p) { livePaused = p; }
  PairStatus pairStatus() const;

  // Data fed into Link when Wi-Fi companion_server.py is not active.
  bool takeState(Json& out);
  float silence() const;          // seconds since last live telemetry answer
  bool connected() const;         // parked or live session active
  bool live() const;              // driving session active
  bool activePeer(std::string& macOut, uint8_t& addrTypeOut, std::string& nameOut) const;  // live BLE MAC + type (1=public, 2=random)
  std::string label() const;      // e.g. "BLE · BP-4E9B" or "BLE · BP-4E9B (Parked)" or ""
  bool takeMenu(Json& out);
  bool takeValues(Json& out);
  void watch(int everySeconds) { watchEvery = everySeconds; }

  // Queue a setting change (fields JSON from Menu::due, e.g. "ver":"...","key":"...","value":true).
  void sendSetting(int id, const std::string& fields);
  bool takeSettingReply(WriteReply& out);

 private:
  void loop();
  std::string bondPath() const;
  void setPairStatus(PairState st, const std::string& msg);
  void writeBtStatusFile(const std::string& line) const;

  struct CodeReq {
    bool pending = false;
    std::string mac, name;
  };
  struct PairReq {
    bool pending = false;
    std::string mac, name, digits, deviceName;
  };
  struct WriteReq {
    int id = 0;
    std::string fields;
  };

  mutable std::mutex m;
  CodeReq codeReq;
  PairReq pairReq;
  PairStatus pairSt;
  WriteReq writeReq;
  WriteReply writeRep;
  Json newestState, menuDoc, valuesDoc;
  bool freshState = false;
  double answeredAt = -1e9;
  std::string connLabel;
  std::string activeMac, activeName;
  uint8_t activeAddrType = 2;  // 1=BDADDR_LE_PUBLIC, 2=BDADDR_LE_RANDOM
  std::atomic<bool> isConnected{false}, isLive{false}, forgetReq{false}, bookmarkReq{false}, livePaused{false}, quit{false};
  std::atomic<int> watchEvery{10}, markSaid{0};
  std::thread worker;
};
