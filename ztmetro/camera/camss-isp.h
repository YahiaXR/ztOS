// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <fcntl.h>
#include <jpeglib.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <linux/videodev2.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define CAMSS_MAX_FRAMES 4
#define CAMSS_ISP_THREADS 4
#define CAMSS_BLACK_LVL 64.0f
#define CAMSS_WHITE_MAX 959.0f /* 1023 - 64 */
#define CAMSS_VCM_BUS "/dev/i2c-4"
#define CAMSS_VCM_ADDR 0x0c

typedef struct {
    uint8_t *raw[CAMSS_MAX_FRAMES];
    size_t frame_bytes;
    size_t stride;
    int w, h;
    uint32_t pixfmt;
    int nframes;
    bool is_hdr;
    bool is_front;
    double exps[CAMSS_MAX_FRAMES];
    int wb_mode;
    double ev_bias;
    int raw_exp;
    int raw_gain;
    int af_pos;
} CamssBurst;

typedef struct {
    bool is_hdr;
    int nframes;
    int out_w, out_h;
    double r_gain, b_gain;
    double auto_trim;
    double proc_ms;
} CamssResult;

static inline float camss_clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline uint8_t camss_clamp_u8(float x) {
    int v = (int)(x + 0.5f);
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

/* ---- DW9800W 10-bit VCM Autofocus Actuator (/dev/i2c-4 @ 0x0c) ----------- */

static bool camss_i2c_wreg(int fd, uint8_t reg, uint8_t val) {
    uint8_t buf[2] = { reg, val };
    struct i2c_msg msg = { .addr = CAMSS_VCM_ADDR, .flags = 0, .len = 2, .buf = buf };
    struct i2c_rdwr_ioctl_data data = { .msgs = &msg, .nmsgs = 1 };
    return ioctl(fd, I2C_RDWR, &data) >= 0;
}

static int camss_i2c_rreg(int fd, uint8_t reg) {
    uint8_t wb = reg, rb = 0;
    struct i2c_msg msgs[2] = {
        { .addr = CAMSS_VCM_ADDR, .flags = 0, .len = 1, .buf = &wb },
        { .addr = CAMSS_VCM_ADDR, .flags = I2C_M_RD, .len = 1, .buf = &rb },
    };
    struct i2c_rdwr_ioctl_data data = { .msgs = msgs, .nmsgs = 2 };
    if (ioctl(fd, I2C_RDWR, &data) < 0) return -1;
    return rb;
}

static int camss_vcm_open(void) {
    int fd = open(CAMSS_VCM_BUS, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    int id = camss_i2c_rreg(fd, 0x00);
    if (id < 0) {
        close(fd);
        return -1;
    }
    /* Power-up + ringing control (SAC3, VCM_FREQ) */
    camss_i2c_wreg(fd, 0x02, 0x02);
    camss_i2c_wreg(fd, 0x06, 0x40);
    camss_i2c_wreg(fd, 0x07, 0x60);
    return fd;
}

static bool camss_vcm_set(int fd, int pos) {
    if (fd < 0) return false;
    if (pos < 0) pos = 0;
    if (pos > 1023) pos = 1023;
    uint8_t msb = (uint8_t)((pos >> 8) & 0x03);
    uint8_t lsb = (uint8_t)(pos & 0xFF);
    return camss_i2c_wreg(fd, 0x03, msb) && camss_i2c_wreg(fd, 0x04, lsb);
}

static void camss_vcm_close(int fd) {
    if (fd >= 0) {
        camss_vcm_set(fd, 0);
        camss_i2c_wreg(fd, 0x02, 0x01); /* standby */
        close(fd);
    }
}

/* Brightness-normalized sharpness score in tap ROI (tx, ty in portrait [0..1]) */
static double camss_vcm_sharpness(const uint8_t *in, size_t stride, int raw_w, int raw_h,
                                  uint32_t pixfmt, float tx_port, float ty_port) {
    (void)raw_w;
    (void)raw_h;
    bool is_rggb = (pixfmt == V4L2_PIX_FMT_SRGGB10P);
    /* Portrait X maps from sensor Y (1..0), Portrait Y maps from sensor X (0..1) */
    float sy_center = camss_clampf(1.0f - tx_port, 0.18f, 0.82f);
    float sx_center = camss_clampf(ty_port, 0.18f, 0.82f);

    if (is_rggb) {
        int cy = (int)(sy_center * (raw_h / 4));
        int cx = (int)(sx_center * (raw_w / 4));
        int hy = raw_h / 16, hx = raw_w / 16;
        int y0 = cy - hy; if (y0 < 4) y0 = 4;
        int y1 = cy + hy; if (y1 > raw_h / 4 - 4) y1 = raw_h / 4 - 4;
        int x0 = cx - hx; if (x0 < 4) x0 = 4;
        int x1 = cx + hx; if (x1 > raw_w / 4 - 4) x1 = raw_w / 4 - 4;

        double grad_sum = 0.0, lum_sum = 0.0;
        for (int sy = y0; sy < y1; sy += 2) {
            const uint8_t *r0 = in + (size_t)(sy * 4) * stride;
            const uint8_t *r2 = in + (size_t)((sy + 1) * 4) * stride;
            for (int sx = x0; sx < x1; sx += 2) {
                int g = (int)r0[sx * 5 + 1];
                int gx = (int)r0[(sx + 1) * 5 + 1];
                int gy = (int)r2[sx * 5 + 1];
                int dx = gx - g;
                int dy = gy - g;
                grad_sum += (double)(dx * dx + dy * dy);
                lum_sum += (g > 16 ? g - 16 : 1);
            }
        }
        return grad_sum / (lum_sum + 100.0);
    }
    return 0.0;
}

/* ---- 10-bit MIPI-RAW Unpack & Capture ------------------------------------ */

static inline float camss_unpack10(const uint8_t *buf, size_t stride, int x, int y) {
    const uint8_t *row = buf + (size_t)y * stride;
    int grp = x >> 2;
    int rem = x & 3;
    const uint8_t *g = row + grp * 5;
    int v = ((int)g[rem] << 2) | ((g[4] >> (rem * 2)) & 3);
    float f = (float)v - CAMSS_BLACK_LVL;
    return f > 0.0f ? f : 0.0f;
}

static void camss_burst_free(CamssBurst *b) {
    if (!b) return;
    for (int i = 0; i < CAMSS_MAX_FRAMES; i++) {
        free(b->raw[i]);
        b->raw[i] = NULL;
    }
    free(b);
}

static bool camss_dq_copy(int fd, void **buf_ptrs, int nbuf, size_t need_bytes,
                          uint8_t *dst, int timeout_ms) {
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    for (int tries = 0; tries < 8; tries++) {
        int pr = poll(&pfd, 1, timeout_ms);
        if (pr <= 0) return false;
        struct v4l2_plane planes[1];
        memset(planes, 0, sizeof(planes));
        struct v4l2_buffer vb = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
            .memory = V4L2_MEMORY_MMAP,
            .length = 1,
            .m.planes = planes,
        };
        if (ioctl(fd, VIDIOC_DQBUF, &vb) != 0) continue;
        bool ok = !(vb.flags & V4L2_BUF_FLAG_ERROR) &&
                  vb.index < (unsigned)nbuf &&
                  planes[0].bytesused >= need_bytes &&
                  dst != NULL;
        if (ok) memcpy(dst, buf_ptrs[vb.index], need_bytes);
        ioctl(fd, VIDIOC_QBUF, &vb);
        if (ok) return true;
    }
    return false;
}

static void camss_skip_frames(int fd, int nbuf, int count) {
    for (int k = 0; k < count; k++) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        if (poll(&pfd, 1, 250) <= 0) break;
        struct v4l2_plane planes[1];
        memset(planes, 0, sizeof(planes));
        struct v4l2_buffer vb = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
            .memory = V4L2_MEMORY_MMAP,
            .length = 1,
            .m.planes = planes,
        };
        if (ioctl(fd, VIDIOC_DQBUF, &vb) == 0) {
            if (vb.index < (unsigned)nbuf) ioctl(fd, VIDIOC_QBUF, &vb);
        }
    }
}

