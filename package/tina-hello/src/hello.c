/* The first picture on the screen: who we are, how long it took, and where
 * to find us on the network. The two keys pick the Wi-Fi mode. */
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/input.h>
#include <math.h>
#include <net/if.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include <stb_truetype.h>
#pragma GCC diagnostic pop

#define FONT "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"
#define BG 0x0b0f14
#define GREEN 0x4be08a
#define GREY 0x8a97a6
#define WHITE 0xf4f7fa
#define MAXTOUCH 8

static uint32_t *fb;
static int pitch, realW, realH, W, H, turned;
static stbtt_fontinfo font;

static double uptime(void) {
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

/* A strip that calls itself tall and thin is drawn sideways. */
static void blend(int x, int y, uint32_t c, int a) {
    if (x < 0 || y < 0 || x >= W || y >= H) return;
    int rx = turned ? y : x, ry = turned ? realH - 1 - x : y;
    uint32_t *p = fb + ry * pitch + rx, o = *p, out = 0;
    for (int s = 0; s < 24; s += 8) {
        int from = o >> s & 255, to = c >> s & 255;
        out |= (uint32_t)(from + (to - from) * a / 255) << s;
    }
    *p = out;
}

static void rect(int x, int y, int w, int h, uint32_t c) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) blend(i, j, c, 255);
}

static void dot(int cx, int cy, int r, uint32_t c) {
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++) {
            float d = r - sqrtf(x * x + y * y);
            if (d > 0) blend(cx + x, cy + y, c, d >= 1 ? 255 : (int)(d * 255));
        }
}

static int text(int x, int base, float size, uint32_t c, const char *s) {
    float k = stbtt_ScaleForPixelHeight(&font, size), at = x;
    for (; *s; s++) {
        int adv, lsb, w, h, ox, oy;
        stbtt_GetCodepointHMetrics(&font, *s, &adv, &lsb);
        unsigned char *b = stbtt_GetCodepointBitmap(&font, k, k, *s, &w, &h, &ox, &oy);
        for (int j = 0; b && j < h; j++)
            for (int i = 0; i < w; i++)
                if (b[j * w + i]) blend((int)at + ox + i, base + oy + j, c, b[j * w + i]);
        stbtt_FreeBitmap(b, NULL);
        at += adv * k + stbtt_GetCodepointKernAdvance(&font, *s, s[1]) * k;
    }
    return (int)at;
}

static int loadFont(void) {
    FILE *f = fopen(FONT, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    unsigned char *d = malloc(n);
    int ok = d && fread(d, 1, n, f) == (size_t)n && stbtt_InitFont(&font, d, 0);
    fclose(f);
    return ok ? 0 : -1;
}

/* Finds a connected screen and points it at a plain picture in memory. */
static int openScreen(void) {
    for (int n = 0; n < 4; n++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/dri/card%d", n);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        if (!drmIsMaster(fd)) { close(fd); continue; } /* the real app has the screen */
        drmModeRes *res = drmModeGetResources(fd);
        for (int i = 0; res && i < res->count_connectors; i++) {
            drmModeConnector *c = drmModeGetConnector(fd, res->connectors[i]);
            if (!c || c->connection != DRM_MODE_CONNECTED || !c->count_modes) {
                if (c) drmModeFreeConnector(c);
                continue;
            }
            drmModeModeInfo mode = c->modes[0];
            for (int m = 0; m < c->count_modes; m++)
                if (c->modes[m].type & DRM_MODE_TYPE_PREFERRED) { mode = c->modes[m]; break; }
            uint32_t crtc = 0;
            for (int e = 0; !crtc && e < c->count_encoders; e++) {
                drmModeEncoder *enc = drmModeGetEncoder(fd, c->encoders[e]);
                for (int k = 0; enc && !crtc && k < res->count_crtcs; k++)
                    if (enc->possible_crtcs & (1u << k)) crtc = res->crtcs[k];
                if (enc) drmModeFreeEncoder(enc);
            }
            struct drm_mode_create_dumb cd = {.width = mode.hdisplay, .height = mode.vdisplay, .bpp = 32};
            struct drm_mode_map_dumb md = {0};
            uint32_t id, conn = c->connector_id;
            drmModeFreeConnector(c);
            if (!crtc || drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) continue;
            md.handle = cd.handle;
            if (drmModeAddFB(fd, cd.width, cd.height, 24, 32, cd.pitch, cd.handle, &id) ||
                drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) continue;
            fb = mmap(0, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
            if (fb == MAP_FAILED) continue;
            pitch = cd.pitch / 4, realW = cd.width, realH = cd.height;
            turned = realH > realW;
            W = turned ? realH : realW, H = turned ? realW : realH;
            rect(0, 0, W, H, BG);
            if (drmModeSetCrtc(fd, crtc, id, 0, 0, &conn, 1, &mode)) continue;
            drmModeFreeResources(res);
            return fd;
        }
        if (res) drmModeFreeResources(res);
        close(fd);
    }
    return -1;
}

static void addresses(char *out, size_t n) {
    struct ifaddrs *all, *a;
    out[0] = 0;
    if (getifaddrs(&all)) return;
    for (a = all; a; a = a->ifa_next) {
        char ip[INET_ADDRSTRLEN];
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || a->ifa_flags & IFF_LOOPBACK) continue;
        inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, ip, sizeof ip);
        size_t used = strlen(out);
        snprintf(out + used, n - used, "%s%s %s", used ? "   " : "", a->ifa_name[0] == 'w' ? "Wi-Fi" : "Cable", ip);
    }
    freeifaddrs(all);
}

