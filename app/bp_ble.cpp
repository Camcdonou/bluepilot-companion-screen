// Native BluePilot 8 BLE GATT client over BlueZ 5 D-Bus.
#include "bp_ble.h"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#ifdef BP_BLE_ENABLED
#include <dbus/dbus.h>
#endif

static double monoNow() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

#ifdef BP_BLE_ENABLED
static std::string toLower(std::string s) {
  for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
  return s;
}
#endif

static std::string toUpper(std::string s) {
  for (char& c : s) if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
  return s;
}

BpBle::BpBle()
#ifdef BP_BLE_ENABLED
    : worker([this] { loop(); })
#endif
{}

BpBle::~BpBle() {
  quit = true;
  if (worker.joinable()) worker.join();
}

std::string BpBle::bondPath() const {
  return access("/data", W_OK) == 0 ? "/data/tina/bp-bond" : "/tmp/tina-bp-bond";
}

void BpBle::setPairStatus(PairState st, const std::string& msg) {
  std::lock_guard<std::mutex> l(m);
  pairSt.state = st;
  pairSt.message = msg;
  pairSt.seq++;
}

void BpBle::writeBtStatusFile(const std::string& line) const {
  const char* path = "/run/bt-status";
  const char* next = "/run/bt-status.new";
  if (FILE* f = fopen(next, "w")) {
    fprintf(f, "%s\n", line.c_str());
    fclose(f);
    rename(next, path);
  }
}

void BpBle::requestCode(const std::string& mac, const std::string& name) {
  {
    std::lock_guard<std::mutex> l(m);
    codeReq = {true, toUpper(mac), name};
  }
  setPairStatus(PAIR_CODE_WAIT, "Requesting code from " + name + "\u2026");
}

void BpBle::pair(const std::string& mac, const std::string& name, const std::string& digits6, const std::string& deviceName) {
  {
    std::lock_guard<std::mutex> l(m);
    pairReq = {true, toUpper(mac), name, digits6, deviceName.empty() ? "BluePilot Screen" : deviceName};
    pairSt.state = PAIR_WORKING;
    pairSt.message = "Pairing with " + name + "\u2026";
    pairSt.seq++;
  }
#ifndef BP_BLE_ENABLED
  setPairStatus(PAIR_FAIL, "Bluetooth pairing requires Raspberry Pi hardware");
#endif
}

void BpBle::forget() {
  unlink(bondPath().c_str());
  forgetReq = true;
  std::lock_guard<std::mutex> l(m);
  connLabel.clear();
  isConnected = false;
  isLive = false;
}

void BpBle::bookmark() {
  if (!isLive) {
    std::lock_guard<std::mutex> l(m);
    bookmarkNote = "Bookmark works while driving with BluePilot BLE";
    return;
  }
  bookmarkReq = true;
}

bool BpBle::takeBookmarkNote(std::string& out) {
  std::lock_guard<std::mutex> l(m);
  if (bookmarkNote.empty()) return false;
  out = std::move(bookmarkNote);
  bookmarkNote.clear();
  return true;
}

BpBle::PairStatus BpBle::pairStatus() const {
  std::lock_guard<std::mutex> l(m);
  return pairSt;
}

bool BpBle::takeState(Json& out) {
  std::lock_guard<std::mutex> l(m);
  if (!freshState) return false;
  out = std::move(newestState);
  freshState = false;
  return true;
}

float BpBle::silence() const {
  std::lock_guard<std::mutex> l(m);
  return (float)std::min(1e6, monoNow() - answeredAt);
}

bool BpBle::connected() const { return isConnected; }
bool BpBle::live() const { return isLive; }
std::string BpBle::label() const { std::lock_guard<std::mutex> l(m); return connLabel; }

bool BpBle::activePeer(std::string& macOut, uint8_t& addrTypeOut, std::string& nameOut) const {
  std::lock_guard<std::mutex> l(m);
  if (activeMac.empty()) return false;
  macOut = activeMac;
  addrTypeOut = activeAddrType;
  nameOut = activeName;
  return true;
}

bool BpBle::takeMenu(Json& out) {
  std::lock_guard<std::mutex> l(m);
  if (!menuDoc.known()) return false;
  out = std::move(menuDoc);
  menuDoc = {};
  return true;
}

bool BpBle::takeValues(Json& out) {
  std::lock_guard<std::mutex> l(m);
  if (!valuesDoc.known()) return false;
  out = std::move(valuesDoc);
  valuesDoc = {};
  return true;
}

void BpBle::sendSetting(int id, const std::string& fields) {
  std::lock_guard<std::mutex> l(m);
  writeReq = {id, fields};
}

bool BpBle::takeSettingReply(WriteReply& out) {
  std::lock_guard<std::mutex> l(m);
  if (!writeRep.id) return false;
  out = std::move(writeRep);
  writeRep = {};
  return true;
}

#ifndef BP_BLE_ENABLED
void BpBle::loop() {}
#else

static const char* const BLUEZ_DEST = "org.bluez";
static const char* const ADAPTER_PATH = "/org/bluez/hci0";
static const char* const BP_CHAR_UUID = "5545f277-e7ea-4370-ac1d-8e4b9bd3a650";

struct ManagedDevice {
  std::string path, addr, name;
  uint8_t addrType = 2;  // 1=public, 2=random
  bool connected = false, resolved = false;
  std::vector<std::string> uuids;
};

struct ManagedState {
  std::vector<ManagedDevice> devices;
  std::unordered_map<std::string, std::string> serviceUuidByPath;  // servicePath -> uuid
  std::unordered_map<std::string, std::pair<std::string, std::string>> bpCharByDev;  // devPath -> {charPath, serviceUuid}
};

