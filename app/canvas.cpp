#include "canvas.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <memory>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#pragma GCC diagnostic pop

static std::vector<uint8_t> readFile(const std::string& path) {
  std::vector<uint8_t> d;
  if (FILE* f = fopen(path.c_str(), "rb")) {
    fseek(f, 0, SEEK_END); d.resize((size_t)ftell(f)); rewind(f);
    if (fread(d.data(), 1, d.size(), f) != d.size()) d.clear();
    fclose(f);
  }
  return d;
}

// ===== pictures =====
static std::map<std::string, Picture> pictures;

static Picture::Level half(const Picture::Level& a) {
  Picture::Level b{a.w / 2, a.h / 2, {}};
  b.px.resize((size_t)b.w * b.h);
  for (int y = 0; y < b.h; y++) for (int x = 0; x < b.w; x++) {
    uint32_t sum[4] = {};
    for (int k = 0; k < 4; k++) {
      const uint32_t p = a.px[(size_t)(y * 2 + k / 2) * a.w + x * 2 + k % 2], alpha = p >> 24;
      sum[3] += alpha;
      for (int c = 0; c < 3; c++) sum[c] += (p >> (8 * c) & 255) * alpha;
    }
    uint32_t p = sum[3] / 4 << 24;
    for (int c = 0; c < 3 && sum[3]; c++) p |= sum[c] / sum[3] << (8 * c);
    b.px[(size_t)y * b.w + x] = p;
  }
  return b;
}

bool loadPictures(const std::string& path) {
  const std::vector<uint8_t> d = readFile(path);
  if (d.size() < 8 || memcmp(d.data(), "TINA", 4)) return false;
  int32_t n; memcpy(&n, &d[4], 4);
  size_t at = 8;
  for (int i = 0; i < n; i++) {
    char name[17] = {}; int32_t w, h;
    if (at + 24 > d.size()) return false;
    memcpy(name, &d[at], 16); memcpy(&w, &d[at + 16], 4); memcpy(&h, &d[at + 20], 4); at += 24;
    if (w < 1 || h < 1 || w > 4096 || h > 4096 || at + (size_t)w * h * 4 > d.size()) return false;
    Picture& p = pictures[name];
    p.level = {{w, h, std::vector<uint32_t>((size_t)w * h)}};
    memcpy(p.level[0].px.data(), &d[at], (size_t)w * h * 4); at += (size_t)w * h * 4;
    while (p.level.back().w > 3 && p.level.back().h > 3) p.level.push_back(half(p.level.back()));
  }
  return true;
}

const Picture& picture(const char* name) {
  const auto p = pictures.find(name);
  if (p == pictures.end()) { fprintf(stderr, "no picture called %s\n", name); abort(); }
  return p->second;
}

// ===== lettering =====
struct Glyph { int w, h, ox, oy; float step; std::vector<uint8_t> a; };
struct Face { std::vector<uint8_t> file; stbtt_fontinfo info; std::map<std::pair<int, int>, std::unique_ptr<Glyph>> made; };
static Face faces[2];

bool loadFonts(const std::string& folder) {
  for (int i = 0; i < 2; i++) {
    faces[i].file = readFile(folder + (i ? "/bold.ttf" : "/regular.ttf"));
    if (faces[i].file.empty() || !stbtt_InitFont(&faces[i].info, faces[i].file.data(), 0)) return false;
  }
  return true;
}

static int letter(const char*& s) {  // UTF-8
  const uint8_t a = (uint8_t)*s++;
  const int more = a < 0xc0 ? 0 : a < 0xe0 ? 1 : a < 0xf0 ? 2 : 3;
  int c = more == 0 ? a : a & (0x3f >> more);
  for (int i = 0; i < more && *s; i++) c = c << 6 | (*s++ & 0x3f);
  return c;
}
static const Glyph& glyph(Face& f, int c, float size) {
  std::unique_ptr<Glyph>& g = f.made[{c, (int)lroundf(size * 4)}];
  if (!g) {
    g = std::make_unique<Glyph>();
    const float k = stbtt_ScaleForMappingEmToPixels(&f.info, size);
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&f.info, c, &adv, &lsb);
    uint8_t* b = stbtt_GetCodepointBitmap(&f.info, k, k, c, &g->w, &g->h, &g->ox, &g->oy);
    if (b) { g->a.assign(b, b + (size_t)g->w * g->h); stbtt_FreeBitmap(b, nullptr); } else g->w = g->h = 0;
    g->step = adv * k;
  }
  return *g;
}

