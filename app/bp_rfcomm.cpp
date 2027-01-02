// Optional Tier 2 Bluetooth RFCOMM client (channel 22) over Linux AF_BLUETOOTH sockets.
#include "bp_rfcomm.h"

#include <errno.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "bp_crypto.h"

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

bool BpRfcomm::takeMachine(Json& out) {
  std::lock_guard<std::mutex> l(m);
  if (!machineNews) return false;
  out = std::move(machine); machine = {};
  machineNews = false;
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

void BpRfcomm::setTarget(const std::string& mac, uint8_t addrType, const std::string& name) {
  std::lock_guard<std::mutex> l(m);
  const bool changed = !mac.empty() && mac != targetMac;
  targetMac = mac;
  targetAddrType = addrType ? addrType : 2;
  if (!name.empty()) targetName = name;
  if (changed) wakeReq = true;
}

#ifndef BP_BLE_ENABLED
void BpRfcomm::loop() {}
#else

static const int AF_BT = 31;
static const int BTPROTO_L2CAP_ = 0;
static const int SOL_BT = 274;
static const int BT_SECURITY_ = 4;
static const uint8_t BT_SECURITY_LOW_ = 1;
static const uint16_t L2CAP_PSM = 0x0080;
static const size_t L2CAP_CHUNK = 224;

struct SockAddrL2 {
  sa_family_t l2_family;
  uint16_t l2_psm;
  uint8_t l2_bdaddr[6];
  uint16_t l2_cid;
  uint8_t l2_bdaddr_type;  // 1=LE_PUBLIC, 2=LE_RANDOM
};

struct BtSecurity {
  uint8_t level;
  uint8_t key_size;
};

static bool parseBdaddr(const std::string& mac, uint8_t out[6]) {
  unsigned b[6];
  if (sscanf(mac.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x", b, b + 1, b + 2, b + 3, b + 4, b + 5) != 6) return false;
  // Linux sockaddr_l2 stores BD_ADDR in little-endian byte order
  for (int i = 0; i < 6; i++) out[i] = (uint8_t)b[5 - i];
  return true;
}

static bool sendAll(int fd, const std::string& line, double timeoutS, int* errOut = nullptr) {
  const double until = rNow() + timeoutS;
  size_t off = 0;
  while (off < line.size()) {
    const double left = until - rNow();
    if (left <= 0) { if (errOut) *errOut = ETIMEDOUT; return false; }
    pollfd p = {fd, POLLOUT, 0};
    if (poll(&p, 1, (int)(left * 1000) + 1) <= 0) { if (errOut) *errOut = ETIMEDOUT; return false; }
    const size_t chunk = std::min(L2CAP_CHUNK, line.size() - off);
    const ssize_t n = ::send(fd, line.data() + off, chunk, MSG_NOSIGNAL);
    if (n > 0) off += (size_t)n;
    else if (errno != EAGAIN && errno != EINTR) { if (errOut) *errOut = errno; return false; }
  }
  return true;
}

// Answers come packed, each building on the ones before it. An add-on from before that sends plain lines.
struct Unpacker {
  z_stream z = {};
  bool ok = inflateInit(&z) == Z_OK;
  ~Unpacker() { if (ok) inflateEnd(&z); }
  bool open(const char* data, size_t n, std::string& out) {
    out.clear();
    z.next_in = (Bytef*)data; z.avail_in = (uInt)n;
    while (ok) {
      char t[8192];
      z.next_out = (Bytef*)t; z.avail_out = sizeof t;
      const int r = inflate(&z, Z_SYNC_FLUSH);
      if (r != Z_OK && r != Z_BUF_ERROR) break;
      out.append(t, sizeof t - z.avail_out);
      if (out.size() > MOST) break;
      if (z.avail_out) return !z.avail_in;
    }
    return false;
  }
  static const size_t MOST = 512 * 1024;
};

// The link's encryption, from the pairing with BluePilot: see Keys in comma/bp_rfcomm_bridge.py
struct Seal {
  BpBytes out, in;
  uint64_t sent = 0, got = 0;
  bool on() const { return !out.empty(); }
  void start(const BpBytes& secret, const BpBytes& ours, const BpBytes& theirs) {
    const auto text = [](const std::string& s) { return BpBytes(s.begin(), s.end()); };
    const BpBytes key = bpHmacSha256(secret, text("bluepilot-companion-screen link v1"));
    const auto way = [&](const std::string& name) {
      BpBytes b = text(name + '\0');
      b.insert(b.end(), ours.begin(), ours.end());
      b.insert(b.end(), theirs.begin(), theirs.end());
      return bpHmacSha256(key, b);
    };
    in = way("to screen");
    out = way("to comma");
  }
  static BpBytes number(uint64_t n) {
    BpBytes b(12, 0);
    for (int i = 11; i > 3; i--, n >>= 8) b[i] = (uint8_t)n;
    return b;
  }
  bool close(std::string& line) {
    std::string shut;
    if (!bpAesGcmEncrypt(out, number(sent++), line, shut)) return false;
    line = "S";
    for (int i = 0; i < 4; i++) line += (char)(shut.size() >> 8 * i & 255);
    line += shut;
    return true;
  }
  bool open(const char* data, size_t n, std::string& plain) {
    BpBytes p;
    if (!bpAesGcmDecrypt(in, number(got++), BpBytes(data, data + n), "", p)) return false;
    plain.assign(p.begin(), p.end());
    return true;
  }
};

static bool recvAnswer(int fd, Seal& seal, Unpacker& unpack, std::string& buf, std::string& out, double idleTimeoutS, int* errOut = nullptr, double maxTotalS = 15.0) {
  const double hardUntil = rNow() + std::max(idleTimeoutS, maxTotalS);
  double idleUntil = rNow() + idleTimeoutS;
  for (;;) {
    if (!buf.empty() && buf[0] != (seal.on() ? 'S' : buf[0])) { if (errOut) *errOut = EBADMSG; return false; }  // locked: nothing else will do
    if (!buf.empty() && (buf[0] == 'Z' || buf[0] == 'S')) {
      if (buf.size() >= 5) {
        const auto b = [&](int i) { return (size_t)(uint8_t)buf[i]; };
        const size_t n = b(1) | b(2) << 8 | b(3) << 16 | b(4) << 24;
        if (n > Unpacker::MOST) { if (errOut) *errOut = EMSGSIZE; return false; }
        if (buf.size() >= 5 + n) {
          std::string plain;
          const bool good = seal.on() ? seal.open(buf.data() + 5, n, plain) && unpack.open(plain.data(), plain.size(), out)
                                      : unpack.open(buf.data() + 5, n, out);
          buf.erase(0, 5 + n);
          if (!good && errOut) *errOut = EBADMSG;
          return good;
        }
      }
    } else if (const size_t nl = buf.find('\n'); nl != std::string::npos) {
      out = buf.substr(0, nl);
      buf.erase(0, nl + 1);
      return true;
    }
    if (buf.size() > 512 * 1024) { if (errOut) *errOut = EMSGSIZE; return false; }
    const double left = std::min(idleUntil, hardUntil) - rNow();
    if (left <= 0) { if (errOut) *errOut = ETIMEDOUT; return false; }
    pollfd p = {fd, POLLIN, 0};
    if (poll(&p, 1, (int)(left * 1000) + 1) <= 0) { if (errOut) *errOut = ETIMEDOUT; return false; }
    char tmp[8192];
    const ssize_t n = recv(fd, tmp, sizeof tmp, 0);
    if (n > 0) {
      buf.append(tmp, (size_t)n);
      idleUntil = rNow() + idleTimeoutS;
    } else if (n == 0) { if (errOut) *errOut = 0; return false; }
    else if (errno != EAGAIN && errno != EINTR) { if (errOut) *errOut = errno; return false; }
  }
}

// For trying it at a desk: bp_rfcomm_bridge.py --tcp <port>
static int deskConnect(int port) {
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in to = {};
  to.sin_family = AF_INET; to.sin_port = htons((uint16_t)port); to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (fd >= 0 && connect(fd, (sockaddr*)&to, sizeof to) == 0) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); return fd; }
  if (fd >= 0) close(fd);
  return -1;
}

static int l2capConnect(const std::string& mac, uint8_t addrType, double timeoutS) {
  uint8_t bd[6];
  if (!parseBdaddr(mac, bd)) return -1;
  const int fd = socket(AF_BT, SOCK_SEQPACKET, BTPROTO_L2CAP_);
  if (fd < 0) return -1;
  BtSecurity sec = {BT_SECURITY_LOW_, 0};
  setsockopt(fd, SOL_BT, BT_SECURITY_, &sec, sizeof sec);
  // Bind local socket as LE so Linux sets chan->mode = L2CAP_MODE_LE_FLOWCTL (2-byte SDU header)
  SockAddrL2 local = {};
  local.l2_family = AF_BT;
  local.l2_bdaddr_type = 1;  // BDADDR_LE_PUBLIC
  bind(fd, (sockaddr*)&local, sizeof local);
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  SockAddrL2 addr = {};
  addr.l2_family = AF_BT;
  addr.l2_psm = L2CAP_PSM;  // little-endian on ARM64
  memcpy(addr.l2_bdaddr, bd, 6);
  addr.l2_cid = 0;
  addr.l2_bdaddr_type = addrType;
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
  while (!quit) {
    resetReq = false;
    wakeReq = false;
    std::string mac, name = "BluePilot";
    uint8_t addrType = 2;
    if (const char* envMac = getenv("BP_RFCOMM_MAC")) {
      mac = envMac;
    } else {
      std::lock_guard<std::mutex> l(m);
      mac = targetMac;
      addrType = targetAddrType;
      if (!targetName.empty()) name = targetName;
    }
    if (mac.empty()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      continue;
    }

    const char* desk = getenv("BP_RFCOMM_TCP");
    int fd = desk ? deskConnect(atoi(desk)) : l2capConnect(mac, addrType, 3.0);
    if (fd < 0 && !desk) fd = l2capConnect(mac, addrType == 2 ? 1 : 2, 2.0);
    if (fd < 0) {
      // Optional add-on not installed or comma asleep — quiet backoff (wakes early if BLE connects to a new MAC)
      for (int i = 0; i < 80 && !quit && !resetReq && !wakeReq; i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }

    sockOpen = true;
    {
      std::lock_guard<std::mutex> l(m);
      peerLabel = "BT+ \u00b7 " + name;
      menuVer.clear();
    }
    uint16_t sndMtu = 0, rcvMtu = 0;
    socklen_t ml = sizeof sndMtu;
    getsockopt(fd, SOL_BT, 12, &sndMtu, &ml);
    ml = sizeof rcvMtu;
    getsockopt(fd, SOL_BT, 13, &rcvMtu, &ml);
    printf("bp-l2cap: connected to %s (%s type=%d) PSM 0x%04x sndMtu=%u rcvMtu=%u\n",
           name.c_str(), mac.c_str(), (int)addrType, (unsigned)L2CAP_PSM, (unsigned)sndMtu, (unsigned)rcvMtu);

    std::string rxBuf;
    Unpacker unpack;
    Seal seal;
    auto rpc = [&](const std::string& op, const std::string& bodyJson, Json& repOut, int& codeOut, double timeoutS = 2.0, const std::string& more = "") -> bool {
      const int id = ++reqId;
      std::string line = "{\"id\":" + std::to_string(id) + ",\"z\":1,\"op\":\"" + op + "\"";
      if (!bodyJson.empty()) line += ",\"body\":" + bodyJson;
      if (!more.empty()) line += more;
      line += "}\n";
      if (seal.on() && !seal.close(line)) return false;
      int err = -1;
      if (!sendAll(fd, line, timeoutS, &err)) {
        printf("bp-l2cap: %s send failed err=%d\n", op.c_str(), err);
        return false;
      }
      std::string resp;
      if (!recvAnswer(fd, seal, unpack, rxBuf, resp, timeoutS, &err)) {
        printf("bp-l2cap: %s recv failed err=%d rxBuf=%zu\n", op.c_str(), err, rxBuf.size());
        return false;
      }
      Json env;
      if (!Json::parse(resp, env) || env.kind != Json::OBJECT) {
        printf("bp-l2cap: %s bad json len=%zu\n", op.c_str(), resp.size());
        return false;
      }
      codeOut = (int)env["code"].value(0);
      repOut = env["body"];
      return true;
    };

    double nextState = 0, nextSettings = 0, machineAt = -1e9, machineWait = 0;
    int slow = 0;
    bool alive_ = true;
    // Lock the link with the pairing. An add-on from before that doesn't know the word, and that will do until the first
    // time this comma did: from then on nothing (a PIN least of all) goes out in the open.
    BpBond bond;
    const std::string lockedPath = bpBondPath() + ".locked";
    bool mustLock = false;
    if (bpLoadBond(bpBondPath(), bond)) {
      if (FILE* f = fopen(lockedPath.c_str(), "r")) {
        char was[80] = {};
        mustLock = fgets(was, sizeof was, f) && bond.service == was;
        fclose(f);
      }
      const BpBytes ours = bpRandomBytes(16);
      BpBytes theirs;
      Json rep; int code = 0;
      if (!rpc("hello", "", rep, code, 2.0, ",\"nonce\":\"" + bpHexEncode(ours) + "\"")) alive_ = false;
      else if (code == 200 && bpHexDecode(rep["nonce"].text, theirs) && theirs.size() == 16) {
        seal.start(bond.secret, ours, theirs);
        alive_ = rpc("version", "", rep, code) && code == 200;
        if (alive_ && !mustLock)
          if (FILE* f = fopen(lockedPath.c_str(), "w")) { fputs(bond.service.c_str(), f); fclose(f); }
        printf("bp-l2cap: %s\n", alive_ ? "locked with the pairing" : "the comma doesn't know this pairing");
      } else if (mustLock) { alive_ = false; printf("bp-l2cap: the comma won't lock the link (%d), so no\n", code); }
    }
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

      // The bookmark, and now and then how the comma itself is doing
      if (marking.exchange(0)) {
        Json rep; int code = 0;
        if (!rpc("bookmark", "", rep, code, 1.5)) { markSaid = -1; alive_ = false; break; }
        markSaid = code == 200 ? 1 : code == 404 ? 2 : -1;
      }
      if (rNow() - machineAt >= (machineWait > 0 ? machineWait : machineEvery.load())) {
        machineAt = rNow();
        Json rep; int code = 0;
        if (!rpc("device", "", rep, code, 1.5)) { alive_ = false; break; }
        machineWait = code == 200 ? 0 : code == 503 ? 1 : 60;
        if (code != 503) {
          std::lock_guard<std::mutex> l(m);
          machine = code == 200 ? std::move(rep) : Json(); machineNews = true;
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
    if (marking.exchange(0)) markSaid = -1;  // not later: that would be another moment
    sockOpen = false;
    {
      std::lock_guard<std::mutex> l(m);
      peerLabel.clear();
    }
    for (int i = 0; i < 15 && !quit && !resetReq && !wakeReq; i++)
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}
#endif