static std::string readVariantStr(DBusMessageIter* var) {
  if (dbus_message_iter_get_arg_type(var) != DBUS_TYPE_STRING &&
      dbus_message_iter_get_arg_type(var) != DBUS_TYPE_OBJECT_PATH) return "";
  const char* s = nullptr;
  dbus_message_iter_get_basic(var, &s);
  return s ? s : "";
}

static bool readVariantBool(DBusMessageIter* var) {
  if (dbus_message_iter_get_arg_type(var) != DBUS_TYPE_BOOLEAN) return false;
  dbus_bool_t b = FALSE;
  dbus_message_iter_get_basic(var, &b);
  return b != FALSE;
}

static bool fetchManagedObjects(DBusConnection* bus, ManagedState& out) {
  out = {};
  DBusMessage* msg = dbus_message_new_method_call(BLUEZ_DEST, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
  if (!msg) return false;
  DBusError err;
  dbus_error_init(&err);
  DBusMessage* rep = dbus_connection_send_with_reply_and_block(bus, msg, 4000, &err);
  dbus_message_unref(msg);
  if (!rep || dbus_error_is_set(&err)) {
    if (dbus_error_is_set(&err)) dbus_error_free(&err);
    if (rep) dbus_message_unref(rep);
    return false;
  }

  struct PendingChar { std::string charPath, servicePath; };
  std::vector<PendingChar> chars;

  DBusMessageIter root, objArr;
  if (dbus_message_iter_init(rep, &root) && dbus_message_iter_get_arg_type(&root) == DBUS_TYPE_ARRAY) {
    dbus_message_iter_recurse(&root, &objArr);
    while (dbus_message_iter_get_arg_type(&objArr) == DBUS_TYPE_DICT_ENTRY) {
      DBusMessageIter objEntry, ifaceArr;
      dbus_message_iter_recurse(&objArr, &objEntry);
      const char* objPathC = nullptr;
      dbus_message_iter_get_basic(&objEntry, &objPathC);
      const std::string objPath = objPathC ? objPathC : "";
      dbus_message_iter_next(&objEntry);
      if (dbus_message_iter_get_arg_type(&objEntry) == DBUS_TYPE_ARRAY) {
        dbus_message_iter_recurse(&objEntry, &ifaceArr);
        while (dbus_message_iter_get_arg_type(&ifaceArr) == DBUS_TYPE_DICT_ENTRY) {
          DBusMessageIter ifEntry, propArr;
          dbus_message_iter_recurse(&ifaceArr, &ifEntry);
          const char* ifaceC = nullptr;
          dbus_message_iter_get_basic(&ifEntry, &ifaceC);
          const std::string iface = ifaceC ? ifaceC : "";
          dbus_message_iter_next(&ifEntry);
          if (dbus_message_iter_get_arg_type(&ifEntry) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&ifEntry, &propArr);
            if (iface == "org.bluez.Device1") {
              ManagedDevice dev;
              dev.path = objPath;
              while (dbus_message_iter_get_arg_type(&propArr) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter pe, var;
                dbus_message_iter_recurse(&propArr, &pe);
                const char* pk = nullptr;
                dbus_message_iter_get_basic(&pe, &pk);
                dbus_message_iter_next(&pe);
                dbus_message_iter_recurse(&pe, &var);
                if (pk && !strcmp(pk, "Address")) dev.addr = toUpper(readVariantStr(&var));
                else if (pk && !strcmp(pk, "AddressType")) dev.addrType = readVariantStr(&var) == "public" ? 1 : 2;
                else if (pk && !strcmp(pk, "Name")) dev.name = readVariantStr(&var);
                else if (pk && !strcmp(pk, "Connected")) dev.connected = readVariantBool(&var);
                else if (pk && !strcmp(pk, "ServicesResolved")) dev.resolved = readVariantBool(&var);
                else if (pk && !strcmp(pk, "UUIDs") && dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
                  DBusMessageIter uArr;
                  dbus_message_iter_recurse(&var, &uArr);
                  while (dbus_message_iter_get_arg_type(&uArr) == DBUS_TYPE_STRING) {
                    const char* u = nullptr;
                    dbus_message_iter_get_basic(&uArr, &u);
                    if (u) dev.uuids.push_back(toLower(u));
                    dbus_message_iter_next(&uArr);
                  }
                }
                dbus_message_iter_next(&propArr);
              }
              out.devices.push_back(std::move(dev));
            } else if (iface == "org.bluez.GattService1") {
              std::string uuid;
              while (dbus_message_iter_get_arg_type(&propArr) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter pe, var;
                dbus_message_iter_recurse(&propArr, &pe);
                const char* pk = nullptr;
                dbus_message_iter_get_basic(&pe, &pk);
                dbus_message_iter_next(&pe);
                dbus_message_iter_recurse(&pe, &var);
                if (pk && !strcmp(pk, "UUID")) uuid = toLower(readVariantStr(&var));
                dbus_message_iter_next(&propArr);
              }
              if (!uuid.empty()) out.serviceUuidByPath[objPath] = uuid;
            } else if (iface == "org.bluez.GattCharacteristic1") {
              std::string uuid, svc;
              while (dbus_message_iter_get_arg_type(&propArr) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter pe, var;
                dbus_message_iter_recurse(&propArr, &pe);
                const char* pk = nullptr;
                dbus_message_iter_get_basic(&pe, &pk);
                dbus_message_iter_next(&pe);
                dbus_message_iter_recurse(&pe, &var);
                if (pk && !strcmp(pk, "UUID")) uuid = toLower(readVariantStr(&var));
                else if (pk && !strcmp(pk, "Service")) svc = readVariantStr(&var);
                dbus_message_iter_next(&propArr);
              }
              if (uuid == BP_CHAR_UUID && !svc.empty()) chars.push_back({objPath, svc});
            }
          }
          dbus_message_iter_next(&ifaceArr);
        }
      }
      dbus_message_iter_next(&objArr);
    }
  }
  dbus_message_unref(rep);

  for (const auto& c : chars) {
    auto it = out.serviceUuidByPath.find(c.servicePath);
    if (it == out.serviceUuidByPath.end()) continue;
    for (const auto& d : out.devices) {
      if (c.charPath.rfind(d.path + "/", 0) == 0) {
        out.bpCharByDev[d.path] = {c.charPath, it->second};
        break;
      }
    }
  }
  return true;
}

