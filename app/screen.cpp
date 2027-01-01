#include "screen.h"

#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

bool Screen::open(int w, int t) {
  wide = w; tall = t;
  uint32_t conn = 0;
  drmModeModeInfo mode = {};
  for (int tries = 0; !crtc; tries++) {
    if (tries > 6000) return false;
    char path[32];
    snprintf(path, sizeof path, "/dev/dri/card%d", tries % 2);
    fd = ::open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) { usleep(5000); continue; }
    drmModeRes* r = drmIsMaster(fd) ? drmModeGetResources(fd) : nullptr;
    for (int i = 0; r && !crtc && i < r->count_connectors; i++) {
      drmModeConnector* c = drmModeGetConnector(fd, r->connectors[i]);
      if (!c) continue;
      for (int m = 0; c->connection == DRM_MODE_CONNECTED && !crtc && m < c->count_modes; m++) {
        if (c->modes[m].hdisplay != tall || c->modes[m].vdisplay != wide) continue;
        mode = c->modes[m]; conn = c->connector_id;
        for (int e = 0; !crtc && e < c->count_encoders; e++) {
          drmModeEncoder* enc = drmModeGetEncoder(fd, c->encoders[e]);
          for (int k = 0; enc && !crtc && k < r->count_crtcs; k++) if (enc->possible_crtcs & 1u << k) crtc = r->crtcs[k];
          if (enc) drmModeFreeEncoder(enc);
        }
      }
      drmModeFreeConnector(c);
    }
    if (r) drmModeFreeResources(r);
    if (!crtc) { close(fd); fd = -1; usleep(5000); }
  }
  for (Page& p : page) {
    drm_mode_create_dumb c = {};
    c.width = (uint32_t)tall; c.height = (uint32_t)wide; c.bpp = 32;
    drm_mode_map_dumb m = {};
    if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) return false;
    m.handle = c.handle;
    if (drmModeAddFB(fd, c.width, c.height, 24, 32, c.pitch, c.handle, &p.id) || drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m)) return false;
    void* px = mmap(nullptr, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)m.offset);
    if (px == MAP_FAILED) return false;
    p.px = (uint8_t*)px; p.pitch = c.pitch;
    memset(p.px, 0, c.size);
  }
  return !drmModeSetCrtc(fd, crtc, page[0].id, 0, 0, &conn, 1, &mode);
}

static void flipped(int, unsigned, unsigned, unsigned, void* waiting) { *(bool*)waiting = false; }

void Screen::show(const Canvas& c, float light, bool upsideDown, float lift) {
  while (waiting) {  // for the last picture to be up, so that the other page is free
    pollfd f = {fd, POLLIN, 0};
    if (poll(&f, 1, 200) <= 0) break;
    drmEventContext e = {};
    e.version = 2; e.page_flip_handler = flipped;
    drmHandleEvent(fd, &e);
  }
  Page& p = page[back];
  const uint32_t k = (uint32_t)(std::clamp(light, 0.0f, 1.0f) * 256), much = (uint32_t)(std::clamp(lift, 0.0f, 1.0f) * 256);
  for (int x = 0; x < wide; x++) {
    uint32_t* out = (uint32_t*)(p.px + (size_t)(upsideDown ? x : wide - 1 - x) * p.pitch);
    const uint32_t* in = c.px.get() + (size_t)x * tall;
    if (k >= 256 && !much && !upsideDown) { memcpy(out, in, (size_t)tall * 4); continue; }
    uint32_t line[1024];
    for (int y = 0; y < tall; y++) line[y] = ((in[y] & 0xff00ff) * k >> 8 & 0xff00ff) | ((in[y] & 0xff00) * k >> 8 & 0xff00);
    if (much) for (int y = 0; y < tall; y++) line[y] = lifted(line[y], much);
    if (upsideDown) std::reverse(line, line + tall);
    memcpy(out, line, (size_t)tall * 4);
  }
  waiting = true;
  if (drmModePageFlip(fd, crtc, p.id, DRM_MODE_PAGE_FLIP_EVENT, &waiting)) { waiting = false; usleep(16000); return; }
  back ^= 1;
}

Screen::Touch Screen::touch(float& x, float& y) {
  if (finger < 0) {
    for (int i = 0; i < 12; i++) {
      char path[32];
      snprintf(path, sizeof path, "/dev/input/event%d", i);
      const int f = ::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
      input_absinfo ax = {}, ay = {};
      if (f < 0) continue;
      if (!ioctl(f, EVIOCGABS(ABS_MT_POSITION_X), &ax) && !ioctl(f, EVIOCGABS(ABS_MT_POSITION_Y), &ay) && ax.maximum > ax.minimum && ay.maximum > ay.minimum) {
        finger = f; minX = ax.minimum; maxX = ax.maximum; minY = ay.minimum; maxY = ay.maximum;
        // Linux only tells what changes, so start from where the last finger was
        struct { uint32_t code; int32_t v[10]; } last = {ABS_MT_POSITION_X, {}};
        if (ioctl(f, EVIOCGMTSLOTS(sizeof last), &last) >= 0) rawX = last.v[0];
        last.code = ABS_MT_POSITION_Y;
        if (ioctl(f, EVIOCGMTSLOTS(sizeof last), &last) >= 0) rawY = last.v[0];
        break;
      }
      close(f);
    }
    if (finger < 0) return NONE;
  }
  input_event e;
  ssize_t n;
  while ((n = read(finger, &e, sizeof e)) == (ssize_t)sizeof e) {
    if (e.type == EV_ABS && e.code == ABS_MT_POSITION_X) { rawX = e.value; moved = true; }
    else if (e.type == EV_ABS && e.code == ABS_MT_POSITION_Y) { rawY = e.value; moved = true; }
    else if (e.type == EV_KEY && e.code == BTN_TOUCH) pressed = e.value ? 1 : 0;
    else if (e.type == EV_SYN && e.code == SYN_REPORT) {
      x = (wide - 1) * (1 - (float)(rawY - minY) / (maxY - minY));
      y = (tall - 1) * (float)(rawX - minX) / (maxX - minX);
      const Touch t = pressed && !was ? DOWN : !pressed && was ? UP : pressed && moved ? MOVE : NONE;
      was = pressed; moved = false;
      if (t != NONE) return t;
    }
  }
  if (n < 0 && errno == ENODEV) { close(finger); finger = -1; }  // unplugged: look for it again
  return NONE;
}
