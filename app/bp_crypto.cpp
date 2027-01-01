// Native BluePilot 8 BLE Companion crypto, framing, and JSON translation.
#include "bp_crypto.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef BP_BLE_ENABLED
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <sodium.h>
#endif

#ifdef BP_BLE_ENABLED
static const char* const SPAKE_M_HEX = "d048032c6ea0b6d697ddc2e86bda85a33adac920f1bf18e1b0c6d166a5cecdaf";
static const char* const SPAKE_N_HEX = "d3bfb518f44f3430f29d0c92af503865a1ed3281dc69b35dd868ba85f886c4ab";
static const char* const SPAKE_PHONE = "BluePilot phone v1";

static BpBytes bytesOf(const char* s, size_t n) { return BpBytes((const uint8_t*)s, (const uint8_t*)s + n); }
static void appendBytes(BpBytes& dst, const BpBytes& src) { dst.insert(dst.end(), src.begin(), src.end()); }
static void appendStr(BpBytes& dst, const char* s, size_t n) { dst.insert(dst.end(), (const uint8_t*)s, (const uint8_t*)s + n); }
static void appendLenField(BpBytes& dst, const uint8_t* p, size_t n) {
  uint64_t len = (uint64_t)n;
  for (int i = 0; i < 8; i++) dst.push_back((uint8_t)((len >> (8 * i)) & 0xff));
  dst.insert(dst.end(), p, p + n);
}
#endif

std::string bpHexEncode(const BpBytes& b) {
  static const char hex[] = "0123456789abcdef";
  std::string out;
  out.reserve(b.size() * 2);
  for (uint8_t v : b) { out.push_back(hex[v >> 4]); out.push_back(hex[v & 0xf]); }
  return out;
}

bool bpHexDecode(const std::string& hex, BpBytes& out) {
  if (hex.size() % 2 != 0) return false;
  out.clear();
  out.reserve(hex.size() / 2);
  auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
  };
  for (size_t i = 0; i < hex.size(); i += 2) {
    int hi = nibble(hex[i]), lo = nibble(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out.push_back((uint8_t)((hi << 4) | lo));
  }
  return true;
}

#ifdef BP_BLE_ENABLED
BpBytes bpRandomBytes(size_t n) {
  BpBytes out(n);
  if (n > 0) RAND_bytes(out.data(), (int)n);
  return out;
}

BpBytes bpSha256(const BpBytes& data) {
  BpBytes out(32);
  SHA256(data.data(), data.size(), out.data());
  return out;
}

BpBytes bpSha512(const BpBytes& data) {
  BpBytes out(64);
  SHA512(data.data(), data.size(), out.data());
  return out;
}

BpBytes bpHmacSha256(const BpBytes& key, const BpBytes& data) {
  BpBytes out(32);
  unsigned int len = 0;
  HMAC(EVP_sha256(), key.data(), (int)key.size(), data.data(), data.size(), out.data(), &len);
  out.resize(len);
  return out;
}

BpBytes bpHkdfSha256(const BpBytes& ikm, const std::string& info, size_t outLen) {
  const BpBytes zeroSalt(32, 0);
  const BpBytes prk = bpHmacSha256(zeroSalt, ikm);
  BpBytes okm, prev;
  uint8_t counter = 1;
  while (okm.size() < outLen) {
    BpBytes in = prev;
    appendStr(in, info.data(), info.size());
    in.push_back(counter++);
    prev = bpHmacSha256(prk, in);
    appendBytes(okm, prev);
  }
  okm.resize(outLen);
  return okm;
}