float Canvas::width(const char* s, float size, bool bold) {
  Face& f = faces[bold];
  const float k = stbtt_ScaleForMappingEmToPixels(&f.info, size);
  float x = 0;
  for (int c = *s ? letter(s) : 0; c;) {
    const int next = *s ? letter(s) : 0;
    x += glyph(f, c, size).step + (next ? stbtt_GetCodepointKernAdvance(&f.info, c, next) * k : 0);
    c = next;
  }
  return x;
}

void Canvas::text(float x, float y, const char* s, float size, Rgb col, bool bold, Align a, float alpha) {
  Face& f = faces[bold];
  if (a != LEFT) x -= width(s, size, bold) * (a == MIDDLE ? 0.5f : 1);
  const float k = stbtt_ScaleForMappingEmToPixels(&f.info, size);
  int up, down, gap;
  stbtt_GetFontVMetrics(&f.info, &up, &down, &gap);
  const int base = (int)lroundf(y + (up + down) * k / 2);
  const uint32_t c = pack(col);
  for (int ch = *s ? letter(s) : 0; ch;) {
    const Glyph& g = glyph(f, ch, size);
    const int gx = (int)lroundf(x) + g.ox, gy = base + g.oy;
    for (int i = std::max(0, x0 - gx); i < g.w && gx + i < x1; i++) {
      uint32_t* col_ = column(gx + i);
      for (int j = std::max(0, -gy); j < g.h && gy + j < h; j++)
        if (const int v = g.a[(size_t)j * g.w + i]) col_[gy + j] = over(col_[gy + j], c, (uint32_t)((v + (v >> 7)) * alpha));
    }
    const int next = *s ? letter(s) : 0;
    x += g.step + (next ? stbtt_GetCodepointKernAdvance(&f.info, ch, next) * k : 0);
    ch = next;
  }
}

// ===== shapes =====
void Canvas::fill(int ax, int bx, Rgb c) {
  ax = std::max(ax, x0); bx = std::min(bx, x1);
  if (ax < bx) std::fill(column(ax), column(ax) + (size_t)(bx - ax) * h, pack(c));
}

void Canvas::box(float x, float y, float bw, float bh, float r, Rgb c, float alpha, float line, Rgb edge, char corner) {
  const uint32_t in = pack(c), out = pack(edge);
  const float mx = x + bw / 2, my = y + bh / 2;
  for (int i = std::max(x0, (int)floorf(x)); i < std::min(x1, (int)ceilf(x + bw)); i++) {
    uint32_t* p = column(i);
    for (int j = std::max(0, (int)floorf(y)); j < std::min(h, (int)ceilf(y + bh)); j++) {
      const float px_ = i + 0.5f, py = j + 0.5f;
      const float rr = corner && px_ < mx && (corner == 't' ? py < my : py > my) ? 34 : r;
      const float qx = fabsf(px_ - mx) - bw / 2 + rr, qy = fabsf(py - my) - bh / 2 + rr;
      const float d = (qx > 0 && qy > 0 ? sqrtf(qx * qx + qy * qy) : std::max(qx, qy)) - rr;  // below 0: inside
      if (d >= 0.5f) continue;
      const float a = std::min(1.0f, 0.5f - d) * alpha;
      uint32_t v = in;
      if (line > 0) v = over(in, out, (uint32_t)(std::clamp(d + line + 0.5f, 0.0f, 1.0f) * 256));
      p[j] = over(p[j], v, (uint32_t)(a * 256));
    }
  }
}

void Canvas::dot(float x, float y, float r, Rgb c, float alpha) { box(x - r, y - r, r * 2, r * 2, r, c, alpha); }

void Canvas::glow(float x, float y, float r, Rgb c, float k) {
  for (int i = std::max(x0, (int)(x - r)); i < std::min(x1, (int)(x + r) + 1); i++) {
    uint32_t* p = column(i);
    for (int j = std::max(0, (int)(y - r)); j < std::min(h, (int)(y + r) + 1); j++) {
      const float d = 1 - ((i - x) * (i - x) + (j - y) * (j - y)) / (r * r);
      if (d > 0) p[j] = plus(p[j], c, d * d * d * k);
    }
  }
}