static void camss_set_subdev_exp(int subdev_fd, int exp_val) {
    if (subdev_fd < 0) return;
    struct v4l2_control c = { .id = V4L2_CID_EXPOSURE, .value = exp_val };
    ioctl(subdev_fd, VIDIOC_S_CTRL, &c);
}

static CamssBurst *camss_capture_burst(int vfd, int subdev_fd,
                                       void **mmap_ptrs, int nbuf,
                                       int w, int h, size_t stride,
                                       uint32_t pixfmt, bool is_front,
                                       int cur_exp, int cur_gain,
                                       int wb_mode, int shut_ctl, double ev_bias) {
    if (vfd < 0 || w <= 0 || h <= 0 || stride == 0) return NULL;
    size_t fbytes = stride * (size_t)h;
    CamssBurst *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->frame_bytes = fbytes;
    b->stride = stride;
    b->w = w;
    b->h = h;
    b->pixfmt = pixfmt;
    b->is_front = is_front;
    b->wb_mode = wb_mode;
    b->ev_bias = ev_bias;
    b->raw_exp = cur_exp;
    b->raw_gain = cur_gain;

    b->raw[0] = malloc(fbytes);
    if (!b->raw[0] || !camss_dq_copy(vfd, mmap_ptrs, nbuf, fbytes, b->raw[0], 500)) {
        camss_burst_free(b);
        return NULL;
    }
    b->exps[0] = 1.0;
    b->nframes = 1;

    int total = 0, hi = 0, lo = 0;
    for (int y = 0; y < h; y += 16) {
        for (int x = 0; x < w; x += 16) {
            float v = camss_unpack10(b->raw[0], stride, x, y);
            if (v > 790.0f) hi++;
            if (v < 65.0f) lo++;
            total++;
        }
    }
    int exp_max = (pixfmt == V4L2_PIX_FMT_SRGGB10P) ? 3170 : 2016;
    bool want_hdr = (shut_ctl == 0) && (subdev_fd >= 0) && (cur_exp >= 48) &&
                    total > 0 && (hi * 100 > total * 2) && (lo * 100 > total * 8);

    if (want_hdr) {
        int exp_lo = (int)(cur_exp * 0.34);
        int exp_hi = (int)(cur_exp * 2.40);
        if (exp_lo < 8) exp_lo = 8;
        if (exp_hi > exp_max) exp_hi = exp_max;

        if (exp_lo < cur_exp - 10 && exp_hi > cur_exp + 20) {
            b->raw[1] = malloc(fbytes);
            b->raw[2] = malloc(fbytes);
            if (b->raw[1] && b->raw[2]) {
                camss_set_subdev_exp(subdev_fd, exp_lo);
                camss_skip_frames(vfd, nbuf, 2);
                if (camss_dq_copy(vfd, mmap_ptrs, nbuf, fbytes, b->raw[1], 450)) {
                    b->exps[1] = (double)exp_lo / (double)cur_exp;
                    camss_set_subdev_exp(subdev_fd, exp_hi);
                    camss_skip_frames(vfd, nbuf, 2);
                    if (camss_dq_copy(vfd, mmap_ptrs, nbuf, fbytes, b->raw[2], 500)) {
                        b->exps[2] = (double)exp_hi / (double)cur_exp;
                        b->nframes = 3;
                        b->is_hdr = true;
                    }
                }
                camss_set_subdev_exp(subdev_fd, cur_exp);
                camss_skip_frames(vfd, nbuf, 1);
            }
            if (!b->is_hdr) {
                free(b->raw[1]); b->raw[1] = NULL;
                free(b->raw[2]); b->raw[2] = NULL;
                b->nframes = 1;
            }
        }
    }

    if (!b->is_hdr) {
        for (int i = 1; i < CAMSS_MAX_FRAMES; i++) {
            b->raw[i] = malloc(fbytes);
            if (!b->raw[i]) break;
            if (!camss_dq_copy(vfd, mmap_ptrs, nbuf, fbytes, b->raw[i], 400)) {
                free(b->raw[i]);
                b->raw[i] = NULL;
                break;
            }
            b->exps[i] = 1.0;
            b->nframes++;
        }
    }

    return b;
}