bool bpAesGcmDecrypt(const BpBytes& key32, const BpBytes& nonce12, const BpBytes& ctAndTag, const std::string& aad, BpBytes& plainOut) {
  if (key32.size() != 32 || nonce12.size() != 12 || ctAndTag.size() < 16) return false;
  const size_t ctLen = ctAndTag.size() - 16;
  const uint8_t* tag = ctAndTag.data() + ctLen;
  EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
  if (!ctx) return false;
  bool ok = false;
  plainOut.assign(ctLen, 0);
  int len = 0, total = 0;
  if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
      EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1 &&
      EVP_DecryptInit_ex(ctx, nullptr, nullptr, key32.data(), nonce12.data()) == 1) {
    bool aadOk = true;
    if (!aad.empty()) aadOk = EVP_DecryptUpdate(ctx, nullptr, &len, (const uint8_t*)aad.data(), (int)aad.size()) == 1;
    bool ctOk = aadOk && (ctLen == 0 || EVP_DecryptUpdate(ctx, plainOut.data(), &len, ctAndTag.data(), (int)ctLen) == 1);
    total = ctLen == 0 ? 0 : len;
    if (ctOk &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, (void*)tag) == 1 &&
        EVP_DecryptFinal_ex(ctx, plainOut.data() + total, &len) == 1) {
      total += len;
      plainOut.resize((size_t)total);
      ok = true;
    }
  }
  EVP_CIPHER_CTX_free(ctx);
  if (!ok) plainOut.clear();
  return ok;
}

bool bpAesGcmEncrypt(const BpBytes& key32, const BpBytes& nonce12, const std::string& plain, std::string& ctAndTag) {
  if (key32.size() != 32 || nonce12.size() != 12) return false;
  EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
  if (!ctx) return false;
  ctAndTag.assign(plain.size() + 16, '\0');
  uint8_t* out = (uint8_t*)ctAndTag.data();
  int len = 0, rest = 0;
  const bool ok = EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, key32.data(), nonce12.data()) == 1 &&
                  EVP_EncryptUpdate(ctx, out, &len, (const uint8_t*)plain.data(), (int)plain.size()) == 1 &&
                  EVP_EncryptFinal_ex(ctx, out + len, &rest) == 1 && (size_t)(len + rest) == plain.size() &&
                  EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, out + plain.size()) == 1;
  EVP_CIPHER_CTX_free(ctx);
  return ok;
}

bool BpSpake2::start(const std::string& serviceUuid, const std::string& digits6, BpBytes& clientPoint32) {
  if (sodium_init() < 0) return false;
  if (serviceUuid.empty() || digits6.size() != 6) return false;
  service = serviceUuid;
  BpBytes mPt;
  if (!bpHexDecode(SPAKE_M_HEX, mPt) || mPt.size() != 32) return false;

  BpBytes seed = bytesOf("BluePilot code v1\0", 18);
  appendStr(seed, service.data(), service.size());
  appendStr(seed, digits6.data(), digits6.size());
  const BpBytes h = bpSha512(seed);
  crypto_core_ed25519_scalar_reduce(w, h.data());
  crypto_core_ed25519_scalar_random(x);

  uint8_t xG[32], wM[32];
  if (crypto_scalarmult_ed25519_base_noclamp(xG, x) != 0) return false;
  if (crypto_scalarmult_ed25519_noclamp(wM, w, mPt.data()) != 0) return false;
  if (crypto_core_ed25519_add(pA, xG, wM) != 0) return false;
  clientPoint32.assign(pA, pA + 32);
  return true;
}

