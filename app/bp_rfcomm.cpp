// Optional Tier 2 Bluetooth RFCOMM client (channel 22) over Linux AF_BLUETOOTH sockets.
#include "bp_rfcomm.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "bp_crypto.h"

#ifdef BP_BLE_ENABLED
#include <dbus/dbus.h>
#endif

static double rNow() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

BpRfcomm::BpRfcomm()
#ifdef BP_BLE_ENABLED
    : worker([this] { loop(); })
#endif
{}

BpRfcomm::~BpRfcomm() {
  quit = true;
  if (worker.joinable()) worker.join();
}

bool BpRfcomm::take(Json& out) {
  std::lock_guard<std::mutex> l(m);
  if (!fresh) return false;
  out = std::move(newest);
  fresh = false;
  return true;
}

float BpRfcomm::silence() const {
  std::lock_guard<std::mutex> l(m);
  return (float)std::min(1e6, rNow() - answeredAt);
}

std::string BpRfcomm::label() const {
  std::lock_guard<std::mutex> l(m);
  return peerLabel;
}

void BpRfcomm::tryPin(const std::string& digits) {
  std::lock_guard<std::mutex> l(m);
  pinToTry = digits;
  pinIs = digits.empty() ? NO_PIN : WAITING;
}

void BpRfcomm::send(To to, int id, const std::string& fields, const std::string& digits) {
  std::lock_guard<std::mutex> l(m);
  letter[to] = {id, fields, digits, rNow()};
}

bool BpRfcomm::reply(To to, Reply& out) {
  std::lock_guard<std::mutex> l(m);
  if (!said[to].id) return false;
  out = std::move(said[to]);
  said[to] = {};
  return true;
}

bool BpRfcomm::takeMenu(Json& out) {
  std::lock_guard<std::mutex> l(m);
  if (!menu.known()) return false;
  out = std::move(menu);
  menu = {};
  return true;
}

bool BpRfcomm::takeValues(Json& out) {
  std::lock_guard<std::mutex> l(m);
  if (!values.known()) return false;
  out = std::move(values);
  values = {};
  return true;
}

#ifndef BP_BLE_ENABLED
void BpRfcomm::loop() {}
#else

static const int AF_BT = 31;
static const int BTPROTO_RFCOMM_ = 3;
static const int SOL_BT = 274;
static const int BT_SECURITY_ = 4;
static const uint8_t BT_SECURITY_LOW_ = 1;
static const uint8_t RFCOMM_CHANNEL = 22;

struct SockAddrRc {
  sa_family_t rc_family;
  uint8_t rc_bdaddr[6];
  uint8_t rc_channel;
};

struct BtSecurity {
  uint8_t level;
  uint8_t key_size;
};