/* ---- 4-Thread Fast Computational ISP ------------------------------------ */

typedef struct {
    const CamssBurst *burst;
    float *bayer;
    uint8_t *clip_map;
    int y0, y1;
} MergeTask;

static void *camss_merge_worker(void *arg) {
    MergeTask *t = (MergeTask *)arg;
    const CamssBurst *b = t->burst;
    int w = b->w;
    size_t stride = b->stride;
    int nf = b->nframes;

    if (!b->is_hdr) {
        for (int y = t->y0; y < t->y1; y++) {
            float *dst = t->bayer + (size_t)y * w;
            uint8_t *cdst = t->clip_map + (size_t)y * w;
            for (int x = 0; x < w; x++) {
                float a = camss_unpack10(b->raw[0], stride, x, y);
                float val;
                if (nf == 1) {
                    val = a / CAMSS_WHITE_MAX;
                } else {
                    float sum = a, wsum = 1.0f;
                    float tol = 18.0f + a * 0.14f;
                    for (int f = 1; f < nf; f++) {
                        float v = camss_unpack10(b->raw[f], stride, x, y);
                        float d = fabsf(v - a);
                        if (d < tol) {
                            float wt = 1.0f - (d / tol) * 0.65f;
                            sum += v * wt;
                            wsum += wt;
                        }
                    }
                    val = (sum / wsum) / CAMSS_WHITE_MAX;
                }
                dst[x] = val;
                float c = (val - 0.78f) * (255.0f / 0.16f);
                cdst[x] = (uint8_t)(c <= 0.0f ? 0 : (c >= 255.0f ? 255 : c));
            }
        }
    } else {
        for (int y = t->y0; y < t->y1; y++) {
            float *dst = t->bayer + (size_t)y * w;
            uint8_t *cdst = t->clip_map + (size_t)y * w;
            for (int x = 0; x < w; x++) {
                float r0 = camss_unpack10(b->raw[0], stride, x, y) / CAMSS_WHITE_MAX;
                float r1 = camss_unpack10(b->raw[1], stride, x, y) / CAMSS_WHITE_MAX;
                float r2 = camss_unpack10(b->raw[2], stride, x, y) / CAMSS_WHITE_MAX;
                float e1 = (float)b->exps[1];
                float e2 = (float)b->exps[2];

                float w0 = camss_clampf(1.0f - fabsf(r0 - 0.48f) * 1.95f, 0.04f, 1.0f);
                if (r0 > 0.94f) w0 = 0.01f;

                float n1 = r1 / e1;
                float w1 = (r0 > 0.70f) ? camss_clampf((r0 - 0.62f) * 3.0f, 0.0f, 1.0f) : 0.12f;
                if (r1 > 0.96f) w1 *= 0.15f;
                if (r0 < 0.90f && fabsf(n1 - r0) > 0.22f + r0 * 0.28f) w1 = 0.0f;

                float n2 = r2 / e2;
                float w2 = (r0 < 0.35f) ? camss_clampf((0.40f - r0) * 3.0f, 0.0f, 1.0f) : 0.05f;
                if (r2 > 0.93f) w2 = 0.0f;
                if (fabsf(n2 - r0) > 0.16f + r0 * 0.25f) w2 = 0.0f;

                float num = r0 * w0 + n1 * w1 + n2 * w2;
                float den = w0 + w1 + w2;
                float val = num / (den > 0.001f ? den : 1.0f);
                dst[x] = val;
                /* If short exposure also clipped, mark saturated */
                float c = (r1 - 0.80f) * (255.0f / 0.16f);
                cdst[x] = (uint8_t)(c <= 0.0f ? 0 : (c >= 255.0f ? 255 : c));
            }
        }
    }
    return NULL;
}