bool BpSpake2::finish(const BpBytes& serverPoint32, BpBytes& confirmA32, BpBytes& expectedConfirmB32, BpBytes& codeKey32) const {
  if (serverPoint32.size() != 32) return false;
  if (crypto_core_ed25519_is_valid_point(serverPoint32.data()) != 1) return false;
  BpBytes nPt;
  if (!bpHexDecode(SPAKE_N_HEX, nPt) || nPt.size() != 32) return false;

  uint8_t wN[32], unmasked[32], eight[32] = {}, cleared[32], shared[32];
  eight[0] = 8;
  if (crypto_scalarmult_ed25519_noclamp(wN, w, nPt.data()) != 0) return false;
  if (crypto_core_ed25519_sub(unmasked, serverPoint32.data(), wN) != 0) return false;
  if (crypto_scalarmult_ed25519_noclamp(cleared, eight, unmasked) != 0) return false;
  if (crypto_scalarmult_ed25519_noclamp(shared, x, cleared) != 0) return false;

  uint8_t wRev[32];
  for (int i = 0; i < 32; i++) wRev[i] = w[31 - i];

  BpBytes transcript;
  appendLenField(transcript, (const uint8_t*)SPAKE_PHONE, strlen(SPAKE_PHONE));
  appendLenField(transcript, (const uint8_t*)service.data(), service.size());
  appendLenField(transcript, pA, 32);
  appendLenField(transcript, serverPoint32.data(), 32);
  appendLenField(transcript, shared, 32);
  appendLenField(transcript, wRev, 32);

  const BpBytes digest = bpSha256(transcript);
  const BpBytes d0(digest.begin(), digest.begin() + 16);
  const BpBytes d1(digest.begin() + 16, digest.end());
  const BpBytes keys = bpHkdfSha256(d1, "ConfirmationKeys", 32);
  const BpBytes kA(keys.begin(), keys.begin() + 16);
  const BpBytes kB(keys.begin() + 16, keys.end());

  confirmA32 = bpHmacSha256(kA, transcript);
  expectedConfirmB32 = bpHmacSha256(kB, transcript);
  codeKey32 = bpHkdfSha256(d0, "BluePilot enrollment v1", 32);
  return true;
}

BpBytes BpCipher::init(Mode mode, const BpBytes& secret32, const BpBytes& challenge, const BpBytes& nonceIn) {
  const BpBytes nonce = nonceIn.size() == 8 ? nonceIn : bpRandomBytes(8);
  BpBytes transcript;
  if (mode != PARKED_PAIR) appendBytes(transcript, challenge);
  appendBytes(transcript, nonce);

  BpBytes proofIn, cmdIn, respIn;
  if (mode == PARKED_PAIR) {
    proofIn = bytesOf("BluePilot Companion v2 session\0", 31);
    cmdIn = bytesOf("BluePilot Companion v2 command\0", 31);
    respIn = bytesOf("BluePilot Companion v2 response\0", 32);
    aad = "BluePilot Companion v2";
  } else if (mode == PARKED_RECONNECT) {
    proofIn = bytesOf("BluePilot Companion v2 reconnect\0", 33);
    cmdIn = bytesOf("BluePilot Companion v2 command\0", 31);
    respIn = bytesOf("BluePilot Companion v2 response\0", 32);
    aad = "BluePilot Companion v2";
  } else {
    proofIn = bytesOf("BluePilot Companion live v1 reconnect\0", 38);
    cmdIn = bytesOf("BluePilot Companion live v1 command\0", 36);
    respIn = bytesOf("BluePilot Companion live v1 response\0", 37);
    aad = "BluePilot Companion live v1";
  }
  appendBytes(proofIn, transcript);
  appendBytes(cmdIn, transcript);
  appendBytes(respIn, transcript);

  const BpBytes tag = bpHmacSha256(secret32, proofIn);
  cmdKey = bpHmacSha256(secret32, cmdIn);
  respKey = bpHmacSha256(secret32, respIn);

  BpBytes proof = nonce;
  proof.insert(proof.end(), tag.begin(), tag.begin() + 12);
  return proof;
}

BpBytes BpCipher::sealCommand(uint32_t seq, uint8_t op, uint32_t arg24, const BpBytes& extra) const {
  BpBytes body;
  body.reserve(8 + extra.size());
  body.push_back((uint8_t)((seq >> 24) & 0xff));
  body.push_back((uint8_t)((seq >> 16) & 0xff));
  body.push_back((uint8_t)((seq >> 8) & 0xff));
  body.push_back((uint8_t)(seq & 0xff));
  body.push_back(op);
  body.push_back((uint8_t)((arg24 >> 16) & 0xff));
  body.push_back((uint8_t)((arg24 >> 8) & 0xff));
  body.push_back((uint8_t)(arg24 & 0xff));
  appendBytes(body, extra);
  const BpBytes tag = bpHmacSha256(cmdKey, body);
  body.insert(body.end(), tag.begin(), tag.begin() + 12);
  return body;
}

