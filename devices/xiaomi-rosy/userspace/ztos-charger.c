// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
#include <linux/input.h>

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL;
}

static int read_int(const char *path, int fallback) {
    FILE *f = fopen(path, "r");
    if (!f) return fallback;
    int v = fallback;
    if (fscanf(f, "%d", &v) != 1) v = fallback;
    fclose(f);
    return v;
}

static void write_str(const char *path, const char *val) {
    int fd = open(path, O_WRONLY);
    if (fd >= 0) {
        (void)!write(fd, val, strlen(val));
        close(fd);
    }
}

static void set_backlight(int val) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", val);
    write_str("/sys/class/backlight/backlight/brightness", buf);
}

static const uint8_t *glyph(char c) {
    static const uint8_t sp[7]  = {0,0,0,0,0,0,0};
    static const uint8_t pct[7] = {0x18,0x19,0x02,0x04,0x08,0x13,0x03};
    static const uint8_t d[10][7] = {
        {0x0e,0x11,0x13,0x15,0x19,0x11,0x0e},
        {0x04,0x0c,0x04,0x04,0x04,0x04,0x0e},
        {0x0e,0x11,0x01,0x02,0x04,0x08,0x1f},
        {0x1f,0x02,0x04,0x02,0x01,0x11,0x0e},
        {0x02,0x06,0x0a,0x12,0x1f,0x02,0x02},
        {0x1f,0x10,0x1e,0x01,0x01,0x11,0x0e},
        {0x06,0x08,0x10,0x1e,0x11,0x11,0x0e},
        {0x1f,0x01,0x02,0x04,0x08,0x08,0x08},
        {0x0e,0x11,0x11,0x0e,0x11,0x11,0x0e},
        {0x0e,0x11,0x11,0x0f,0x01,0x02,0x0c},
    };
    if (c >= '0' && c <= '9') return d[c - '0'];
    if (c == '%') return pct;
    return sp;
}

static void fill_rect(uint32_t *fb, int stride, int W, int H, int x, int y, int w, int h, uint32_t col) {
    for (int j = y; j < y + h; j++) {
        if (j < 0 || j >= H) continue;
        uint32_t *row = fb + j * (stride / 4);
        for (int i = x; i < x + w; i++) {
            if (i >= 0 && i < W) row[i] = col;
        }
    }
}

static void draw_str(uint32_t *fb, int stride, int W, int H, int x, int y, int scale, const char *s, uint32_t col) {
    for (; *s; s++, x += 6 * scale) {
        const uint8_t *g = glyph(*s);
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++)
                if (g[r] & (1 << (4 - c)))
                    fill_rect(fb, stride, W, H, x + c * scale, y + r * scale, scale, scale, col);
    }
}

static void draw_battery(uint32_t *fb, int stride, int W, int H, int cap) {
    if (cap < 0) cap = 0;
    if (cap > 100) cap = 100;
    memset(fb, 0, (size_t)stride * H);
    int bw = 200, bh = 340;
    int bx = (W - bw) / 2, by = (H - bh) / 2 - 40;
    uint32_t white = 0xFFFFFFFF;
    uint32_t fill = cap < 15 ? 0xFFE51400 : 0xFF10A840;

    fill_rect(fb, stride, W, H, bx + (bw - 76) / 2, by - 22, 76, 22, white);
    fill_rect(fb, stride, W, H, bx, by, bw, 10, white);
    fill_rect(fb, stride, W, H, bx, by + bh - 10, bw, 10, white);
    fill_rect(fb, stride, W, H, bx, by, 10, bh, white);
    fill_rect(fb, stride, W, H, bx + bw - 10, by, 10, bh, white);

    int pad = 18;
    int max_h = bh - 2 * pad;
    int fh = (max_h * cap) / 100;
    if (fh > 0)
        fill_rect(fb, stride, W, H, bx + pad, by + bh - pad - fh, bw - 2 * pad, fh, fill);

    char txt[16];
    snprintf(txt, sizeof(txt), "%d%%", cap);
    int scale = 9;
    int tw = (int)strlen(txt) * 6 * scale - scale;
    draw_str(fb, stride, W, H, (W - tw) / 2, by + bh + 50, scale, txt, white);
}

static int open_power_key_fds(int *fds, int max_fds) {
    int count = 0;
    DIR *d = opendir("/dev/input");
    if (!d) return 0;
    struct dirent *de;
    while ((de = readdir(d)) && count < max_fds) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[300];
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        uint8_t keys[(KEY_MAX + 7) / 8] = {0};
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 &&
            (keys[KEY_POWER / 8] & (1 << (KEY_POWER % 8)))) {
            fds[count++] = fd;
        } else {
            close(fd);
        }
    }
    closedir(d);
    return count;
}

int main(void) {
    for (int c = 0; c < 8; c++) {
        char p[96];
        snprintf(p, sizeof(p), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", c);
        write_str(p, "powersave");
    }

    int fb_fd = open("/dev/fb0", O_RDWR);
    uint32_t *fb = NULL;
    int W = 720, H = 1440, stride = 720 * 4;
    if (fb_fd >= 0) {
        struct fb_var_screeninfo vinfo;
        struct fb_fix_screeninfo finfo;
        if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo) == 0 &&
            ioctl(fb_fd, FBIOGET_FSCREENINFO, &finfo) == 0) {
            W = (int)vinfo.xres;
            H = (int)vinfo.yres;
            stride = (int)finfo.line_length;
        }
        fb = mmap(NULL, (size_t)stride * H, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
        if (fb == MAP_FAILED) fb = NULL;
    }

    int key_fds[8];
    int n_keys = open_power_key_fds(key_fds, 8);

    uint64_t screen_until = now_ms() + 5000;
    uint64_t power_down_at = 0;
    int last_cap = -1;
    int unplug_count = 0;
    bool screen_on = true;

    set_backlight(2048);

    while (1) {
        uint64_t now = now_ms();
        int cap = read_int("/sys/class/power_supply/qcom-battery/capacity", 0);
        int online = read_int("/sys/class/power_supply/qcom-smbchg-usb/online", 1);

        if (online == 0) {
            unplug_count++;
            if (unplug_count >= 3) {
                set_backlight(0);
                (void)!system("systemctl poweroff");
                break;
            }
        } else {
            unplug_count = 0;
        }

        struct input_event ev;
        for (int i = 0; i < n_keys; i++) {
            while (read(key_fds[i], &ev, sizeof(ev)) == sizeof(ev)) {
                if (ev.type == EV_KEY && ev.code == KEY_POWER) {
                    if (ev.value == 1) {
                        power_down_at = now;
                        screen_until = now + 5000;
                        if (!screen_on) {
                            screen_on = true;
                            last_cap = -1;
                            set_backlight(2048);
                        }
                    } else if (ev.value == 0) {
                        power_down_at = 0;
                    }
                }
            }
        }

        if (power_down_at && now - power_down_at >= 2500) {
            set_backlight(2048);
            (void)!system("systemctl reboot");
            break;
        }

        if (screen_on && now >= screen_until) {
            screen_on = false;
            set_backlight(0);
        }

        if (screen_on && fb && cap != last_cap) {
            draw_battery(fb, stride, W, H, cap);
            last_cap = cap;
        }

        usleep(200000);
    }

    if (fb) munmap(fb, (size_t)stride * H);
    if (fb_fd >= 0) close(fb_fd);
    for (int i = 0; i < n_keys; i++) close(key_fds[i]);
    return 0;
}