typedef struct {
    float *bayer;
    int w, h;
    int is_rggb;
    float r_gain, b_gain;
    int y0, y1;
} WbLscTask;

static void *camss_wblsc_worker(void *arg) {
    WbLscTask *t = (WbLscTask *)arg;
    int w = t->w, h = t->h;
    float inv_hw = 1.0f / (w * 0.5f), inv_hh = 1.0f / (h * 0.5f);
    for (int y = t->y0; y < t->y1; y++) {
        float ny = (y - h * 0.5f) * inv_hh;
        float ny2 = ny * ny;
        int py = y & 1;
        float *row = t->bayer + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            float nx = (x - w * 0.5f) * inv_hw;
            float r2 = nx * nx + ny2;
            float lsc = 1.0f + 0.18f * r2 + 0.06f * r2 * r2;
            float g = 1.0f;
            int px = x & 1;
            if (t->is_rggb) {
                if (py == 0 && px == 0) g = t->r_gain;
                else if (py == 1 && px == 1) g = t->b_gain;
            } else {
                if (py == 0 && px == 1) g = t->r_gain;
                else if (py == 1 && px == 0) g = t->b_gain;
            }
            row[x] *= lsc * g;
        }
    }
    return NULL;
}

/* Filmic curve preserving hue: maps scalar luminance cleanly */
static inline float camss_filmic_curve(float x) {
    if (x <= 0.0f) return 0.0f;
    float m = (x * (2.40f * x + 0.04f)) / (x * (2.30f * x + 0.54f) + 0.16f);
    m *= 1.07f;
    return m > 1.0f ? 1.0f : m;
}

static inline float camss_lin_to_srgb(float x) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    if (x <= 0.0031308f) return x * 12.92f;
    return 1.055f * powf(x, 1.0f / 2.4f) - 0.055f;
}

typedef struct {
    const CamssBurst *burst;
    const float *bayer;
    const uint8_t *clip_map;
    uint8_t *out_rgb;
    int out_w, out_h;
    float ev_scale;
    int y0, y1;
} IspTask;

static inline float camss_flat(const float *b, int w, int h, int x, int y) {
    if (x < 0) x = -x;
    if (x >= w) x = 2 * w - 2 - x;
    if (y < 0) y = -y;
    if (y >= h) y = 2 * h - 2 - y;
    return b[(size_t)y * w + x];
}