bool BpCipher::openReply(uint32_t seq, const BpBytes& ciphertext, BpBytes& plainOut) const {
  BpBytes iv(12, 0);
  iv[8] = (uint8_t)((seq >> 24) & 0xff);
  iv[9] = (uint8_t)((seq >> 16) & 0xff);
  iv[10] = (uint8_t)((seq >> 8) & 0xff);
  iv[11] = (uint8_t)(seq & 0xff);
  return bpAesGcmDecrypt(respKey, iv, ciphertext, aad, plainOut);
}
#else
BpBytes bpRandomBytes(size_t n) { return BpBytes(n, 0); }
BpBytes bpSha256(const BpBytes&) { return {}; }
BpBytes bpSha512(const BpBytes&) { return {}; }
BpBytes bpHmacSha256(const BpBytes&, const BpBytes&) { return {}; }
BpBytes bpHkdfSha256(const BpBytes&, const std::string&, size_t) { return {}; }
bool bpAesGcmEncrypt(const BpBytes&, const BpBytes&, const std::string&, std::string&) { return false; }
bool bpAesGcmDecrypt(const BpBytes&, const BpBytes&, const BpBytes&, const std::string&, BpBytes&) { return false; }
bool BpSpake2::start(const std::string&, const std::string&, BpBytes&) { (void)w; (void)x; (void)pA; return false; }
bool BpSpake2::finish(const BpBytes&, BpBytes&, BpBytes&, BpBytes&) const { return false; }
BpBytes BpCipher::init(Mode, const BpBytes&, const BpBytes&, const BpBytes&) { return {}; }
BpBytes BpCipher::sealCommand(uint32_t, uint8_t, uint32_t, const BpBytes&) const { return {}; }
bool BpCipher::openReply(uint32_t, const BpBytes&, BpBytes&) const { return false; }
#endif

// ===== Bond Persistence =====
std::string bpBondPath() {
  if (const char* p = getenv("BP_BOND")) return p;
  return access("/data", W_OK) == 0 ? "/data/tina/bp-bond" : "/tmp/tina-bp-bond";
}

bool bpLoadBond(const std::string& path, BpBond& out) {
  out = {};
  FILE* f = fopen(path.c_str(), "r");
  if (!f) return false;
  char line[256];
  std::string secretHex;
  while (fgets(line, sizeof line, f)) {
    std::string s = line;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    const size_t eq = s.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = s.substr(0, eq), v = s.substr(eq + 1);
    if (k == "name") out.name = v;
    else if (k == "mac") out.mac = v;
    else if (k == "rfcomm_mac") out.rfcommMac = v;
    else if (k == "service") out.service = v;
    else if (k == "secret") secretHex = v;
  }
  fclose(f);
  return bpHexDecode(secretHex, out.secret) && out.valid();
}

bool bpSaveBond(const std::string& path, const BpBond& bond) {
  if (!bond.valid()) return false;
  if (const size_t slash = path.rfind('/'); slash != std::string::npos)
    mkdir(path.substr(0, slash).c_str(), 0755);
  const std::string next = path + ".new";
  const mode_t was = umask(077);
  FILE* f = fopen(next.c_str(), "w");
  umask(was);
  if (!f) return false;
  auto clean = [](const std::string& s) {
    std::string o;
    for (char c : s) if (c != '\n' && c != '\r') o += c;
    return o;
  };
  const std::string cn = clean(bond.name), cm = clean(bond.mac), crm = clean(bond.rfcommMac), cs = clean(bond.service), hx = bpHexEncode(bond.secret);
  const bool ok = fprintf(f, "name=%s\nmac=%s\n%s%s%sservice=%s\nsecret=%s\n",
                          cn.c_str(), cm.c_str(),
                          crm.empty() ? "" : "rfcomm_mac=", crm.c_str(), crm.empty() ? "" : "\n",
                          cs.c_str(), hx.c_str()) > 0 &&
                  !fflush(f) && !fsync(fileno(f));
  return !fclose(f) && ok && !rename(next.c_str(), path.c_str());
}

