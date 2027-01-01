// Just enough JSON to read what the comma sends. Anything missing or of another kind reads as "not known".
#pragma once
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

struct Json {
  enum Kind { NOTHING, BOOL, NUMBER, TEXT, LIST, OBJECT } kind = NOTHING;
  double number = 0;
  std::string text;
  std::vector<Json> list;
  std::vector<std::pair<std::string, Json>> fields;

  const Json& operator[](const char* key) const {
    for (const auto& f : fields) if (f.first == key) return f.second;
    return none();
  }
  const Json& at(size_t i) const { return i < list.size() ? list[i] : none(); }
  size_t size() const { return list.size(); }
  bool known() const { return kind != NOTHING; }
  float value(float otherwise = NAN) const { return kind == NUMBER ? (float)number : otherwise; }
  bool yes(bool otherwise = false) const { return kind == BOOL ? number != 0 : otherwise; }

  static bool parse(const std::string& s, Json& out) {
    const char* p = s.c_str();
    const char* end = p + s.size();
    out = Json();
    if (!read(p, end, out, 0)) return false;
    skip(p, end);
    return p == end;
  }

 private:
  static const Json& none() { static const Json n; return n; }
  static void skip(const char*& p, const char* end) { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
  static bool word(const char*& p, const char* end, const char* w) {
    const char* q = p;
    for (; *w; w++, q++) if (q >= end || *q != *w) return false;
    p = q;
    return true;
  }
  static bool string(const char*& p, const char* end, std::string& out) {
    if (p >= end || *p != '"') return false;
    for (p++; p < end && *p != '"'; p++) {
      if (*p != '\\') { out += *p; continue; }
      if (++p >= end) return false;
      switch (*p) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'u': {
          if (end - p < 5) return false;
          char t[5] = {p[1], p[2], p[3], p[4], 0}, *stop = nullptr;
          const unsigned c = (unsigned)strtoul(t, &stop, 16);
          if (stop != t + 4) return false;
          p += 4;
          if (c >= 0xd800 && c < 0xe000) out += '?';  // half of something rare
          else if (c < 0x80) out += (char)c;
          else if (c < 0x800) { out += (char)(0xc0 | c >> 6); out += (char)(0x80 | (c & 63)); }
          else { out += (char)(0xe0 | c >> 12); out += (char)(0x80 | (c >> 6 & 63)); out += (char)(0x80 | (c & 63)); }
          break;
        }
        default: out += *p;
      }
    }
    if (p >= end) return false;
    p++;
    return true;
  }
  static bool read(const char*& p, const char* end, Json& out, int depth) {
    if (depth > 24) return false;
    skip(p, end);
    if (p >= end) return false;
    if (*p == '{') {
      out.kind = OBJECT; p++; skip(p, end);
      if (p < end && *p == '}') { p++; return true; }
      for (;;) {
        std::pair<std::string, Json> f;
        skip(p, end);
        if (!string(p, end, f.first)) return false;
        skip(p, end);
        if (p >= end || *p++ != ':' || !read(p, end, f.second, depth + 1)) return false;
        out.fields.push_back(std::move(f));
        skip(p, end);
        if (p >= end) return false;
        if (*p == ',') { p++; continue; }
        return *p++ == '}';
      }
    }
    if (*p == '[') {
      out.kind = LIST; p++; skip(p, end);
      if (p < end && *p == ']') { p++; return true; }
      for (;;) {
        Json v;
        if (!read(p, end, v, depth + 1)) return false;
        out.list.push_back(std::move(v));
        skip(p, end);
        if (p >= end) return false;
        if (*p == ',') { p++; continue; }
        return *p++ == ']';
      }
    }
    if (*p == '"') { out.kind = TEXT; return string(p, end, out.text); }
    if (word(p, end, "true")) { out.kind = BOOL; out.number = 1; return true; }
    if (word(p, end, "false")) { out.kind = BOOL; return true; }
    if (word(p, end, "null")) return true;
    if (*p != '-' && (*p < '0' || *p > '9')) return false;
    char* stop = nullptr;
    out.number = strtod(p, &stop);
    if (stop == p || stop > end || !std::isfinite(out.number)) return false;
    out.kind = NUMBER; p = stop;
    return true;
  }
};