static bool deviceStillConnected(DBusConnection* bus, const std::string& devPath) {
  DBusMessage* msg = dbus_message_new_method_call(BLUEZ_DEST, devPath.c_str(), "org.freedesktop.DBus.Properties", "Get");
  if (!msg) return true;
  const char* iface = "org.bluez.Device1";
  const char* prop = "Connected";
  dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
  DBusError err;
  dbus_error_init(&err);
  DBusMessage* rep = dbus_connection_send_with_reply_and_block(bus, msg, 1500, &err);
  dbus_message_unref(msg);
  if (dbus_error_is_set(&err)) dbus_error_free(&err);
  if (!rep) return false;
  bool conn = false;
  DBusMessageIter it;
  if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
    DBusMessageIter sub;
    dbus_message_iter_recurse(&it, &sub);
    conn = readVariantBool(&sub);
  }
  dbus_message_unref(rep);
  return conn;
}

static bool callSimple(DBusConnection* bus, const std::string& path, const char* iface, const char* method, int timeoutMs = 6000) {
  DBusMessage* msg = dbus_message_new_method_call(BLUEZ_DEST, path.c_str(), iface, method);
  if (!msg) return false;
  DBusError err;
  dbus_error_init(&err);
  DBusMessage* rep = dbus_connection_send_with_reply_and_block(bus, msg, timeoutMs, &err);
  dbus_message_unref(msg);
  const bool ok = rep != nullptr && !dbus_error_is_set(&err);
  if (dbus_error_is_set(&err)) dbus_error_free(&err);
  if (rep) dbus_message_unref(rep);
  return ok;
}

static void startLeDiscovery(DBusConnection* bus) {
  DBusMessage* msg = dbus_message_new_method_call(BLUEZ_DEST, ADAPTER_PATH, "org.bluez.Adapter1", "SetDiscoveryFilter");
  if (msg) {
    DBusMessageIter it, dict, entry, var;
    dbus_message_iter_init_append(msg, &it);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    const char* key = "Transport";
    const char* val = "le";
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(&dict, &entry);
    dbus_message_iter_close_container(&it, &dict);
    DBusError err;
    dbus_error_init(&err);
    if (DBusMessage* rep = dbus_connection_send_with_reply_and_block(bus, msg, 2000, &err)) dbus_message_unref(rep);
    if (dbus_error_is_set(&err)) dbus_error_free(&err);
    dbus_message_unref(msg);
  }
  callSimple(bus, ADAPTER_PATH, "org.bluez.Adapter1", "StartDiscovery", 2000);
}

static void stopDiscovery(DBusConnection* bus) {
  callSimple(bus, ADAPTER_PATH, "org.bluez.Adapter1", "StopDiscovery", 2000);
}

static bool gattWrite(DBusConnection* bus, const std::string& charPath, const BpBytes& data, std::string* errOut = nullptr) {
  DBusMessage* msg = dbus_message_new_method_call(BLUEZ_DEST, charPath.c_str(), "org.bluez.GattCharacteristic1", "WriteValue");
  if (!msg) return false;
  DBusMessageIter it, arr, opts, entry, var;
  dbus_message_iter_init_append(msg, &it);
  dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "y", &arr);
  if (!data.empty()) {
    const uint8_t* ptr = data.data();
    dbus_message_iter_append_fixed_array(&arr, DBUS_TYPE_BYTE, &ptr, (int)data.size());
  }
  dbus_message_iter_close_container(&it, &arr);
  dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &opts);
  dbus_message_iter_open_container(&opts, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
  const char* k = "type";
  const char* v = "request";
  dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k);
  dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
  dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
  dbus_message_iter_close_container(&entry, &var);
  dbus_message_iter_close_container(&opts, &entry);
  dbus_message_iter_close_container(&it, &opts);

  DBusError err;
  dbus_error_init(&err);
  DBusMessage* rep = dbus_connection_send_with_reply_and_block(bus, msg, 5000, &err);
  dbus_message_unref(msg);
  if (!rep || dbus_error_is_set(&err)) {
    if (errOut) {
      std::string msg;
      if (err.name) msg += err.name;
      if (err.message) { if (!msg.empty()) msg += ": "; msg += err.message; }
      *errOut = std::move(msg);
    }
    if (dbus_error_is_set(&err)) dbus_error_free(&err);
    if (rep) dbus_message_unref(rep);
    return false;
  }
  dbus_message_unref(rep);
  return true;
}