static std::string findBprfMacOnBus(DBusConnection* bus) {
  DBusMessage* msg = dbus_message_new_method_call("org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
  if (!msg) return "";
  DBusError err;
  dbus_error_init(&err);
  DBusMessage* rep = dbus_connection_send_with_reply_and_block(bus, msg, 3000, &err);
  dbus_message_unref(msg);
  if (dbus_error_is_set(&err)) dbus_error_free(&err);
  if (!rep) return "";

  std::string found;
  DBusMessageIter root, objArr;
  if (dbus_message_iter_init(rep, &root) && dbus_message_iter_get_arg_type(&root) == DBUS_TYPE_ARRAY) {
    dbus_message_iter_recurse(&root, &objArr);
    while (found.empty() && dbus_message_iter_get_arg_type(&objArr) == DBUS_TYPE_DICT_ENTRY) {
      DBusMessageIter objEntry, ifaceArr;
      dbus_message_iter_recurse(&objArr, &objEntry);
      dbus_message_iter_next(&objEntry);
      if (dbus_message_iter_get_arg_type(&objEntry) == DBUS_TYPE_ARRAY) {
        dbus_message_iter_recurse(&objEntry, &ifaceArr);
        while (found.empty() && dbus_message_iter_get_arg_type(&ifaceArr) == DBUS_TYPE_DICT_ENTRY) {
          DBusMessageIter ifaceEntry, propArr;
          dbus_message_iter_recurse(&ifaceArr, &ifaceEntry);
          const char* iface = nullptr;
          dbus_message_iter_get_basic(&ifaceEntry, &iface);
          dbus_message_iter_next(&ifaceEntry);
          if (iface && !strcmp(iface, "org.bluez.Device1") &&
              dbus_message_iter_get_arg_type(&ifaceEntry) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&ifaceEntry, &propArr);
            while (found.empty() && dbus_message_iter_get_arg_type(&propArr) == DBUS_TYPE_DICT_ENTRY) {
              DBusMessageIter pe, var;
              dbus_message_iter_recurse(&propArr, &pe);
              const char* pk = nullptr;
              dbus_message_iter_get_basic(&pe, &pk);
              dbus_message_iter_next(&pe);
              dbus_message_iter_recurse(&pe, &var);
              if (pk && !strcmp(pk, "ManufacturerData") && dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
                DBusMessageIter mArr;
                dbus_message_iter_recurse(&var, &mArr);
                while (found.empty() && dbus_message_iter_get_arg_type(&mArr) == DBUS_TYPE_DICT_ENTRY) {
                  DBusMessageIter me, mv, bytes;
                  dbus_message_iter_recurse(&mArr, &me);
                  dbus_uint16_t cid = 0;
                  dbus_message_iter_get_basic(&me, &cid);
                  dbus_message_iter_next(&me);
                  dbus_message_iter_recurse(&me, &mv);
                  if (cid == 0xffff && dbus_message_iter_get_arg_type(&mv) == DBUS_TYPE_ARRAY) {
                    dbus_message_iter_recurse(&mv, &bytes);
                    const uint8_t* ptr = nullptr;
                    int len = 0;
                    dbus_message_iter_get_fixed_array(&bytes, &ptr, &len);
                    if (ptr && len >= 10 && !memcmp(ptr, "BPRF", 4)) {
                      char buf[24];
                      snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X",
                               ptr[4], ptr[5], ptr[6], ptr[7], ptr[8], ptr[9]);
                      found = buf;
                    }
                  }
                  dbus_message_iter_next(&mArr);
                }
              }
              dbus_message_iter_next(&propArr);
            }
          }
          dbus_message_iter_next(&ifaceArr);
        }
      }
      dbus_message_iter_next(&objArr);
    }
  }
  dbus_message_unref(rep);
  return found;
}

static std::string discoverRfcommMac(std::atomic<bool>& quit) {
  DBusError err;
  dbus_error_init(&err);
  DBusConnection* bus = dbus_bus_get_private(DBUS_BUS_SYSTEM, &err);
  if (dbus_error_is_set(&err)) dbus_error_free(&err);
  if (!bus) return "";
  dbus_connection_set_exit_on_disconnect(bus, FALSE);

  std::string mac = findBprfMacOnBus(bus);
  if (mac.empty() && !quit) {
    // Brief passive LE scan to catch the comma's silent BPRF ManufacturerData beacon
    auto call = [&](const char* method) {
      DBusMessage* m = dbus_message_new_method_call("org.bluez", "/org/bluez/hci0", "org.bluez.Adapter1", method);
      if (!m) return;
      DBusError e;
      dbus_error_init(&e);
      if (DBusMessage* r = dbus_connection_send_with_reply_and_block(bus, m, 2000, &e)) dbus_message_unref(r);
      if (dbus_error_is_set(&e)) dbus_error_free(&e);
      dbus_message_unref(m);
    };
    call("StartDiscovery");
    for (int i = 0; i < 12 && !quit && mac.empty(); i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      mac = findBprfMacOnBus(bus);
    }
    call("StopDiscovery");
  }
  dbus_connection_close(bus);
  dbus_connection_unref(bus);
  return mac;
}