static void *camss_isp_worker(void *arg) {
    IspTask *t = (IspTask *)arg;
    const CamssBurst *b = t->burst;
    int w = b->w, h = b->h;
    int is_rggb = (b->pixfmt == V4L2_PIX_FMT_SRGGB10P) ? 1 : 0;
    float ev = t->ev_scale;

    int y_start = t->y0, y_end = t->y1;
    int pad_top = (y_start >= 2) ? 2 : y_start;
    int pad_bot = (y_end + 2 <= h) ? 2 : (h - y_end);
    int strip_y0 = y_start - pad_top;
    int sh = (y_end + pad_bot) - strip_y0;

    float *Y = malloc((size_t)w * sh * sizeof(float));
    float *Cb = malloc((size_t)w * sh * sizeof(float));
    float *Cr = malloc((size_t)w * sh * sizeof(float));
    if (!Y || !Cb || !Cr) {
        free(Y); free(Cb); free(Cr);
        return NULL;
    }

    /* Tuned linear sensor -> sRGB CCM (reduces green cast & separates reds/blues cleanly) */
    static const float kCcmImx[3][3] = {
        {  1.76f, -0.58f, -0.18f },
        { -0.22f,  1.46f, -0.24f },
        { -0.04f, -0.42f,  1.46f },
    };
    static const float kCcmOv[3][3] = {
        {  1.58f, -0.44f, -0.14f },
        { -0.18f,  1.38f, -0.20f },
        { -0.04f, -0.34f,  1.38f },
    };
    const float (*ccm)[3] = is_rggb ? kCcmImx : kCcmOv;

    for (int sy = 0; sy < sh; sy++) {
        int y = strip_y0 + sy;
        int py = y & 1;
        int ym1 = y > 0 ? y - 1 : 0, yp1 = y + 1 < h ? y + 1 : h - 1;
        int ym2 = y > 1 ? y - 2 : ym1, yp2 = y + 2 < h ? y + 2 : yp1;
        float *y_row = Y + (size_t)sy * w;
        float *cb_row = Cb + (size_t)sy * w;
        float *cr_row = Cr + (size_t)sy * w;

        const float *bm2 = t->bayer + (size_t)ym2 * w;
        const float *bm1 = t->bayer + (size_t)ym1 * w;
        const float *b0  = t->bayer + (size_t)y * w;
        const float *bp1 = t->bayer + (size_t)yp1 * w;
        const float *bp2 = t->bayer + (size_t)yp2 * w;
        const uint8_t *cm0 = t->clip_map + (size_t)y * w;
        const uint8_t *cm1 = t->clip_map + (size_t)yp1 * w;

        for (int x = 0; x < w; x++) {
            float C, N1, S1, W1, E1, NW, NE, SW, SE, N2, S2, W2, E2;
            uint8_t cmax;
            if (x >= 2 && x + 2 < w) {
                C  = b0[x];
                N1 = bm1[x]; S1 = bp1[x]; W1 = b0[x - 1]; E1 = b0[x + 1];
                NW = bm1[x - 1]; NE = bm1[x + 1]; SW = bp1[x - 1]; SE = bp1[x + 1];
                N2 = bm2[x]; S2 = bp2[x]; W2 = b0[x - 2]; E2 = b0[x + 2];
                uint8_t a0 = cm0[x], a1 = cm0[x + 1], a2 = cm1[x];
                cmax = a0 > a1 ? a0 : a1;
                if (a2 > cmax) cmax = a2;
            } else {
                C  = camss_flat(t->bayer, w, h, x, y);
                N1 = camss_flat(t->bayer, w, h, x, y - 1);
                S1 = camss_flat(t->bayer, w, h, x, y + 1);
                W1 = camss_flat(t->bayer, w, h, x - 1, y);
                E1 = camss_flat(t->bayer, w, h, x + 1, y);
                NW = camss_flat(t->bayer, w, h, x - 1, y - 1);
                NE = camss_flat(t->bayer, w, h, x + 1, y - 1);
                SW = camss_flat(t->bayer, w, h, x - 1, y + 1);
                SE = camss_flat(t->bayer, w, h, x + 1, y + 1);
                N2 = camss_flat(t->bayer, w, h, x, y - 2);
                S2 = camss_flat(t->bayer, w, h, x, y + 2);
                W2 = camss_flat(t->bayer, w, h, x - 2, y);
                E2 = camss_flat(t->bayer, w, h, x + 2, y);
                cmax = cm0[x];
            }

            int px = x & 1;
            int phase = is_rggb
                ? ((py == 0) ? (px == 0 ? 0 : 1) : (px == 0 ? 2 : 3))
                : ((py == 0) ? (px == 0 ? 1 : 0) : (px == 0 ? 3 : 2));

            float r, g, bl;
            if (phase == 0) {
                r = C;
                g = (4.0f * C + 2.0f * (N1 + S1 + W1 + E1) - (N2 + S2 + W2 + E2)) * 0.125f;
                bl = (6.0f * C + 2.0f * (NW + NE + SW + SE) - 1.5f * (N2 + S2 + W2 + E2)) * 0.125f;
            } else if (phase == 3) {
                bl = C;
                g = (4.0f * C + 2.0f * (N1 + S1 + W1 + E1) - (N2 + S2 + W2 + E2)) * 0.125f;
                r = (6.0f * C + 2.0f * (NW + NE + SW + SE) - 1.5f * (N2 + S2 + W2 + E2)) * 0.125f;
            } else if (phase == 1) {
                g = C;
                r = (5.0f * C + 4.0f * (W1 + E1) - (NW + NE + SW + SE + W2 + E2) + 0.5f * (N2 + S2)) * 0.125f;
                bl = (5.0f * C + 4.0f * (N1 + S1) - (NW + NE + SW + SE + N2 + S2) + 0.5f * (W2 + E2)) * 0.125f;
            } else {
                g = C;
                bl = (5.0f * C + 4.0f * (W1 + E1) - (NW + NE + SW + SE + W2 + E2) + 0.5f * (N2 + S2)) * 0.125f;
                r = (5.0f * C + 4.0f * (N1 + S1) - (NW + NE + SW + SE + N2 + S2) + 0.5f * (W2 + E2)) * 0.125f;
            }

            r = camss_clampf(r * ev, 0.0f, 3.5f);
            g = camss_clampf(g * ev, 0.0f, 3.5f);
            bl = camss_clampf(bl * ev, 0.0f, 3.5f);

            /* Anti-pink highlight reconstruction before CCM */
            if (cmax > 0) {
                float mx = r > g ? r : g;
                if (bl > mx) mx = bl;
                float cf = cmax * (1.0f / 255.0f);
                r  = r  + (mx - r)  * cf;
                g  = g  + (mx - g)  * cf;
                bl = bl + (mx - bl) * cf;
            }

            float sr = ccm[0][0] * r + ccm[0][1] * g + ccm[0][2] * bl;
            float sg = ccm[1][0] * r + ccm[1][1] * g + ccm[1][2] * bl;
            float sb = ccm[2][0] * r + ccm[2][1] * g + ccm[2][2] * bl;
            if (sr < 0.0f) sr = 0.0f;
            if (sg < 0.0f) sg = 0.0f;
            if (sb < 0.0f) sb = 0.0f;

            /* Luminance-preserving filmic tone map + peak highlight desaturation */
            float lum = 0.2126f * sr + 0.7152f * sg + 0.0722f * sb;
            float tm = camss_filmic_curve(lum);
            float scale = (lum > 1e-5f) ? (tm / lum) : 0.0f;
            sr *= scale; sg *= scale; sb *= scale;
            if (tm > 0.78f) {
                float wblend = (tm - 0.78f) * 2.2f;
                if (wblend > 1.0f) wblend = 1.0f;
                sr += (tm - sr) * wblend;
                sg += (tm - sg) * wblend;
                sb += (tm - sb) * wblend;
            }

            float gr = camss_lin_to_srgb(sr);
            float gg = camss_lin_to_srgb(sg);
            float gb = camss_lin_to_srgb(sb);

            float yv = 0.299f * gr + 0.587f * gg + 0.114f * gb;
            y_row[x] = yv;
            cb_row[x] = (gb - yv) * 0.564f * 1.10f;
            cr_row[x] = (gr - yv) * 0.713f * 1.10f;
        }
    }

    int out_w = t->out_w;
    for (int y = y_start; y < y_end; y++) {
        int sy = y - strip_y0;
        int sy_m1 = sy > 0 ? sy - 1 : sy;
        int sy_p1 = sy + 1 < sh ? sy + 1 : sy;
        int sy_m2 = sy > 1 ? sy - 2 : sy_m1;
        int sy_p2 = sy + 2 < sh ? sy + 2 : sy_p1;
        int dx = out_w - 1 - y;

        for (int x = 0; x < w; x++) {
            int xm1 = x > 0 ? x - 1 : x;
            int xp1 = x + 1 < w ? x + 1 : x;
            int xm2 = x > 1 ? x - 2 : xm1;
            int xp2 = x + 2 < w ? x + 2 : xp1;

            float cb = (Cb[(size_t)sy_m2 * w + x] + 2.0f * Cb[(size_t)sy_m1 * w + x] +
                        3.0f * Cb[(size_t)sy * w + x] + 2.0f * Cb[(size_t)sy_p1 * w + x] +
                        Cb[(size_t)sy_p2 * w + x] +
                        Cb[(size_t)sy * w + xm2] + 2.0f * Cb[(size_t)sy * w + xm1] +
                        2.0f * Cb[(size_t)sy * w + xp1] + Cb[(size_t)sy * w + xp2]) * (1.0f / 15.0f);

            float cr = (Cr[(size_t)sy_m2 * w + x] + 2.0f * Cr[(size_t)sy_m1 * w + x] +
                        3.0f * Cr[(size_t)sy * w + x] + 2.0f * Cr[(size_t)sy_p1 * w + x] +
                        Cr[(size_t)sy_p2 * w + x] +
                        Cr[(size_t)sy * w + xm2] + 2.0f * Cr[(size_t)sy * w + xm1] +
                        2.0f * Cr[(size_t)sy * w + xp1] + Cr[(size_t)sy * w + xp2]) * (1.0f / 15.0f);

            float yc = Y[(size_t)sy * w + x];
            float yblur = (Y[(size_t)sy_m1 * w + x] + Y[(size_t)sy_p1 * w + x] +
                           Y[(size_t)sy * w + xm1] + Y[(size_t)sy * w + xp1] + 4.0f * yc) * 0.125f;
            float detail = yc - yblur;
            float y_sharp = yc + (fabsf(detail) > 0.010f ? detail * 0.42f : 0.0f);

            float r = (y_sharp + 1.403f * cr) * 255.0f;
            float g = (y_sharp - 0.344f * cb - 0.714f * cr) * 255.0f;
            float bl = (y_sharp + 1.773f * cb) * 255.0f;

            size_t off = ((size_t)x * out_w + dx) * 3;
            t->out_rgb[off + 0] = camss_clamp_u8(r);
            t->out_rgb[off + 1] = camss_clamp_u8(g);
            t->out_rgb[off + 2] = camss_clamp_u8(bl);
        }
    }

    free(Y);
    free(Cb);
    free(Cr);
    return NULL;
}