static bool gattRead(DBusConnection* bus, const std::string& charPath, BpBytes& out, std::string* errOut = nullptr) {
  out.clear();
  DBusMessage* msg = dbus_message_new_method_call(BLUEZ_DEST, charPath.c_str(), "org.bluez.GattCharacteristic1", "ReadValue");
  if (!msg) return false;
  DBusMessageIter it, opts;
  dbus_message_iter_init_append(msg, &it);
  dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &opts);
  dbus_message_iter_close_container(&it, &opts);

  DBusError err;
  dbus_error_init(&err);
  DBusMessage* rep = dbus_connection_send_with_reply_and_block(bus, msg, 5000, &err);
  dbus_message_unref(msg);
  if (!rep || dbus_error_is_set(&err)) {
    if (errOut) {
      std::string msg;
      if (err.name) msg += err.name;
      if (err.message) { if (!msg.empty()) msg += ": "; msg += err.message; }
      *errOut = std::move(msg);
    }
    if (dbus_error_is_set(&err)) dbus_error_free(&err);
    if (rep) dbus_message_unref(rep);
    return false;
  }
  DBusMessageIter rit, arr;
  if (dbus_message_iter_init(rep, &rit) && dbus_message_iter_get_arg_type(&rit) == DBUS_TYPE_ARRAY) {
    dbus_message_iter_recurse(&rit, &arr);
    const uint8_t* ptr = nullptr;
    int len = 0;
    dbus_message_iter_get_fixed_array(&arr, &ptr, &len);
    if (ptr && len > 0) out.assign(ptr, ptr + len);
  }
  dbus_message_unref(rep);
  return true;
}

static bool bpExchange(DBusConnection* bus, const std::string& charPath, const BpCipher& cipher,
                       uint32_t& seq, uint8_t op, uint32_t arg, const BpBytes& extra, BpBytes& plainOut) {
  const uint32_t nextSeq = seq + 1;
  if (!gattWrite(bus, charPath, cipher.sealCommand(nextSeq, op, arg, extra))) return false;
  // Comma accepts nextSeq and advances self._sequence inside WriteValue, even if ReadValue later times out
  seq = nextSeq;
  BpBytes ct;
  if (!gattRead(bus, charPath, ct)) return false;
  if (!cipher.openReply(nextSeq, ct, plainOut)) return false;
  return true;
}

static bool bpReadDocument(DBusConnection* bus, const std::string& charPath, const BpCipher& cipher,
                           uint32_t& seq, uint8_t op, uint32_t arg, uint8_t pageOp, Json& docOut) {
  BpBytes first;
  if (!bpExchange(bus, charPath, cipher, seq, op, arg, {}, first) || first.size() < 2) return false;
  const size_t total = ((size_t)first[0] << 8) | first[1];
  BpBytes buf(first.begin() + 2, first.end());
  while (buf.size() < total) {
    BpBytes more;
    if (!bpExchange(bus, charPath, cipher, seq, pageOp, (uint32_t)buf.size(), {}, more) || more.empty()) return false;
    buf.insert(buf.end(), more.begin(), more.end());
  }
  if (buf.size() > total) buf.resize(total);
  return Json::parse(std::string((const char*)buf.data(), buf.size()), docOut);
}

static bool connectAndResolve(DBusConnection* bus, const std::string& wantMac, const std::string& wantService,
                              std::atomic<bool>& quit, std::string& devPathOut, std::string& charPathOut,
                              std::string& svcUuidOut, std::string& devMacOut, uint8_t* addrTypeOut = nullptr) {
  const std::string macUp = toUpper(wantMac);
  const std::string svcLo = toLower(wantService);

  auto findIn = [&](const ManagedState& st) -> const ManagedDevice* {
    if (!svcLo.empty()) {
      for (const auto& d : st.devices)
        for (const auto& u : d.uuids)
          if (u == svcLo) return &d;
    }
    if (!macUp.empty()) {
      for (const auto& d : st.devices)
        if (d.addr == macUp) return &d;
    }
    return nullptr;
  };

  ManagedState st;
  fetchManagedObjects(bus, st);
  const ManagedDevice* found = findIn(st);
  if (!found) {
    startLeDiscovery(bus);
    const double deadline = monoNow() + 6.0;
    while (!quit && monoNow() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      fetchManagedObjects(bus, st);
      found = findIn(st);
      if (found) break;
    }
    stopDiscovery(bus);
  }
  if (!found) return false;
  devPathOut = found->path;
  devMacOut = found->addr;
  if (addrTypeOut) *addrTypeOut = found->addrType;

  if (!found->connected) {
    if (!callSimple(bus, devPathOut, "org.bluez.Device1", "Connect", 10000)) {
      // Stale BlueZ cache entry (e.g. rotated random BLE address): remove it and any other stale matches
      auto removeDev = [&](const std::string& path) {
        DBusMessage* rm = dbus_message_new_method_call(BLUEZ_DEST, ADAPTER_PATH, "org.bluez.Adapter1", "RemoveDevice");
        if (!rm) return;
        const char* p = path.c_str();
        dbus_message_append_args(rm, DBUS_TYPE_OBJECT_PATH, &p, DBUS_TYPE_INVALID);
        DBusError err;
        dbus_error_init(&err);
        if (DBusMessage* rep = dbus_connection_send_with_reply_and_block(bus, rm, 2000, &err)) dbus_message_unref(rep);
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
        dbus_message_unref(rm);
      };
      removeDev(devPathOut);
      if (!svcLo.empty()) {
        for (const auto& d : st.devices) {
          if (d.path == devPathOut || d.connected) continue;
          for (const auto& u : d.uuids)
            if (u == svcLo) { removeDev(d.path); break; }
        }
      }
      startLeDiscovery(bus);
      const double retryUntil = monoNow() + 5.0;
      found = nullptr;
      while (!quit && monoNow() < retryUntil) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        fetchManagedObjects(bus, st);
        found = findIn(st);
        if (found) break;
      }
      stopDiscovery(bus);
      if (!found) return false;
      devPathOut = found->path;
      devMacOut = found->addr;
      if (addrTypeOut) *addrTypeOut = found->addrType;
      if (!found->connected && !callSimple(bus, devPathOut, "org.bluez.Device1", "Connect", 10000)) return false;
    }
  }

  const double resolveUntil = monoNow() + 6.0;
  while (!quit && monoNow() < resolveUntil) {
    fetchManagedObjects(bus, st);
    auto cit = st.bpCharByDev.find(devPathOut);
    if (cit != st.bpCharByDev.end()) {
      charPathOut = cit->second.first;
      svcUuidOut = cit->second.second;
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
  }
  callSimple(bus, devPathOut, "org.bluez.Device1", "Disconnect", 2000);
  return false;
}