void Canvas::quad(const float (&p)[4][2], Rgb c, float alpha) {
  float lx = 1e9f, hx = -1e9f, ly = 1e9f, hy = -1e9f, turn = 0;
  for (int i = 0; i < 4; i++) {
    const float* a = p[i]; const float* b = p[(i + 1) % 4];
    lx = std::min(lx, a[0]); hx = std::max(hx, a[0]); ly = std::min(ly, a[1]); hy = std::max(hy, a[1]);
    turn += a[0] * b[1] - b[0] * a[1];
  }
  const uint32_t v = pack(c), al = (uint32_t)(std::clamp(alpha, 0.0f, 1.0f) * 256);
  for (int i = std::max(x0, (int)floorf(lx)); i <= std::min(x1 - 1, (int)ceilf(hx)); i++) {
    uint32_t* q = column(i);
    for (int j = std::max(0, (int)floorf(ly)); j <= std::min(h - 1, (int)ceilf(hy)); j++) {
      float in = 1;
      for (int k = 0; k < 4 && in > 0; k++) {
        const float* a = p[k]; const float* b = p[(k + 1) % 4];
        const float ex = b[0] - a[0], ey = b[1] - a[1], n = sqrtf(ex * ex + ey * ey);
        if (n < 1e-3f) continue;
        const float d = (ex * (j + 0.5f - a[1]) - ey * (i + 0.5f - a[0])) / n * (turn > 0 ? 1 : -1);
        in = std::min(in, d + 0.5f);
      }
      if (in > 0) q[j] = over(q[j], v, (uint32_t)(std::min(in, 1.0f) * al));
    }
  }
}

// Adds up how much of each pixel lies below every edge: going down a column, that says how much is inside.
void Canvas::shape(const std::array<float, 2>* p, int n, Rgb c, float alpha) {
  thread_local std::vector<float> sum;
  thread_local std::vector<std::array<int, 2>> rows;  // of each column: where something is
  const int tall = h + 2;
  if (sum.size() < (size_t)w * tall) { sum.assign((size_t)w * tall, 0); rows.assign((size_t)w, {tall, 0}); }
  int left = x1, right = x0;
  for (int i = 0; i < n; i++) {
    float ax = p[i][0], ay = p[i][1], bx = p[(i + 1) % n][0], by = p[(i + 1) % n][1], way = 1;
    if (ax > bx) { std::swap(ax, bx); std::swap(ay, by); way = -1; }
    if (bx <= x0 || ax >= x1 || bx - ax < 1e-6f) continue;
    const float slope = (by - ay) / (bx - ax), from = std::max(ax, (float)x0), to = std::min(bx, (float)x1);
    left = std::min(left, (int)from); right = std::max(right, std::min(x1, (int)ceilf(to)));
    for (int x = (int)from; x < to; x++) {
      const float xa = std::max(from, (float)x), xb = std::min(to, x + 1.0f), d = way * (xb - xa);
      float ya = std::clamp(ay + (xa - ax) * slope, 0.0f, (float)h), yb = std::clamp(ay + (xb - ax) * slope, 0.0f, (float)h);
      if (ya > yb) std::swap(ya, yb);
      float* q = &sum[(size_t)x * tall];
      const int a = (int)ya, b = (int)ceilf(yb);
      rows[x][0] = std::min(rows[x][0], a);
      if (b <= a + 1) {
        const float m = (ya + yb) / 2 - a;
        q[a] += d * (1 - m); q[a + 1] += d * m;
        rows[x][1] = std::max(rows[x][1], a + 2);
      } else {  // it crosses several pixels of this column
        const float s = 1 / (yb - ya), in = ya - a, out = yb - b + 1, first = 0.5f * s * (1 - in) * (1 - in), last = 0.5f * s * out * out;
        q[a] += d * first;
        if (b == a + 2) q[a + 1] += d * (1 - first - last);
        else {
          const float second = s * (1.5f - in);
          q[a + 1] += d * (second - first);
          for (int y = a + 2; y < b - 1; y++) q[y] += d * s;
          q[b - 1] += d * (1 - (second + (b - a - 3) * s) - last);
        }
        q[b] += d * last;
        rows[x][1] = std::max(rows[x][1], b + 1);
      }
    }
  }
  const uint32_t v = pack(c);
  const float full = std::clamp(alpha, 0.0f, 1.0f) * 256;
  for (int x = left; x < right; x++) {
    float in = 0, *q = &sum[(size_t)x * tall];
    uint32_t* const out = column(x);
    for (int y = rows[x][0]; y < rows[x][1]; y++) {
      in += q[y]; q[y] = 0;
      if (y >= h) continue;
      const uint32_t k = (uint32_t)(std::min(fabsf(in), 1.0f) * full + 0.5f);
      if (k >= 256) out[y] = v; else if (k) out[y] = over(out[y], v, k);
    }
    rows[x] = {tall, 0};
  }
}