static bool camss_write_jpeg(const char *path, const uint8_t *rgb, int w, int h, int quality) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;

    struct jpeg_compress_struct cinfo;
    struct jpeg_error_mgr jerr;
    cinfo.err = jpeg_std_error(&jerr);
    jpeg_create_compress(&cinfo);
    jpeg_stdio_dest(&cinfo, f);

    cinfo.image_width = (JDIMENSION)w;
    cinfo.image_height = (JDIMENSION)h;
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    cinfo.optimize_coding = TRUE;
    jpeg_start_compress(&cinfo, TRUE);

    size_t row_stride = (size_t)w * 3;
    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row = (JSAMPROW)(rgb + (size_t)cinfo.next_scanline * row_stride);
        jpeg_write_scanlines(&cinfo, &row, 1);
    }

    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    fclose(f);
    return true;
}

static bool camss_process_to_jpeg(const CamssBurst *burst, const char *out_path,
                                  CamssResult *res_out) {
    if (!burst || !burst->raw[0] || !out_path) return false;
    struct timespec ts0, ts1;
    clock_gettime(CLOCK_MONOTONIC, &ts0);

    int w = burst->w, h = burst->h;
    int out_w = h, out_h = w;

    float *bayer = malloc((size_t)w * h * sizeof(float));
    uint8_t *clip_map = malloc((size_t)w * h);
    uint8_t *out_rgb = malloc((size_t)out_w * out_h * 3);
    if (!bayer || !clip_map || !out_rgb) {
        free(bayer); free(clip_map); free(out_rgb);
        return false;
    }

    pthread_t th[CAMSS_ISP_THREADS];
    MergeTask mtasks[CAMSS_ISP_THREADS];
    for (int i = 0; i < CAMSS_ISP_THREADS; i++) {
        mtasks[i].burst = burst;
        mtasks[i].bayer = bayer;
        mtasks[i].clip_map = clip_map;
        mtasks[i].y0 = (h * i) / CAMSS_ISP_THREADS;
        mtasks[i].y1 = (h * (i + 1)) / CAMSS_ISP_THREADS;
        pthread_create(&th[i], NULL, camss_merge_worker, &mtasks[i]);
    }
    for (int i = 0; i < CAMSS_ISP_THREADS; i++) pthread_join(th[i], NULL);

    /* Phase 2: Shades-of-Gray (p=4) AWB blended with sensor D65 prior */
    int is_rggb = (burst->pixfmt == V4L2_PIX_FMT_SRGGB10P) ? 1 : 0;
    double r_p4 = 0, g_p4 = 0, b_p4 = 0, y_sum = 0;
    int cnt = 0, y_cnt = 0;
    for (int y = 16; y < h - 16; y += 16) {
        for (int x = 16; x < w - 16; x += 16) {
            float c00 = bayer[(size_t)y * w + x];
            float c01 = bayer[(size_t)y * w + x + 1];
            float c10 = bayer[(size_t)(y + 1) * w + x];
            float c11 = bayer[(size_t)(y + 1) * w + x + 1];
            float rv = is_rggb ? c00 : c01;
            float gv = is_rggb ? (c01 + c10) * 0.5f : (c00 + c11) * 0.5f;
            float bv = is_rggb ? c11 : c10;

            float nx = (x - w * 0.5f) / (w * 0.5f);
            float ny = (y - h * 0.5f) / (h * 0.5f);
            float lsc = 1.0f + 0.18f * (nx * nx + ny * ny);
            rv *= lsc; gv *= lsc; bv *= lsc;

            y_sum += gv;
            y_cnt++;
            if (gv > 0.03f && gv < 0.78f && rv < 0.80f && bv < 0.80f) {
                double r2 = rv * rv, g2 = gv * gv, b2 = bv * bv;
                r_p4 += r2 * r2;
                g_p4 += g2 * g2;
                b_p4 += b2 * b2;
                cnt++;
            }
        }
    }

    float prior_r = is_rggb ? 1.92f : 1.65f;
    float prior_b = is_rggb ? 1.60f : 1.50f;
    float r_gain = prior_r, b_gain = prior_b;
    static const float wb_presets[5][2] = {
        { 1.92f, 1.60f }, /* auto prior */
        { 2.08f, 1.42f }, /* cloudy */
        { 1.90f, 1.62f }, /* daylight */
        { 1.62f, 1.80f }, /* fluorescent */
        { 2.25f, 1.24f }, /* incandescent */
    };
    if (burst->wb_mode == 0 && cnt > 60) {
        double rp = pow(r_p4 / cnt, 0.25);
        double gp = pow(g_p4 / cnt, 0.25);
        double bp = pow(b_p4 / cnt, 0.25);
        float est_r = camss_clampf((float)(gp / (rp > 0.005 ? rp : 0.005)), 1.35f, 2.55f);
        float est_b = camss_clampf((float)(gp / (bp > 0.005 ? bp : 0.005)), 1.20f, 2.35f);
        r_gain = est_r * 0.70f + prior_r * 0.30f;
        b_gain = est_b * 0.70f + prior_b * 0.30f;
    } else if (burst->wb_mode >= 0 && burst->wb_mode < 5) {
        r_gain = wb_presets[burst->wb_mode][0];
        b_gain = wb_presets[burst->wb_mode][1];
    }

    float mean_g = y_cnt > 0 ? (float)(y_sum / y_cnt) : 0.18f;
    float trim = camss_clampf(0.20f / (mean_g > 0.05f ? mean_g : 0.05f), 0.72f, 1.45f);
    float ev_scale = (float)burst->ev_bias * trim;

    /* Pre-apply LSC + WB once per pixel in 4 threads */
    WbLscTask wtasks[CAMSS_ISP_THREADS];
    for (int i = 0; i < CAMSS_ISP_THREADS; i++) {
        wtasks[i].bayer = bayer;
        wtasks[i].w = w;
        wtasks[i].h = h;
        wtasks[i].is_rggb = is_rggb;
        wtasks[i].r_gain = r_gain;
        wtasks[i].b_gain = b_gain;
        wtasks[i].y0 = (h * i) / CAMSS_ISP_THREADS;
        wtasks[i].y1 = (h * (i + 1)) / CAMSS_ISP_THREADS;
        pthread_create(&th[i], NULL, camss_wblsc_worker, &wtasks[i]);
    }
    for (int i = 0; i < CAMSS_ISP_THREADS; i++) pthread_join(th[i], NULL);

    /* Phase 3: Demosaic + Anti-Pink Highlight + CCM + Filmic + Chroma Denoise */
    IspTask itasks[CAMSS_ISP_THREADS];
    for (int i = 0; i < CAMSS_ISP_THREADS; i++) {
        itasks[i].burst = burst;
        itasks[i].bayer = bayer;
        itasks[i].clip_map = clip_map;
        itasks[i].out_rgb = out_rgb;
        itasks[i].out_w = out_w;
        itasks[i].out_h = out_h;
        itasks[i].ev_scale = ev_scale;
        itasks[i].y0 = (h * i) / CAMSS_ISP_THREADS;
        itasks[i].y1 = (h * (i + 1)) / CAMSS_ISP_THREADS;
        pthread_create(&th[i], NULL, camss_isp_worker, &itasks[i]);
    }
    for (int i = 0; i < CAMSS_ISP_THREADS; i++) pthread_join(th[i], NULL);

    free(bayer);
    free(clip_map);
    bool ok = camss_write_jpeg(out_path, out_rgb, out_w, out_h, 94);
    free(out_rgb);

    clock_gettime(CLOCK_MONOTONIC, &ts1);
    if (res_out) {
        res_out->is_hdr = burst->is_hdr;
        res_out->nframes = burst->nframes;
        res_out->out_w = out_w;
        res_out->out_h = out_h;
        res_out->r_gain = r_gain;
        res_out->b_gain = b_gain;
        res_out->auto_trim = trim;
        res_out->proc_ms = (ts1.tv_sec - ts0.tv_sec) * 1000.0 + (ts1.tv_nsec - ts0.tv_nsec) / 1e6;
    }
    return ok;
}