static bool parseSettingFields(const std::string& fields, std::string& keyOut, float& valOut) {
  Json j;
  if (!Json::parse("{" + fields + "}", j) || j.kind != Json::OBJECT) return false;
  keyOut = j["key"].text;
  const Json& v = j["value"];
  if (keyOut.empty() || v.kind == Json::NOTHING) return false;
  valOut = v.kind == Json::BOOL ? (v.yes(false) ? 1.0f : 0.0f) : v.value();
  return std::isfinite(valOut);
}

static BpBytes be32Signed(int32_t v) {
  const uint32_t u = (uint32_t)v;
  return {(uint8_t)(u >> 24), (uint8_t)(u >> 16), (uint8_t)(u >> 8), (uint8_t)(u & 0xff)};
}

void BpBle::loop() {
  DBusConnection* bus = nullptr;
  while (!quit) {
    if (!bus) {
      DBusError err;
      dbus_error_init(&err);
      bus = dbus_bus_get_private(DBUS_BUS_SYSTEM, &err);
      if (dbus_error_is_set(&err)) dbus_error_free(&err);
      if (!bus) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        continue;
      }
      dbus_connection_set_exit_on_disconnect(bus, FALSE);
    }

    if (forgetReq.exchange(false)) {
      writeBtStatusFile("ready Ready");
    }

    // 0. Handle pending code-display request (writes 0x01 so comma reveals the 6-digit code)
    CodeReq creq;
    {
      std::lock_guard<std::mutex> l(m);
      if (codeReq.pending) { creq = codeReq; codeReq.pending = false; }
    }
    if (creq.pending) {
      std::string devPath, charPath, svcUuid, devMac;
      if (!connectAndResolve(bus, creq.mac, "", quit, devPath, charPath, svcUuid, devMac)) {
        setPairStatus(PAIR_FAIL, "Could not reach comma \u2014 re-scan while Pair is open");
        continue;
      }
      BpBytes r1;
      const bool ok = gattWrite(bus, charPath, {0x01}) && gattRead(bus, charPath, r1) && r1.size() >= 6 && r1[0] == 1;
      callSimple(bus, devPath, "org.bluez.Device1", "Disconnect", 2000);
      if (ok) {
        setPairStatus(PAIR_CODE_READY, "Enter the 6-digit code on comma");
      } else {
        setPairStatus(PAIR_FAIL, "Pairing window closed \u2014 tap Pair on comma");
      }
      continue;
    }

    // 1. Handle any pending 6-digit pairing request first
    PairReq req;
    {
      std::lock_guard<std::mutex> l(m);
      if (pairReq.pending) { req = pairReq; pairReq.pending = false; }
    }
    if (req.pending) {
      std::string devPath, charPath, svcUuid, devMac;
      if (!connectAndResolve(bus, req.mac, "", quit, devPath, charPath, svcUuid, devMac)) {
        setPairStatus(PAIR_FAIL, "Could not reach comma \u2014 open Pair on comma and retry");
        continue;
      }
      auto failPair = [&](const std::string& msg) {
        callSimple(bus, devPath, "org.bluez.Device1", "Disconnect", 2000);
        setPairStatus(PAIR_FAIL, msg);
      };

      BpSpake2 spake;
      BpBytes pA;
      if (!spake.start(svcUuid, req.digits, pA)) { failPair("Invalid 6-digit code"); continue; }

      BpBytes r1, pB, confirmA, expectedConfirmB, codeKey, confirmB;
      if (!gattWrite(bus, charPath, {0x01}) || !gattRead(bus, charPath, r1) || r1.size() < 6 || r1[0] != 1) {
        failPair("Pairing window closed \u2014 open Pair on comma");
        continue;
      }
      BpBytes s2(1, 0x02), s3(1, 0x03);
      s2.insert(s2.end(), pA.begin(), pA.begin() + 16);
      s3.insert(s3.end(), pA.begin() + 16, pA.end());
      if (!gattWrite(bus, charPath, s2) || !gattWrite(bus, charPath, s3) || !gattRead(bus, charPath, pB) || pB.size() != 32) {
        failPair("Key exchange failed \u2014 try again");
        continue;
      }
      if (!spake.finish(pB, confirmA, expectedConfirmB, codeKey)) {
        failPair("Invalid key from comma");
        continue;
      }
      BpBytes s4(1, 0x04), s5(1, 0x05);
      s4.insert(s4.end(), confirmA.begin(), confirmA.begin() + 16);
      s5.insert(s5.end(), confirmA.begin() + 16, confirmA.end());
      if (!gattWrite(bus, charPath, s4) || !gattWrite(bus, charPath, s5) || !gattRead(bus, charPath, confirmB) ||
          confirmB.size() != 32 || memcmp(confirmB.data(), expectedConfirmB.data(), 32) != 0) {
        failPair("Wrong 6-digit code \u2014 check comma and retry");
        continue;
      }

      BpCipher cipher;
      const BpBytes proof = cipher.init(BpCipher::PARKED_PAIR, codeKey, {});
      BpBytes helloCt, helloPlain;
      if (!gattWrite(bus, charPath, proof) || !gattRead(bus, charPath, helloCt) || !cipher.openReply(0, helloCt, helloPlain)) {
        failPair("Session auth failed \u2014 open a new pairing window");
        continue;
      }

      uint32_t seq = 0;
      BpBytes bondPlain;
      Json bondJson;
      if (!bpExchange(bus, charPath, cipher, seq, 6, 0, {}, bondPlain) ||
          !Json::parse(std::string((const char*)bondPlain.data(), bondPlain.size()), bondJson)) {
        failPair("Enrollment refused (max 3 devices paired on comma)");
        continue;
      }
      BpBond bond;
      bond.name = req.name.empty() ? "BluePilot" : req.name;
      bond.mac = devMac.empty() ? req.mac : devMac;
      bond.service = toLower(bondJson["service"].text);
      if (!bpHexDecode(bondJson["secret"].text, bond.secret) || !bond.valid()) {
        failPair("Could not read credential from comma");
        continue;
      }
      // Best-effort: name this companion screen on the comma's Companion panel (op 103)
      BpBytes nameBytes((const uint8_t*)req.deviceName.data(), (const uint8_t*)req.deviceName.data() + req.deviceName.size());
      BpBytes ignored;
      bpExchange(bus, charPath, cipher, seq, 103, 0, nameBytes, ignored);

      callSimple(bus, devPath, "org.bluez.Device1", "Disconnect", 2000);
      if (!bpSaveBond(bondPath(), bond)) {
        setPairStatus(PAIR_FAIL, "Could not save bond to /data");
        continue;
      }
      writeBtStatusFile("paired " + bond.name);
      setPairStatus(PAIR_OK, "Paired with " + bond.name);
      printf("bp-ble: paired with %s (%s)\n", bond.name.c_str(), bond.service.c_str());
      continue;
    }

    // 2. If bonded, connect and run either Parked or Driving session
    BpBond bond;
    if (!bpLoadBond(bondPath(), bond)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      continue;
    }

    std::string devPath, charPath, svcUuid, devMac;
    uint8_t devAddrType = 2;
    if (!connectAndResolve(bus, bond.mac, bond.service, quit, devPath, charPath, svcUuid, devMac, &devAddrType)) {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      continue;
    }

    // Complete the quick 2-packet BP8 auth handshake BEFORE exposing activeMac to Tier 2 L2CAP,
    // so L2CAP never collides with challenge/proof/hello or triggers premature Disconnect.
    BpBytes ch;
    if (!gattRead(bus, charPath, ch) || (ch.size() != 16 && ch.size() != 17)) {
      if (!livePaused) callSimple(bus, devPath, "org.bluez.Device1", "Disconnect", 2000);
      std::this_thread::sleep_for(std::chrono::milliseconds(800));
      continue;
    }

    const bool driving = ch.size() == 17 && ch[0] == 1;
    BpCipher cipher;
    const BpBytes proof = cipher.init(driving ? BpCipher::LIVE_RECONNECT : BpCipher::PARKED_RECONNECT, bond.secret, ch);
    BpBytes helloCt, helloPlain;
    if (!gattWrite(bus, charPath, proof) || !gattRead(bus, charPath, helloCt) || !cipher.openReply(0, helloCt, helloPlain)) {
      if (!livePaused) callSimple(bus, devPath, "org.bluez.Device1", "Disconnect", 2000);
      std::this_thread::sleep_for(std::chrono::seconds(1));
      continue;
    }

    uint32_t seq = 0;
    std::unordered_map<std::string, BpSettingMeta> handles;
    {
      std::lock_guard<std::mutex> l(m);
      activeMac = devMac;
      activeAddrType = devAddrType;
      activeName = bond.name.empty() ? "BluePilot" : bond.name;
      connLabel = "BLE \u00b7 " + bond.name + (driving ? "" : " (Parked)");
      isConnected = true;
      isLive = driving;
    }
    printf("bp-ble: %s session open (%s)\n", driving ? "driving" : "parked", bond.name.c_str());

    // Give Tier 2 BLE L2CAP CoC a brief head-start to attach on this ACL before bulk GATT traffic begins
    for (int i = 0; i < 12 && !livePaused && !quit && !forgetReq; i++)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));

    auto sendKeepAlive = [&](double& nextKeepAlive) {
      std::string err;
      if (gattWrite(bus, charPath, cipher.sealCommand(seq + 1, 0, 0, {}), &err)) {
        seq++;
        nextKeepAlive = monoNow() + 45.0;
        printf("bp-ble: keepalive ok seq=%u\n", seq);
      } else {
        // If comma processed seq+1 before a local timeout or seq drifted, advance and retry soon
        if (err.find("NotPermitted") != std::string::npos || err.find("Timeout") != std::string::npos) seq++;
        nextKeepAlive = monoNow() + 5.0;
        printf("bp-ble: keepalive retry seq=%u err=%s\n", seq, err.c_str());
      }
    };

    if (driving) {
      // Driving live session (live.py): ping, fetch onroad settings, poll op 1 at 10 Hz
      BpBytes pingPlain;
      Json pingJson;
      bool liveEnabled = false;
      bool liveSettingsLoaded = false;

      auto loadLiveSettings = [&]() {
        if (livePaused) return;
        Json doc, menu, vals;
        if (bpReadDocument(bus, charPath, cipher, seq, 5, 0, 7, doc) &&
            bpOnroadSettingsToMenuJson(doc, menu, vals, handles)) {
          liveSettingsLoaded = true;
          std::lock_guard<std::mutex> l(m);
          menuDoc = std::move(menu);
          valuesDoc = std::move(vals);
        }
      };
      if (!livePaused && bpExchange(bus, charPath, cipher, seq, 0, 0, {}, pingPlain) &&
          Json::parse(std::string((const char*)pingPlain.data(), pingPlain.size()), pingJson)) {
        liveEnabled = pingJson["livePreview"].yes(false);
        if (liveEnabled) loadLiveSettings();
      }

      double nextSnap = 0, nextPing = monoNow() + 3.0, nextLinkCheck = monoNow() + 2.0, nextKeepAlive = monoNow() + 45.0;
      while (!quit && !forgetReq) {
        {
          std::lock_guard<std::mutex> l(m);
          if (pairReq.pending) break;
        }
        // When Tier 2 BLE L2CAP CoC is actively streaming on this ACL, do not poll GATT at 10 Hz
        // and never break/disconnect on a GATT error. Watch local Connected state every 2 s, and
        // send a single op 0 WriteValue every 45 s to keep BP8's 180 s IDLE_SECONDS alive.
        if (livePaused) {
          const double t = monoNow();
          if (t >= nextLinkCheck) {
            nextLinkCheck = t + 2.0;
            if (!deviceStillConnected(bus, devPath)) break;
          }
          if (bookmarkReq.exchange(false)) {
            BpBytes bmPlain;
            Json bmJson;
            std::string msg = "Could not bookmark right now";
            if (bpExchange(bus, charPath, cipher, seq, 12, 0, {}, bmPlain) &&
                Json::parse(std::string((const char*)bmPlain.data(), bmPlain.size()), bmJson)) {
              if (bmJson["ok"].yes(false)) msg = "Drive moment bookmarked";
              else if (!bmJson["error"].text.empty()) msg = bmJson["error"].text;
            }
            std::lock_guard<std::mutex> l(m);
            bookmarkNote = msg;
            nextKeepAlive = t + 45.0;
          }
          if (t >= nextKeepAlive) sendKeepAlive(nextKeepAlive);
          std::this_thread::sleep_for(std::chrono::milliseconds(150));
          continue;
        }
        if (liveEnabled && !liveSettingsLoaded) loadLiveSettings();
        // Pending setting write while driving
        WriteReq wr;
        {
          std::lock_guard<std::mutex> l(m);
          if (writeReq.id) { wr = std::move(writeReq); writeReq = {}; }
        }
        if (wr.id) {
          WriteReply rep;
          rep.id = wr.id;
          std::string key;
          float val = 0;
          int32_t wire = 0;
          auto it = parseSettingFields(wr.fields, key, val) ? handles.find(key) : handles.end();
          if (it != handles.end() && bpEncodeSettingWrite(it->second, val, wire)) {
            const uint8_t op = it->second.confirm ? 8 : 6;
            Json doc;
            BpBytes extra = be32Signed(wire);
            BpBytes first;
            if (bpExchange(bus, charPath, cipher, seq, op, (uint32_t)it->second.handle, extra, first) && first.size() >= 2) {
              const size_t total = ((size_t)first[0] << 8) | first[1];
              BpBytes buf(first.begin() + 2, first.end());
              while (buf.size() < total) {
                BpBytes more;
                if (!bpExchange(bus, charPath, cipher, seq, 7, (uint32_t)buf.size(), {}, more) || more.empty()) break;
                buf.insert(buf.end(), more.begin(), more.end());
              }
              if (buf.size() >= total && Json::parse(std::string((const char*)buf.data(), total), doc)) {
                if (doc["error"].text.empty()) {
                  rep.code = 200;
                  loadLiveSettings();
                  std::lock_guard<std::mutex> l(m);
                  rep.body = valuesDoc;
                } else {
                  rep.code = 409;
                  rep.body = std::move(doc);
                }
              }
            }
          }
          std::lock_guard<std::mutex> l(m);
          writeRep = std::move(rep);
        }

        const double t = monoNow();
        if (bookmarkReq.exchange(false)) {
          BpBytes bmPlain;
          Json bmJson;
          std::string msg = "Could not bookmark right now";
          if (bpExchange(bus, charPath, cipher, seq, 12, 0, {}, bmPlain) &&
              Json::parse(std::string((const char*)bmPlain.data(), bmPlain.size()), bmJson)) {
            if (bmJson["ok"].yes(false)) msg = "Drive moment bookmarked";
            else if (!bmJson["error"].text.empty()) msg = bmJson["error"].text;
          }
          std::lock_guard<std::mutex> l(m);
          bookmarkNote = msg;
        }
        if (!liveEnabled) {
          if (t >= nextPing) {
            nextPing = t + 3.0;
            if (!bpExchange(bus, charPath, cipher, seq, 0, 0, {}, pingPlain)) {
              if (livePaused) continue;
              break;
            }
            if (Json::parse(std::string((const char*)pingPlain.data(), pingPlain.size()), pingJson) && pingJson["livePreview"].yes(false)) {
              liveEnabled = true;
              loadLiveSettings();
            }
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
          continue;
        }

        if (t >= nextSnap) {
          nextSnap = t + 0.1;  // 10 Hz (> 75 ms BP8 guard)
          BpBytes snapPlain;
          if (!bpExchange(bus, charPath, cipher, seq, 1, 0, {}, snapPlain)) {
            if (livePaused) continue;
            break;
          }
          Json snap, state;
          if (Json::parse(std::string((const char*)snapPlain.data(), snapPlain.size()), snap) &&
              bpLiveSnapshotToDriveJson(snap, state)) {
            std::lock_guard<std::mutex> l(m);
            newestState = std::move(state);
            freshState = true;
            answeredAt = monoNow();
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
      }
    } else {
      // Parked session (session.py): load settings panels, refresh values, handle armed writes (op 60 + op 73)
      std::vector<Json> panels;
      int writeRev = 0;
      auto loadParkedCatalog = [&]() -> bool {
        Json idxDoc;
        if (!bpReadDocument(bus, charPath, cipher, seq, 17, 0, 11, idxDoc)) return false;
        writeRev = (int)idxDoc["writeRevision"].value(0);
        panels.clear();
        const size_t nPanels = idxDoc["panels"].list.size();
        for (size_t i = 0; i < nPanels && !quit; i++) {
          const std::string& pid = idxDoc["panels"].list[i]["id"].text;
          if (pid == "more") continue;  // raw internal params; keep menu fast and focused
          Json pDoc;
          if (!bpReadDocument(bus, charPath, cipher, seq, 17, (uint32_t)(i + 1), 11, pDoc)) return false;
          pDoc.fields.emplace_back("panelLabel", idxDoc["panels"].list[i]["label"]);
          panels.push_back(std::move(pDoc));
        }
        Json valDoc, menu, vals;
        if (!bpReadDocument(bus, charPath, cipher, seq, 61, 0, 11, valDoc)) return false;
        writeRev = (int)valDoc["writeRevision"].value((float)writeRev);
        if (bpParkedPanelsToMenuJson(panels, valDoc, menu, vals, handles)) {
          std::lock_guard<std::mutex> l(m);
          menuDoc = std::move(menu);
          valuesDoc = std::move(vals);
        }
        return true;
      };

      bool ok = livePaused ? true : loadParkedCatalog();
      double nextRefresh = monoNow() + watchEvery, nextLinkCheck = monoNow() + 2.0, nextKeepAlive = monoNow() + 45.0;
      while (ok && !quit && !forgetReq) {
        {
          std::lock_guard<std::mutex> l(m);
          if (pairReq.pending) break;
        }
        if (livePaused) {
          const double t = monoNow();
          if (t >= nextLinkCheck) {
            nextLinkCheck = t + 2.0;
            if (!deviceStillConnected(bus, devPath)) break;
          }
          if (bookmarkReq.exchange(false)) {
            BpBytes bmPlain;
            Json bmJson;
            std::string msg = "Could not bookmark right now";
            if (bpExchange(bus, charPath, cipher, seq, 12, 0, {}, bmPlain) &&
                Json::parse(std::string((const char*)bmPlain.data(), bmPlain.size()), bmJson)) {
              if (bmJson["ok"].yes(false)) msg = "Drive moment bookmarked";
              else if (!bmJson["error"].text.empty()) msg = bmJson["error"].text;
            }
            std::lock_guard<std::mutex> l(m);
            bookmarkNote = msg;
            nextKeepAlive = t + 45.0;
          }
          if (t >= nextKeepAlive) sendKeepAlive(nextKeepAlive);
          std::this_thread::sleep_for(std::chrono::milliseconds(150));
          continue;
        }
        if (panels.empty() && !loadParkedCatalog()) {
          if (livePaused) continue;
          break;
        }
        WriteReq wr;
        {
          std::lock_guard<std::mutex> l(m);
          if (writeReq.id) { wr = std::move(writeReq); writeReq = {}; }
        }
        if (wr.id) {
          WriteReply rep;
          rep.id = wr.id;
          std::string key;
          float val = 0;
          int32_t wire = 0;
          auto it = parseSettingFields(wr.fields, key, val) ? handles.find(key) : handles.end();
          if (it != handles.end() && bpEncodeSettingWrite(it->second, val, wire) && writeRev > 0) {
            BpBytes armed;
            if (bpExchange(bus, charPath, cipher, seq, 60, (uint32_t)writeRev, {}, armed) &&
                armed.size() == 1 && armed[0] == 1) {
              BpBytes first;
              if (bpExchange(bus, charPath, cipher, seq, 73, (uint32_t)it->second.handle, be32Signed(wire), first) && first.size() >= 2) {
                const size_t total = ((size_t)first[0] << 8) | first[1];
                BpBytes buf(first.begin() + 2, first.end());
                while (buf.size() < total) {
                  BpBytes more;
                  if (!bpExchange(bus, charPath, cipher, seq, 11, (uint32_t)buf.size(), {}, more) || more.empty()) break;
                  buf.insert(buf.end(), more.begin(), more.end());
                }
                Json valDoc;
                if (buf.size() >= total && Json::parse(std::string((const char*)buf.data(), total), valDoc) &&
                    valDoc.kind == Json::OBJECT) {
                  writeRev = (int)valDoc["writeRevision"].value((float)writeRev);
                  Json menu, vals;
                  if (bpParkedPanelsToMenuJson(panels, valDoc, menu, vals, handles)) {
                    rep.code = 200;
                    rep.body = vals;
                    std::lock_guard<std::mutex> l(m);
                    valuesDoc = std::move(vals);
                  }
                } else {
                  rep.code = 409;  // stale revision — refresh
                  nextRefresh = 0;
                }
              }
            } else {
              nextRefresh = 0;
            }
          }
          std::lock_guard<std::mutex> l(m);
          writeRep = std::move(rep);
        }

        const double t = monoNow();
        if (t >= nextRefresh) {
          nextRefresh = t + std::max(2, watchEvery.load());
          Json valDoc;
          if (!bpReadDocument(bus, charPath, cipher, seq, 61, 0, 11, valDoc)) {
            if (livePaused) continue;
            ok = false;
            break;
          }
          writeRev = (int)valDoc["writeRevision"].value((float)writeRev);
          Json menu, vals;
          if (bpParkedPanelsToMenuJson(panels, valDoc, menu, vals, handles)) {
            std::lock_guard<std::mutex> l(m);
            valuesDoc = std::move(vals);
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    }

    // Never tear down an ACL that Tier 2 L2CAP is still actively using unless we're quitting/forgetting
    if (!livePaused || quit || forgetReq || !deviceStillConnected(bus, devPath)) {
      callSimple(bus, devPath, "org.bluez.Device1", "Disconnect", 2000);
    }
    {
      std::lock_guard<std::mutex> l(m);
      connLabel.clear();
      activeMac.clear();
      isConnected = false;
      isLive = false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
  }
  if (bus) {
    dbus_connection_close(bus);
    dbus_connection_unref(bus);
  }
}
#endif