static bool parseBdaddr(const std::string& mac, uint8_t out[6]) {
  unsigned b[6];
  if (sscanf(mac.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x", b, b + 1, b + 2, b + 3, b + 4, b + 5) != 6) return false;
  // Linux sockaddr_rc stores BD_ADDR in little-endian byte order
  for (int i = 0; i < 6; i++) out[i] = (uint8_t)b[5 - i];
  return true;
}

static bool sendAll(int fd, const std::string& line, double timeoutS) {
  const double until = rNow() + timeoutS;
  size_t off = 0;
  while (off < line.size()) {
    const double left = until - rNow();
    if (left <= 0) return false;
    pollfd p = {fd, POLLOUT, 0};
    if (poll(&p, 1, (int)(left * 1000) + 1) <= 0) return false;
    const ssize_t n = ::send(fd, line.data() + off, line.size() - off, MSG_NOSIGNAL);
    if (n > 0) off += (size_t)n;
    else if (errno != EAGAIN && errno != EINTR) return false;
  }
  return true;
}

static bool recvLine(int fd, std::string& buf, std::string& out, double timeoutS) {
  const double until = rNow() + timeoutS;
  for (;;) {
    if (const size_t nl = buf.find('\n'); nl != std::string::npos) {
      out = buf.substr(0, nl);
      buf.erase(0, nl + 1);
      return true;
    }
    if (buf.size() > 512 * 1024) return false;
    const double left = until - rNow();
    if (left <= 0) return false;
    pollfd p = {fd, POLLIN, 0};
    if (poll(&p, 1, (int)(left * 1000) + 1) <= 0) return false;
    char tmp[8192];
    const ssize_t n = recv(fd, tmp, sizeof tmp, 0);
    if (n > 0) buf.append(tmp, (size_t)n);
    else if (n == 0) return false;
    else if (errno != EAGAIN && errno != EINTR) return false;
  }
}

static int rfcommConnect(const std::string& mac, double timeoutS) {
  uint8_t bd[6];
  if (!parseBdaddr(mac, bd)) return -1;
  const int fd = socket(AF_BT, SOCK_STREAM, BTPROTO_RFCOMM_);
  if (fd < 0) return -1;
  BtSecurity sec = {BT_SECURITY_LOW_, 0};
  setsockopt(fd, SOL_BT, BT_SECURITY_, &sec, sizeof sec);
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  SockAddrRc addr = {};
  addr.rc_family = AF_BT;
  memcpy(addr.rc_bdaddr, bd, 6);
  addr.rc_channel = RFCOMM_CHANNEL;
  bool ok = connect(fd, (sockaddr*)&addr, sizeof addr) == 0;
  if (!ok && errno == EINPROGRESS) {
    pollfd p = {fd, POLLOUT, 0};
    if (poll(&p, 1, (int)(timeoutS * 1000)) > 0) {
      int err = 0; socklen_t len = sizeof err;
      ok = !getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) && !err;
    }
  }
  if (!ok) { close(fd); return -1; }
  return fd;
}

void BpRfcomm::loop() {
  int reqId = 0;
  int failStreak = 0;
  while (!quit) {
    resetReq = false;
    std::string mac, name = "BluePilot";
    const std::string bondFile = access("/data", W_OK) == 0 ? "/data/tina/bp-bond" : "/tmp/tina-bp-bond";
    if (const char* envMac = getenv("BP_RFCOMM_MAC")) {
      mac = envMac;
    } else {
      BpBond bond;
      if (bpLoadBond(bondFile, bond)) {
        if (!bond.name.empty()) name = bond.name;
        if (!bond.rfcommMac.empty() && failStreak < 2) {
          mac = bond.rfcommMac;
        } else {
          const std::string found = discoverRfcommMac(quit);
          if (!found.empty()) {
            mac = found;
            failStreak = 0;
            if (bond.rfcommMac != found) {
              bond.rfcommMac = found;
              bpSaveBond(bondFile, bond);
              printf("bp-rfcomm: discovered comma BR/EDR address %s\n", found.c_str());
            }
          } else if (!bond.rfcommMac.empty()) {
            mac = bond.rfcommMac;
          } else if (!bond.mac.empty()) {
            mac = bond.mac;
          }
        }
      }
    }
    if (mac.empty()) {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      continue;
    }

    const int fd = rfcommConnect(mac, 4.0);
    if (fd < 0) {
      failStreak++;
      // Optional add-on not installed or comma asleep — quiet backoff
      for (int i = 0; i < 120 && !quit && !resetReq; i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }
    failStreak = 0;

    {
      std::lock_guard<std::mutex> l(m);
      peerLabel = "RFCOMM \u00b7 " + name;
      menuVer.clear();
    }
    printf("bp-rfcomm: connected to %s (%s) ch %d\n", name.c_str(), mac.c_str(), (int)RFCOMM_CHANNEL);

    std::string rxBuf;
    auto rpc = [&](const std::string& op, const std::string& bodyJson, Json& repOut, int& codeOut, double timeoutS = 2.0) -> bool {
      const int id = ++reqId;
      std::string line = "{\"id\":" + std::to_string(id) + ",\"op\":\"" + op + "\"";
      if (!bodyJson.empty()) line += ",\"body\":" + bodyJson;
      line += "}\n";
      if (!sendAll(fd, line, timeoutS)) return false;
      std::string resp;
      if (!recvLine(fd, rxBuf, resp, timeoutS)) return false;
      Json env;
      if (!Json::parse(resp, env) || env.kind != Json::OBJECT) return false;
      codeOut = (int)env["code"].value(0);
      repOut = env["body"];
      return true;
    };

    double nextState = 0, nextSettings = 0;
    int slow = 0;
    bool alive_ = true;
    while (alive_ && !quit && !resetReq) {
      // 1. Outgoing control/settings posts
      for (const To to : {CONTROL, ROAD, SETTINGS}) {
        Letter a;
        { std::lock_guard<std::mutex> l(m); std::swap(a, letter[to]); }
        if (!a.id) continue;
        Reply r;
        r.id = a.id;
        if (rNow() - a.at < 1.5) {
          const std::string op = to == CONTROL ? "control" : "set_settings";
          const std::string body = "{\"pin\":\"" + a.digits + "\"," + a.fields + "}";
          if (!rpc(op, body, r.body, r.code, to == CONTROL ? 1.5 : 2.5)) { alive_ = false; break; }
          if (r.code == 403) pinIs = r.body["error"].text.find("wrong") != std::string::npos ? WRONG : NOT_WANTED;
          if (to != CONTROL) nextSettings = 0;
        }
        std::lock_guard<std::mutex> l(m);
        said[to] = std::move(r);
      }
      if (!alive_) break;

      // 2. 10 Hz /state poll
      if (rNow() >= nextState) {
        nextState = rNow() + 0.1;
        Json ans; int code = 0;
        if (!rpc("state", "", ans, code, 1.5)) { alive_ = false; break; }
        if (code == 200 && ans.kind == Json::OBJECT) {
          std::lock_guard<std::mutex> l(m);
          newest = std::move(ans);
          fresh = true;
          answeredAt = rNow();
        }
      }

      // 3. Periodic settings poll
      const int ev = every.load();
      if (rNow() >= nextSettings || ev < slow) {
        slow = ev; nextSettings = rNow() + slow;
        Json vals; int code = 0;
        if (!rpc("settings_values", "", vals, code, 2.5)) { alive_ = false; break; }
        if (code == 404 || code == 503) noMenu = true;
        else if (code == 200 && vals.kind == Json::OBJECT) {
          noMenu = false;
          if (vals["ver"].text != menuVer) {
            Json list; int lcode = 0;
            if (!rpc("settings", "", list, lcode, 2.5)) { alive_ = false; break; }
            if (lcode == 200 && list.kind == Json::OBJECT) {
              menuVer = list["ver"].text;
              std::lock_guard<std::mutex> l(m);
              menu = std::move(list);
            }
          }
          std::lock_guard<std::mutex> l(m);
          values = std::move(vals);
        }
      }

      // 4. PIN check
      std::string digits;
      { std::lock_guard<std::mutex> l(m); digits.swap(pinToTry); }
      if (!digits.empty()) {
        Json rep; int code = 0;
        if (!rpc("control", "{\"pin\":\"" + digits + "\"}", rep, code, 1.5)) {
          std::lock_guard<std::mutex> l(m);
          if (pinToTry.empty()) pinToTry = digits;
          alive_ = false;
          break;
        }
        const std::string err = rep["error"].text;
        const Pin is = code == 400 && err.find("nothing to change") != std::string::npos ? RIGHT
                     : code == 403 && err.find("wrong") != std::string::npos ? WRONG
                     : code == 429 ? LOCKED
                     : code == 403 || code == 404 ? NOT_WANTED : WAITING;
        std::lock_guard<std::mutex> l(m);
        if (pinToTry.empty()) {
          pinIs = is;
          if (is == WAITING) pinToTry = digits;
        }
      }

      std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    close(fd);
    {
      std::lock_guard<std::mutex> l(m);
      peerLabel.clear();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  }
}
#endif