static struct { int fd, down, x, y, x0, x1, y0, y1; } pads[MAXTOUCH];
static int padCount;

static void findTouch(void) {
    DIR *d = opendir("/dev/input");
    struct dirent *e;
    while (d && (e = readdir(d)) && padCount < MAXTOUCH) {
        char path[300];
        struct input_absinfo ax, ay;
        if (strncmp(e->d_name, "event", 5)) continue;
        snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) || ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) ||
            ax.maximum <= ax.minimum || ay.maximum <= ay.minimum) { close(fd); continue; }
        pads[padCount].fd = fd;
        pads[padCount].x0 = ax.minimum, pads[padCount].x1 = ax.maximum;
        pads[padCount].y0 = ay.minimum, pads[padCount].y1 = ay.maximum;
        padCount++;
    }
    if (d) closedir(d);
}

/* Where a new finger lands, in picture coordinates. */
static int readTouch(int p, int *x, int *y) {
    struct input_event ev[32];
    ssize_t n;
    int hit = 0;
    while ((n = read(pads[p].fd, ev, sizeof ev)) > 0)
        for (size_t i = 0; i < n / sizeof *ev; i++) {
            if (ev[i].type == EV_ABS && ev[i].code == ABS_MT_POSITION_X) pads[p].x = ev[i].value;
            else if (ev[i].type == EV_ABS && ev[i].code == ABS_MT_POSITION_Y) pads[p].y = ev[i].value;
            else if (ev[i].type == EV_KEY && ev[i].code == BTN_TOUCH) pads[p].down = ev[i].value;
            else if (ev[i].type == EV_SYN && ev[i].code == SYN_REPORT && pads[p].down) {
                int rx = (float)(pads[p].x - pads[p].x0) / (pads[p].x1 - pads[p].x0) * (realW - 1);
                int ry = (float)(pads[p].y - pads[p].y0) / (pads[p].y1 - pads[p].y0) * (realH - 1);
                *x = turned ? realH - 1 - ry : rx, *y = turned ? rx : ry;
                pads[p].down = 0, hit = 1;
            }
        }
    if (n < 0 && errno != EAGAIN) { close(pads[p].fd); pads[p] = pads[--padCount]; }
    return hit;
}

static const struct { const char *name, *why, *mode; } keys[2] = {
    {"Hotspot", "for the comma", "hotspot"}, {"Home", "for updates", "home"}};
static int keyX, keyY, keyW, keyH, keyGap;