// ===== JSON Helpers =====
static Json jObj() { Json j; j.kind = Json::OBJECT; return j; }
static Json jList() { Json j; j.kind = Json::LIST; return j; }
static Json jNum(double v) { Json j; j.kind = Json::NUMBER; j.number = v; return j; }
static Json jBool(bool b) { Json j; j.kind = Json::BOOL; j.number = b ? 1.0 : 0.0; return j; }
static Json jStr(const std::string& s) { Json j; j.kind = Json::TEXT; j.text = s; return j; }
static void jSet(Json& obj, const std::string& k, Json v) { obj.fields.emplace_back(k, std::move(v)); }

// ===== Live Snapshot -> Drive JSON =====
static const float BP_DISTANCES[8] = {5, 10, 15, 20, 30, 45, 60, 80};

static Json buildPts(const Json& arr) {
  Json pts = jList();
  if (arr.kind != Json::LIST) return pts;
  for (size_t i = 0; i < 8 && i < arr.list.size(); i++) {
    if (arr.list[i].kind != Json::NUMBER) continue;
    Json p = jList();
    p.list.push_back(jNum(BP_DISTANCES[i]));
    p.list.push_back(jNum(arr.list[i].number / 100.0));  // cm -> m (+right, matching Drive::hear)
    pts.list.push_back(std::move(p));
  }
  return pts;
}

bool bpLiveSnapshotToDriveJson(const Json& snap, Json& out) {
  if (snap.kind != Json::OBJECT) return false;
  const bool metric = snap["m"].yes(false);
  Json st = jObj();

  double vMph = 0, cruiseMph = 0;
  if (snap["c"].kind == Json::LIST && snap["c"].list.size() >= 3) {
    if (snap["c"].list[1].kind == Json::NUMBER) vMph = std::fabs(snap["c"].list[1].number) / 100.0 * 2.236936292;
    if (snap["c"].list[2].kind == Json::NUMBER) {
      double raw = snap["c"].list[2].number / 10.0;
      cruiseMph = metric ? raw * 0.621371192 : raw;
    }
  }
  jSet(st, "v_mph", jNum(vMph));
  jSet(st, "cluster_mph", jNum(cruiseMph));
  jSet(st, "saved_mph", jNum(cruiseMph));

  bool engaged = false;
  if (snap["s"].kind == Json::LIST && snap["s"].list.size() >= 2)
    engaged = snap["s"].list[1].value(0) >= 1.0f;
  jSet(st, "engaged", jBool(engaged));
  jSet(st, "target_mph", jNum(engaged ? cruiseMph : 0.0));

  Json ctrl = jObj(), feats = jObj(), autospeed = jObj();
  jSet(autospeed, "on", jBool(false));
  jSet(feats, "autospeed", std::move(autospeed));
  jSet(ctrl, "paused", jBool(false));
  jSet(ctrl, "aicbm_enabled", jBool(true));
  jSet(ctrl, "dashcam", jBool(false));
  jSet(ctrl, "features", std::move(feats));
  jSet(st, "control", std::move(ctrl));

  if (snap["l"].kind == Json::LIST && snap["l"].list.size() >= 2 && snap["l"].list[1].kind == Json::NUMBER) {
    Json lead = jObj();
    jSet(lead, "d_m", jNum(snap["l"].list[1].number / 10.0));
    jSet(st, "lead", std::move(lead));
  }

  if (snap["r"].kind == Json::LIST && snap["r"].list.size() >= 4) {
    Json model = jObj();
    jSet(model, "path", buildPts(snap["r"].list[1]));
    Json lanes = jList();
    for (int idx : {2, 3}) {
      if (snap["r"].list[(size_t)idx].kind != Json::LIST) continue;
      Json lane = jObj();
      jSet(lane, "pts", buildPts(snap["r"].list[(size_t)idx]));
      jSet(lane, "p", jNum(0.85));
      lanes.list.push_back(std::move(lane));
    }
    jSet(model, "lanes", std::move(lanes));
    jSet(st, "model", std::move(model));
  }

  if (snap["b"].kind == Json::LIST && snap["b"].list.size() >= 2 && snap["b"].list[1].kind == Json::NUMBER) {
    Json truck = jObj();
    jSet(truck, "hv_soc_pct", jNum(snap["b"].list[1].number));
    jSet(st, "truck", std::move(truck));
  }

  out = jObj();
  jSet(out, "state", std::move(st));
  jSet(out, "age_s", jNum(0.0));
  jSet(out, "stale_s", jNum(2.0));
  jSet(out, "control_ok", jBool(true));
  jSet(out, "native_ble", jBool(true));
  return true;
}

