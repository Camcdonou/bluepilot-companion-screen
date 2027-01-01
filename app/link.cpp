#include "link.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>

static const int BEACON_PORT = 48511;   // companion_server.py says where it is once a second
static const float GONE = 3;            // silent this long: listen to another one
static const size_t MOST = 512 * 1024;  // an answer is about 6 KB

static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

float Link::wifiSilence() const { std::lock_guard<std::mutex> l(m); return (float)std::min(1e6, now() - answered); }

bool Link::take(Json& out) {
  {
    std::lock_guard<std::mutex> l(m);
    if (fresh) {
      out = std::move(newest);
      fresh = false;
      ble.pauseLive(true);
      return true;
    }
  }
  if (!wifiAlive()) {
    if (rfcomm.take(out)) { ble.pauseLive(true); return true; }
    const bool rfOn = rfcomm.alive();
    ble.pauseLive(rfOn);
    if (!rfOn && ble.takeState(out)) return true;
  }
  return false;
}
float Link::silence() const { return std::min({wifiSilence(), rfcomm.silence(), ble.silence()}); }
std::string Link::address() const {
  if (wifiAlive()) { std::lock_guard<std::mutex> l(m); return ip; }
  if (rfcomm.alive()) return rfcomm.label();
  if (ble.connected()) return ble.label();
  std::lock_guard<std::mutex> l(m);
  return ip;
}
Link::Pin Link::pin() const {
  if (wifiAlive()) return pinIs;
  if (rfcomm.alive()) return (Pin)rfcomm.pin();
  if (ble.connected()) return RIGHT;
  return pinIs;
}

void Link::tryPin(const std::string& digits) {
  rfcomm.tryPin(digits);
  std::lock_guard<std::mutex> l(m);
  pinToTry = digits;
  pinIs = digits.empty() ? NO_PIN : WAITING;
}

void Link::send(To to, int id, const std::string& fields, const std::string& digits) {
  if (!wifiAlive()) {
    if (rfcomm.alive()) { rfcomm.send((BpRfcomm::To)to, id, fields, digits); return; }
    if (to == SETTINGS && ble.connected()) { ble.sendSetting(id, fields); return; }
  }
  std::lock_guard<std::mutex> l(m);
  letter[to] = {id, fields, digits, now()};
}
bool Link::reply(To to, Reply& out) {
  {
    std::lock_guard<std::mutex> l(m);
    if (said[to].id) {
      out = std::move(said[to]); said[to] = {};
      return true;
    }
  }
  BpRfcomm::Reply rr;
  if (rfcomm.reply((BpRfcomm::To)to, rr)) {
    out = {rr.id, rr.code, std::move(rr.body)};
    return true;
  }
  if (to == SETTINGS) {
    BpBle::WriteReply br;
    if (ble.takeSettingReply(br)) {
      out = {br.id, br.code, std::move(br.body)};
      return true;
    }
  }
  return false;
}
bool Link::takeMenu(Json& out) {
  {
    std::lock_guard<std::mutex> l(m);
    if (menu.known()) {
      out = std::move(menu); menu = {};
      return true;
    }
  }
  if (!wifiAlive()) {
    if (rfcomm.takeMenu(out)) return true;
    if (!rfcomm.alive() && ble.takeMenu(out)) return true;
  }
  return false;
}
bool Link::takeValues(Json& out) {
  {
    std::lock_guard<std::mutex> l(m);
    if (values.known()) {
      out = std::move(values); values = {};
      return true;
    }
  }
  if (!wifiAlive()) {
    if (rfcomm.takeValues(out)) return true;
    if (!rfcomm.alive() && ble.takeValues(out)) return true;
  }
  return false;
}

static std::string get(const std::string& ip, const char* path) { return std::string("GET ") + path + " HTTP/1.0\r\nHost: " + ip + "\r\n\r\n"; }
static std::string post(const std::string& ip, const char* path, const std::string& json) {
  return std::string("POST ") + path + " HTTP/1.0\r\nHost: " + ip + "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(json.size()) + "\r\n\r\n" + json;
}

void Link::post(To to, const std::string& where, int port) {
  Letter a;
  { std::lock_guard<std::mutex> l(m); std::swap(a, letter[to]); }
  if (!a.id) return;
  Reply r;
  r.id = a.id;
  std::string body;
  if (now() - a.at < 1)  // older than that, the moment has passed
    r.code = ask(where, port, ::post(where, to == CONTROL ? "/control" : "/settings", "{\"pin\":\"" + a.digits + "\"," + a.fields + "}"), body, to == CONTROL ? 1.2 : 2.5);
  if (!Json::parse(body, r.body)) r.body = {};
  if (r.code == 403) pinIs = body.find("wrong") != std::string::npos ? WRONG : NOT_WANTED;
  if (to != CONTROL) nextSettings = 0;  // one setting can change what others may do
  std::lock_guard<std::mutex> l(m);
  said[to] = std::move(r);
}

void Link::settings(const std::string& where, int port) {
  if (now() < nextSettings && every >= slow) return;  // or right away when someone starts to look
  slow = every; nextSettings = now() + slow;
  std::string body;
  Json is;
  int code = ask(where, port, get(where, "/settings/values"), body, 2.5);
  if (code == 404 || code == 503) noMenu = true;
  if (code != 200 || !Json::parse(body, is)) return;
  noMenu = false;
  if (is["ver"].text != menuVer) {
    Json list;
    code = ask(where, port, get(where, "/settings"), body, 2.5);
    if (code != 200 || !Json::parse(body, list)) return;
    menuVer = list["ver"].text;
    std::lock_guard<std::mutex> l(m);
    menu = std::move(list);
  }
  std::lock_guard<std::mutex> l(m);
  values = std::move(is);
}