void Canvas::line(float ax, float ay, float bx, float by, float w, Rgb c, float alpha) {
  const float dx = bx - ax, dy = by - ay, n = sqrtf(dx * dx + dy * dy);
  if (n < 0.01f) return;
  const float ux = -dy / n * w / 2, uy = dx / n * w / 2, ex = dx / n * 0.6f, ey = dy / n * 0.6f;  // a touch longer, so that they join
  const float q[4][2] = {{ax + ux - ex, ay + uy - ey}, {bx + ux + ex, by + uy + ey}, {bx - ux + ex, by - uy + ey}, {ax - ux - ex, ay - uy - ey}};
  quad(q, c, alpha);
}

void Canvas::sprite(const Picture& pic, float x, float y, float sw, float sh, const float (&times)[3], Rgb far, float haze, float alpha) {
  if (sw < 1 || sh < 1) return;
  size_t l = 0;
  while (l + 1 < pic.level.size() && pic.level[l].w > sw * 1.6f) l++;
  const Picture::Level& s = pic.level[l];
  const float ux = s.w / sw, uy = s.h / sh;
  int mul[3], add[3];
  const int f[3] = {far.b, far.g, far.r};
  for (int c = 0; c < 3; c++) { mul[c] = (int)(times[2 - c] * (1 - haze) * 256); add[c] = (int)(f[c] * haze); }
  const int al = (int)(alpha * 256);
  for (int i = std::max(x0, (int)ceilf(x - 0.5f)); i < std::min(x1, (int)ceilf(x + sw - 0.5f)); i++) {
    const float u = std::clamp((i + 0.5f - x) * ux - 0.5f, 0.0f, s.w - 1.001f);
    const int iu = (int)u, fu = (int)((u - iu) * 256), iu1 = std::min(iu + 1, s.w - 1);
    uint32_t* p = column(i);
    for (int j = std::max(0, (int)ceilf(y - 0.5f)); j < std::min(h, (int)ceilf(y + sh - 0.5f)); j++) {
      const float v = std::clamp((j + 0.5f - y) * uy - 0.5f, 0.0f, s.h - 1.001f);
      const int iv = (int)v, fv = (int)((v - iv) * 256), iv1 = std::min(iv + 1, s.h - 1);
      const uint32_t t[4] = {s.px[(size_t)iv * s.w + iu], s.px[(size_t)iv * s.w + iu1], s.px[(size_t)iv1 * s.w + iu], s.px[(size_t)iv1 * s.w + iu1]};
      const int k[4] = {(256 - fu) * (256 - fv) >> 8, fu * (256 - fv) >> 8, (256 - fu) * fv >> 8, fu * fv >> 8};
      int a = 0, c[3] = {};
      for (int q = 0; q < 4; q++) {
        const int w_ = (int)(t[q] >> 24) * k[q];
        a += w_;
        for (int ch = 0; ch < 3; ch++) c[ch] += (int)(t[q] >> (8 * ch) & 255) * (w_ >> 6);
      }
      if (a < 256) continue;
      uint32_t out = 0;
      for (int ch = 0; ch < 3; ch++) out |= (uint32_t)std::min(255, (c[ch] / std::max(1, a >> 6) * mul[ch] >> 8) + add[ch]) << (8 * ch);
      p[j] = over(p[j], out, (uint32_t)((a >> 8) * al / 255 > 256 ? 256 : (a >> 8) * al / 255));
    }
  }
}