// ===== Settings Translation (BP8 -> Tina Menu JSON) =====
static std::string jsonValueKey(const Json& v) {
  if (v.kind == Json::TEXT) return "s:" + v.text;
  if (v.kind == Json::BOOL) return v.number != 0 ? "b:1" : "b:0";
  if (v.kind == Json::NUMBER) {
    char t[32];
    if (std::fabs(v.number - std::round(v.number)) < 1e-6) snprintf(t, sizeof t, "n:%lld", (long long)std::llround(v.number));
    else snprintf(t, sizeof t, "n:%.6f", v.number);
    return t;
  }
  return "";
}

static bool isAicbmKey(const std::string& key) {
  return key.rfind("Aicbm", 0) == 0 || key.rfind("Acbm", 0) == 0 ||
         key == "IntelligentCruiseButtonManagement" || key == "SmartCruiseControlVision" ||
         key == "SmartCruiseControlMap" || key == "SpeedLimitPolicy";
}

static bool appendBpItem(const Json& raw, const Json* valOverride, const std::string* whyOverride,
                         Json& menuItems, Json& valuesList,
                         std::unordered_map<std::string, BpSettingMeta>& handles,
                         int& outIdx) {
  const std::string& kind = raw["kind"].text;
  if (kind != "toggle" && kind != "choice" && kind != "buttons" && kind != "number") return false;
  const std::string& key = raw["key"].text;
  const int handle = (int)raw["handle"].value(0);
  if (key.empty() || handle <= 0) return false;

  Json item = jObj();
  jSet(item, "key", jStr(key));
  jSet(item, "name", jStr(raw["label"].text.empty() ? key : raw["label"].text));
  jSet(item, "about", jStr(raw["description"].text));
  jSet(item, "unit", jStr(raw["unit"].text));
  jSet(item, "restarts", jBool(raw["restart"].yes(false)));

  BpSettingMeta meta;
  meta.handle = handle;
  meta.key = key;
  meta.kind = kind;
  meta.confirm = raw["confirm"].yes(false);

  const Json& curVal = valOverride ? *valOverride : raw["value"];
  Json valOut;
  if (kind == "toggle") {
    jSet(item, "kind", jStr("toggle"));
    valOut = jBool(curVal.yes(false));
  } else if (kind == "number") {
    jSet(item, "kind", jStr("number"));
    meta.minVal = raw["min"].value(0);
    meta.step = raw["step"].value(1);
    if (!(meta.step > 0)) meta.step = 1;
    jSet(item, "min", jNum(meta.minVal));
    jSet(item, "max", jNum(raw["max"].value(meta.minVal)));
    jSet(item, "step", jNum(meta.step));
    valOut = curVal.kind == Json::NUMBER ? jNum(curVal.number) : jNum(meta.minVal);
  } else {
    jSet(item, "kind", jStr("choice"));
    Json opts = jList();
    int matchIdx = 0;
    const std::string curK = jsonValueKey(curVal);
    for (size_t i = 0; i < raw["options"].list.size(); i++) {
      const Json& o = raw["options"].list[i];
      opts.list.push_back(jStr(o["label"].text));
      meta.optionWire.push_back((int)o["wire"].value((float)i));
      const std::string ok = jsonValueKey(o["value"]);
      meta.optionValueJson.push_back(ok);
      if (!curK.empty() && ok == curK) matchIdx = (int)i;
    }
    if (opts.list.empty()) return false;
    jSet(item, "options", std::move(opts));
    valOut = jNum(matchIdx);
  }

  outIdx = (int)menuItems.list.size();
  menuItems.list.push_back(std::move(item));

  Json vRow = jList();
  vRow.list.push_back(std::move(valOut));
  const std::string why = whyOverride ? *whyOverride : raw["disabledReason"].text;
  vRow.list.push_back(jStr(why));
  valuesList.list.push_back(std::move(vRow));

  handles[key] = std::move(meta);
  return true;
}