static void drawKeys(const char *mode) {
    for (int i = 0; i < 2; i++) {
        int x = keyX + i * (keyW + keyGap), on = !strcmp(mode, keys[i].mode);
        float s = keyH * .24f;
        rect(x, keyY, keyW, keyH, on ? GREEN : 0x2e3c50);
        text(x + keyH * .12f, keyY + keyH * .48f, s, on ? 0 : WHITE, keys[i].name);
        text(x + keyH * .12f, keyY + keyH * .74f, s * .6f, on ? 0 : GREY, keys[i].why);
    }
}

static void setMode(const char *mode) {
    pid_t p = fork();
    if (p) return;
    setsid();
    execl("/usr/sbin/tina-wifi", "tina-wifi", mode, NULL);
    _exit(1);
}

/* "<mode> <what's happening>", as tina-wifi leaves it. */
static void wifiStatus(char *mode, size_t mn, char *what, size_t wn) {
    char line[128] = "";
    FILE *f = fopen("/run/wifi-status", "r");
    if (f) { if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); }
    line[strcspn(line, "\n")] = 0;
    char *gap = strchr(line, ' ');
    if (gap) *gap = 0;
    snprintf(mode, mn, "%.15s", line);
    snprintf(what, wn, "%s", gap ? gap + 1 : "Starting");
}

int main(void) {
    char was[400] = "", now[256], line[400], mode[16] = "", shown[16] = "-", what[96];
    int drm;
    while ((drm = openScreen()) < 0) usleep(20000);
    if (loadFont()) { fprintf(stderr, "no font at %s\n", FONT); return 1; }
    int s = H < 400 ? H : 400, x = s / 8, top = (H - s) / 2;
    keyGap = s / 25, keyW = s * 88 / 100, keyH = s * 58 / 100;
    keyX = W - 2 * keyW - keyGap - s / 8, keyY = top + s * 8 / 100;
    dot(x + s / 10, top + s * 25 / 100, s / 10, GREEN);
    text(x + s * 3 / 10, top + s * 32 / 100, s * .24f, WHITE, "Tiny Tina is up");
    double t = uptime();
    snprintf(line, sizeof line, "Linux to picture in %.1f seconds", t);
    text(x, top + s * 55 / 100, s * .11f, GREY, line);
    drawKeys("");
    drmModeDirtyFB(drm, 0, NULL, 0);
    FILE *f = fopen("/run/tina-first-picture", "w");
    if (f) { fprintf(f, "%.2f\n", t); fclose(f); }
    double busy = 0;
    for (double looked = -9;;) {
        struct pollfd pf[MAXTOUCH];
        if (uptime() - looked > .5) {
            looked = uptime();
            while (waitpid(-1, NULL, WNOHANG) > 0) {}
            if (!padCount) findTouch();
            wifiStatus(mode, sizeof mode, what, sizeof what);
            if (strcmp(mode, shown) && looked > busy) { drawKeys(mode); strcpy(shown, mode); }
            addresses(now, sizeof now);
            snprintf(line, sizeof line, "%s: %s   %s", !strcmp(mode, "home") ? "Home" : !strcmp(mode, "hotspot") ? "Hotspot" : "Wi-Fi", what, now);
            if (strcmp(was, line)) {
                rect(0, top + s * 72 / 100, W, s * 22 / 100, BG);
                text(x, top + s * 86 / 100, s * .1f, GREEN, line);
                strcpy(was, line);
            }
        }
        int n = padCount;
        for (int i = 0; i < n; i++) pf[i] = (struct pollfd){.fd = pads[i].fd, .events = POLLIN};
        poll(pf, n, 250);
        for (int i = n - 1; i >= 0; i--) {
            int tx, ty;
            if (!pf[i].revents || !readTouch(i, &tx, &ty) || uptime() < busy) continue;
            for (int k = 0; k < 2; k++) {
                int kx = keyX + k * (keyW + keyGap);
                if (tx < kx || tx >= kx + keyW || ty < keyY || ty >= keyY + keyH || !strcmp(mode, keys[k].mode)) continue;
                drawKeys(keys[k].mode), strcpy(shown, keys[k].mode);
                setMode(keys[k].mode);
                busy = uptime() + 3; /* one switch at a time */
            }
        }
    }
}
