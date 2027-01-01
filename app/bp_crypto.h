// Native BluePilot 8 BLE Companion protocol: SPAKE2 (RFC 9382 edwards25519/SHA-256),
// session/live command sealing & AES-256-GCM decryption, and JSON translation into Drive/Menu.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "json.h"

struct BpBond {
  std::string name, mac, rfcommMac, service;
  std::vector<uint8_t> secret;  // 32 bytes
  bool valid() const { return !service.empty() && secret.size() == 32; }
};

struct BpSettingMeta {
  int handle = 0;
  std::string key, kind;  // "toggle", "choice", "buttons", "number"
  bool confirm = false;
  float minVal = 0, step = 1;
  std::vector<int> optionWire;
  std::vector<std::string> optionValueJson;
};

using BpBytes = std::vector<uint8_t>;

// Hex / crypto primitives
std::string bpHexEncode(const BpBytes& b);
bool bpHexDecode(const std::string& hex, BpBytes& out);
BpBytes bpRandomBytes(size_t n);
BpBytes bpSha256(const BpBytes& data);
BpBytes bpSha512(const BpBytes& data);
BpBytes bpHmacSha256(const BpBytes& key, const BpBytes& data);
BpBytes bpHkdfSha256(const BpBytes& ikm, const std::string& info, size_t outLen);
bool bpAesGcmDecrypt(const BpBytes& key32, const BpBytes& nonce12, const BpBytes& ctAndTag, const std::string& aad, BpBytes& plainOut);
bool bpAesGcmEncrypt(const BpBytes& key32, const BpBytes& nonce12, const std::string& plain, std::string& ctAndTag);

// SPAKE2 client matching bluepilot/system/bluetooth/pair_code.py
class BpSpake2 {
 public:
  bool start(const std::string& serviceUuid, const std::string& digits6, BpBytes& clientPoint32);
  bool finish(const BpBytes& serverPoint32, BpBytes& confirmA32, BpBytes& expectedConfirmB32, BpBytes& codeKey32) const;
 private:
  std::string service;
  uint8_t w[32] = {};
  uint8_t x[32] = {};
  uint8_t pA[32] = {};
};

// Command/response cipher for both parked (session.py) and driving (live.py) BLE sessions.
class BpCipher {
 public:
  enum Mode { PARKED_PAIR, PARKED_RECONNECT, LIVE_RECONNECT };
  // Generates the 20-byte proof (nonce[8] || tag[12]) and derives command/response keys.
  BpBytes init(Mode mode, const BpBytes& secret32, const BpBytes& challenge, const BpBytes& nonce8 = {});
  BpBytes sealCommand(uint32_t seq, uint8_t op, uint32_t arg24, const BpBytes& extra = {}) const;
  bool openReply(uint32_t seq, const BpBytes& ciphertext, BpBytes& plainOut) const;
 private:
  BpBytes cmdKey, respKey;
  std::string aad;
};

// Bond persistence (/data/tina/bp-bond, mode 0600)
std::string bpBondPath();
bool bpLoadBond(const std::string& path, BpBond& out);
bool bpSaveBond(const std::string& path, const BpBond& bond);

// Protocol translators (BluePilot 8 JSON -> Tina Drive / Menu JSON)
bool bpLiveSnapshotToDriveJson(const Json& snap, Json& outState);
bool bpOnroadSettingsToMenuJson(const Json& doc, Json& outMenu, Json& outValues,
                                std::unordered_map<std::string, BpSettingMeta>& outHandles);
bool bpParkedPanelsToMenuJson(const std::vector<Json>& panels, const Json& valuesDoc,
                              Json& outMenu, Json& outValues,
                              std::unordered_map<std::string, BpSettingMeta>& outHandles);
bool bpEncodeSettingWrite(const BpSettingMeta& meta, float value, int32_t& wireOut);