bool bpOnroadSettingsToMenuJson(const Json& doc, Json& outMenu, Json& outValues,
                                std::unordered_map<std::string, BpSettingMeta>& outHandles) {
  if (doc.kind != Json::OBJECT || doc["items"].kind != Json::LIST) return false;
  outHandles.clear();
  Json items = jList(), values = jList();
  std::vector<std::string> groupOrder;
  std::unordered_map<std::string, std::vector<int>> byGroup;
  std::vector<int> aicbmIdx;

  for (const Json& raw : doc["items"].list) {
    int idx = -1;
    if (!appendBpItem(raw, nullptr, nullptr, items, values, outHandles, idx)) continue;
    if (isAicbmKey(raw["key"].text)) aicbmIdx.push_back(idx);
    const std::string grp = raw["group"].text.empty() ? "Driving" : raw["group"].text;
    if (!byGroup.count(grp)) groupOrder.push_back(grp);
    byGroup[grp].push_back(idx);
  }

  Json sections = jList();
  if (!aicbmIdx.empty()) {
    Json sec = jObj(), grps = jList(), g = jObj(), arr = jList();
    for (int idx : aicbmIdx) arr.list.push_back(jNum(idx));
    jSet(g, "name", jStr("A-ICBM"));
    jSet(g, "items", std::move(arr));
    grps.list.push_back(std::move(g));
    jSet(sec, "name", jStr("A-ICBM"));
    jSet(sec, "groups", std::move(grps));
    sections.list.push_back(std::move(sec));
  }
  for (const std::string& grp : groupOrder) {
    Json sec = jObj(), grps = jList(), g = jObj(), arr = jList();
    for (int idx : byGroup[grp]) arr.list.push_back(jNum(idx));
    jSet(g, "name", jStr(grp));
    jSet(g, "items", std::move(arr));
    grps.list.push_back(std::move(g));
    jSet(sec, "name", jStr(grp));
    jSet(sec, "groups", std::move(grps));
    sections.list.push_back(std::move(sec));
  }

  const std::string ver = "bp-live-" + std::to_string(items.list.size());
  outMenu = jObj();
  jSet(outMenu, "ver", jStr(ver));
  jSet(outMenu, "items", std::move(items));
  jSet(outMenu, "sections", std::move(sections));

  outValues = jObj();
  jSet(outValues, "ver", jStr(ver));
  jSet(outValues, "values", std::move(values));
  jSet(outValues, "locks", jObj());
  return true;
}