int Link::ask(const std::string& ip, int port, const std::string& q, std::string& body, double most) {
  const int s = socket(AF_INET, SOCK_STREAM, 0);
  if (s < 0) return 0;
  fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
  sockaddr_in to = {};
  to.sin_family = AF_INET; to.sin_port = htons((uint16_t)port);
  const double until = now() + most;
  const auto wait = [&](short what) {
    pollfd p = {s, what, 0};
    const double left = until - now();
    return left > 0 && poll(&p, 1, (int)(left * 1000) + 1) > 0;
  };
  std::string got;
  bool ok = inet_pton(AF_INET, ip.c_str(), &to.sin_addr) == 1 && (connect(s, (sockaddr*)&to, sizeof to) == 0 || (errno == EINPROGRESS && wait(POLLOUT)));
  if (ok) {
    int bad = 0; socklen_t n = sizeof bad;
    ok = !getsockopt(s, SOL_SOCKET, SO_ERROR, &bad, &n) && !bad;
  }
#ifdef MSG_NOSIGNAL
  const int quiet = MSG_NOSIGNAL;
#else
  const int quiet = 0;
#endif
  ok = ok && ::send(s, q.data(), q.size(), quiet) == (ssize_t)q.size();
  while (ok) {
    char t[8192];
    const ssize_t n = recv(s, t, sizeof t, 0);
    if (n > 0) { got.append(t, (size_t)n); ok = got.size() < MOST; }
    else if (n == 0) break;
    else if (errno == EAGAIN || errno == EWOULDBLOCK) ok = wait(POLLIN);
    else if (errno != EINTR) ok = false;
  }
  close(s);
  const size_t head = got.find("\r\n\r\n");
  if (!ok || head == std::string::npos || got.compare(0, 5, "HTTP/")) return 0;
  body = got.substr(head + 4);
  const size_t gap = got.find(' ');
  return gap < 12 ? atoi(got.c_str() + gap) : 0;
}

void Link::loop() {
  const int s = socket(AF_INET, SOCK_DGRAM, 0);
  const int one = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#ifdef SO_REUSEPORT
  setsockopt(s, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
#endif
  sockaddr_in here = {};
  here.sin_family = AF_INET; here.sin_port = htons(BEACON_PORT); here.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(s, (sockaddr*)&here, sizeof here)) perror("listening for the comma");
  int port = 0;
  if (const char* fixed = getenv("COMMA")) {  // for testing: an address, and maybe :port
    const std::string f = fixed; const size_t colon = f.find(':');
    port = colon == std::string::npos ? 8099 : atoi(f.c_str() + colon + 1);
    std::lock_guard<std::mutex> l(m); ip = f.substr(0, colon);
  }
  double next = 0, found = -1e9;
  while (!quit) {
    pollfd p = {s, POLLIN, 0};
    poll(&p, 1, (int)std::clamp((next - now()) * 1000, 1.0, 100.0));
    char t[1024];
    sockaddr_in from = {}; socklen_t n = sizeof from;
    ssize_t len;
    while ((len = recvfrom(s, t, sizeof t, MSG_DONTWAIT, (sockaddr*)&from, &n)) > 0) {
      Json b;
      if (!Json::parse(std::string(t, (size_t)len), b) || b["type"].text != "beacon") continue;
      const float where = b["http_port"].value(0);
      if (where < 1 || where > 65535 || getenv("COMMA") || (port && wifiSilence() < GONE) || now() - found < 1.5) continue;  // the one we have still answers
      char a[INET_ADDRSTRLEN];
      if (!inet_ntop(AF_INET, &from.sin_addr, a, sizeof a)) continue;
      found = now(); port = (int)where; next = 0; nextSettings = 0; menuVer.clear();
      std::lock_guard<std::mutex> l(m);
      ip = a;
    }
    if (port) for (const To to : {CONTROL, ROAD, SETTINGS}) post(to, address(), port);
    if (!port || now() < next) continue;
    next = now() + 0.1;
    std::string body;
    Json answer;
    if (ask(address(), port, get(address(), "/state"), body) == 200 && Json::parse(body, answer) && answer.kind == Json::OBJECT) {
      std::lock_guard<std::mutex> l(m);
      newest = std::move(answer); fresh = true; answered = now();
    } else { next = now() + 0.4; continue; }
    settings(address(), port);

    std::string digits;
    { std::lock_guard<std::mutex> l(m); digits.swap(pinToTry); }
    if (digits.empty()) continue;
    // Only the PIN and nothing to do: a right one is told that there is nothing to change.
    const std::string json = "{\"pin\":\"" + digits + "\"}";
    const int code = ask(address(), port, ::post(address(), "/control", json), body);
    const Pin is = code == 400 && body.find("nothing to change") != std::string::npos ? RIGHT : code == 403 && body.find("wrong") != std::string::npos ? WRONG : code == 429 ? LOCKED : code == 403 || code == 404 ? NOT_WANTED : WAITING;
    std::lock_guard<std::mutex> l(m);
    if (!pinToTry.empty()) continue;  // another one was typed meanwhile
    pinIs = is;
    if (is == WAITING) pinToTry = digits;  // it didn't say: again with the next answer
  }
  close(s);
}