bool bpParkedPanelsToMenuJson(const std::vector<Json>& panels, const Json& valuesDoc,
                              Json& outMenu, Json& outValues,
                              std::unordered_map<std::string, BpSettingMeta>& outHandles) {
  outHandles.clear();
  std::unordered_map<int, const Json*> valByHandle;
  std::unordered_map<int, std::string> whyByHandle;
  if (valuesDoc.kind == Json::OBJECT && valuesDoc["values"].kind == Json::LIST) {
    for (const Json& row : valuesDoc["values"].list) {
      if (row.kind != Json::LIST || row.list.size() < 2) continue;
      const int h = (int)row.list[0].value(0);
      if (h <= 0) continue;
      valByHandle[h] = &row.list[1];
      if (row.list.size() >= 3 && row.list[2].kind == Json::TEXT) whyByHandle[h] = row.list[2].text;
    }
  }

  Json items = jList(), values = jList(), sections = jList();
  std::vector<int> aicbmIdx;

  auto addFromList = [&](const Json& list, Json& targetArr) {
    if (list.kind != Json::LIST) return;
    for (const Json& raw : list.list) {
      const int h = (int)raw["handle"].value(0);
      const Json* vOv = valByHandle.count(h) ? valByHandle[h] : nullptr;
      const std::string* wOv = whyByHandle.count(h) ? &whyByHandle[h] : nullptr;
      int idx = -1;
      if (!appendBpItem(raw, vOv, wOv, items, values, outHandles, idx)) continue;
      if (isAicbmKey(raw["key"].text)) aicbmIdx.push_back(idx);
      targetArr.list.push_back(jNum(idx));
    }
  };

  Json otherSections = jList();
  for (const Json& panel : panels) {
    if (panel.kind != Json::OBJECT || panel["sections"].kind != Json::LIST) continue;
    std::string pName = panel["panelLabel"].text;
    if (pName.empty()) pName = panel["panel"].text;
    if (!pName.empty()) pName[0] = (char)toupper((unsigned char)pName[0]);

    Json grps = jList();
    for (const Json& s : panel["sections"].list) {
      Json arr = jList();
      addFromList(s["items"], arr);
      if (s["subPanels"].kind == Json::LIST) {
        for (const Json& sub : s["subPanels"].list) addFromList(sub["items"], arr);
      }
      if (arr.list.empty()) continue;
      Json g = jObj();
      jSet(g, "name", jStr(s["title"].text.empty() ? pName : s["title"].text));
      jSet(g, "items", std::move(arr));
      grps.list.push_back(std::move(g));
    }
    if (grps.list.empty()) continue;
    Json sec = jObj();
    jSet(sec, "name", jStr(pName));
    jSet(sec, "groups", std::move(grps));
    otherSections.list.push_back(std::move(sec));
  }

  if (!aicbmIdx.empty()) {
    Json sec = jObj(), grps = jList(), g = jObj(), arr = jList();
    for (int idx : aicbmIdx) arr.list.push_back(jNum(idx));
    jSet(g, "name", jStr("A-ICBM"));
    jSet(g, "items", std::move(arr));
    grps.list.push_back(std::move(g));
    jSet(sec, "name", jStr("A-ICBM"));
    jSet(sec, "groups", std::move(grps));
    sections.list.push_back(std::move(sec));
  }
  for (Json& sec : otherSections.list) sections.list.push_back(std::move(sec));

  const std::string ver = "bp-parked-" + std::to_string(items.list.size());
  outMenu = jObj();
  jSet(outMenu, "ver", jStr(ver));
  jSet(outMenu, "items", std::move(items));
  jSet(outMenu, "sections", std::move(sections));

  outValues = jObj();
  jSet(outValues, "ver", jStr(ver));
  jSet(outValues, "values", std::move(values));
  jSet(outValues, "locks", jObj());
  return !outMenu["items"].list.empty();
}

bool bpEncodeSettingWrite(const BpSettingMeta& meta, float value, int32_t& wireOut) {
  if (meta.kind == "toggle") {
    wireOut = value != 0 ? 1 : 0;
    return true;
  }
  if (meta.kind == "number") {
    const float step = meta.step > 0 ? meta.step : 1.0f;
    wireOut = (int32_t)std::llround((value - meta.minVal) / step);
    return wireOut >= 0;
  }
  const int idx = (int)std::llround(value);
  if (idx < 0 || (size_t)idx >= meta.optionWire.size()) return false;
  wireOut = meta.optionWire[(size_t)idx];
  return true;
}
