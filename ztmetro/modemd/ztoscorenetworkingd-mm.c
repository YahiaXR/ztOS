// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ztoscorenetworkingd-mm: ModemManager + Q6Voice backend for ztOS (xiaomi-rosy MSM8953).
 *
 * Implements the exact ztoscorenetworkingd IPC contract used by ztmetro, ztphone,
 * ztmessages, and ztsettings:
 *   - /run/ztoscorenetworking/status (atomic key=value state file)
 *   - /run/ztoscorenetworking.ctl    (command FIFO: call, answer, hangup, speaker, mute, dtmf, sms, airplane, data)
 *   - /var/lib/ztoscorenetworking/calls    (call history TSV log)
 *   - /var/lib/ztoscorenetworking/sms/log  (SMS history TSV log)
 *   - /run/user/<uid>/ztmetro.ctl        (shell wakeup/toast notifications)
 *   - hw:0,4 (VoiceMMode1) hostless Q6Voice DSP audio + ALSA codec/amp routing
 */
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib-unix.h>
#include <libmm-glib.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CTL_PATH        "/run/ztoscorenetworking.ctl"
#define STATUS_DIR      "/run/ztoscorenetworking"
#define STATUS_PATH     STATUS_DIR "/status"
#define STATE_DIR       "/var/lib/ztoscorenetworking"
#define SMS_DIR         STATE_DIR "/sms"
#define SMS_LOG         SMS_DIR "/log"
#define CALL_LOG        STATE_DIR "/calls"
#define APN_FILE        "/etc/ztoscorenetworking/apn"

#define VOICE_CARD      "hw:0"
#define VOICE_PCM       "hw:0,4"

typedef struct {
    char sim[16];
    char operator[64];
    int bars;
    char registered[16];
    char tech[16];
    bool airplane;
    bool data;
    bool data_on;
    char ip[48];
    int wifi_bars;
    bool data_held;
    char call[16];
    char call_number[48];
    char call_result[16];
} ModemState;

static GMainLoop *main_loop = NULL;
static MMManager *mm_mgr = NULL;
static MMObject *mm_obj = NULL;
static MMModem *mm_modem = NULL;
static MMModem3gpp *mm_3gpp = NULL;
static MMModemVoice *mm_voice = NULL;
static MMModemMessaging *mm_msg = NULL;
static MMModemSimple *mm_simple = NULL;

static MMCall *active_call = NULL;
static gulong call_state_sig = 0;
static gulong voice_added_sig = 0;
static gulong voice_deleted_sig = 0;
static gulong msg_added_sig = 0;
static gulong modem_props_sig = 0;
static gulong gpp_props_sig = 0;

static int ctl_fd = -1;
static GIOChannel *ctl_chan = NULL;
static guint ctl_watch = 0;
static guint poll_timer = 0;
static guint fake_timer = 0;

static ModemState cur_state;
static ModemState pub_state;
static bool pub_once = false;

static bool screen_off = false;
static bool fake_call = false;
static bool data_wanted = false;
static bool airplane_wanted = false;
static bool call_incoming = false;
static bool call_muted = false;
static int call_rx_vol = 92;
static int call_spk_vol = 90;
static time_t call_started_at = 0;
static time_t call_answered_at = 0;

/* Audio state */
static snd_pcm_t *voice_play = NULL;
static snd_pcm_t *voice_cap = NULL;
static int call_audio_route = 0; /* 0 = off, 1 = earpiece/headset, 2 = speaker */

static void sync_modem_state(void);

/* ---- Utilities ---------------------------------------------------------- */

static void ensure_dir_mode(const char *path, mode_t mode) {
    mkdir(path, mode);
    chmod(path, mode);
}

static void tell_shell(const char *line) {
    char path[64];
    for (int uid = 1000; uid < 1010; uid++) {
        snprintf(path, sizeof(path), "/run/user/%d/ztmetro.ctl", uid);
        int fd = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) {
            ssize_t len = (ssize_t)strlen(line);
            ssize_t off = 0;
            while (off < len) {
                ssize_t n = write(fd, line + off, (size_t)(len - off));
                if (n <= 0) break;
                off += n;
            }
            close(fd);
        }
    }
}

static void log_tsv_line(const char *path, const char *fmt, ...) {
    ensure_dir_mode(STATE_DIR, 0755);
    ensure_dir_mode(SMS_DIR, 0755);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    fchmod(fd, 0644);
    FILE *f = fdopen(fd, "a");
    if (!f) {
        close(fd);
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
}

static void escape_text(const char *in, char *out, size_t out_sz) {
    size_t j = 0;
    for (size_t i = 0; in && in[i] && j + 3 < out_sz; i++) {
        if (in[i] == '\n') {
            out[j++] = '\\';
            out[j++] = 'n';
        } else if (in[i] == '\r') {
            continue;
        } else if (in[i] == '\t') {
            out[j++] = '\\';
            out[j++] = 't';
        } else if (in[i] == '\\') {
            out[j++] = '\\';
            out[j++] = '\\';
        } else {
            out[j++] = in[i];
        }
    }
    out[j] = '\0';
}

static int read_wifi_bars(void) {
    FILE *f = fopen("/proc/net/wireless", "r");
    if (!f) return -1;
    char buf[256];
    int bars = -1;
    while (fgets(buf, sizeof(buf), f)) {
        char *colon = strchr(buf, ':');
        if (!colon) continue;
        unsigned status = 0;
        float link = 0.0f, level = 0.0f;
        if (sscanf(colon + 1, " %x %f %f", &status, &link, &level) >= 3) {
            if (level < 0.0f) {
                bars = level >= -55.0f ? 3 : level >= -72.0f ? 2 : level >= -85.0f ? 1 : 0;
            } else {
                bars = link >= 50.0f ? 3 : link >= 30.0f ? 2 : link >= 10.0f ? 1 : 0;
            }
            break;
        }
    }
    fclose(f);
    return bars;
}

static void publish_status(void) {
    cur_state.wifi_bars = read_wifi_bars();
    bool same = pub_once && memcmp(&cur_state, &pub_state, sizeof(cur_state)) == 0;
    if (same) return;

    ensure_dir_mode(STATUS_DIR, 0755);
    char tmp_path[128];
    snprintf(tmp_path, sizeof(tmp_path), "%s.new", STATUS_PATH);
    FILE *f = fopen(tmp_path, "w");
    if (!f) return;

    int bars = cur_state.bars;
    if (bars <= 0 && (!strcmp(cur_state.registered, "home") || !strcmp(cur_state.registered, "roaming")))
        bars = 3;

    fprintf(f, "call_result=%s\n", cur_state.call_result);
    fprintf(f, "call=%s\ncall_number=%s\n", cur_state.call[0] ? cur_state.call : "idle", cur_state.call_number);
    fprintf(f, "sim=%s\noperator=%s\nbars=%d\nregistered=%s\ntech=%s\n"
               "airplane=%d\ndata=%d\ndata_on=%d\nip=%s\nwifi_bars=%d\ndata_held=%d\n"
               "ipc=alive\n",
            cur_state.sim[0] ? cur_state.sim : "?",
            cur_state.operator,
            bars,
            cur_state.registered[0] ? cur_state.registered : "none",
            cur_state.tech,
            cur_state.airplane ? 1 : 0,
            cur_state.data ? 1 : 0,
            cur_state.data_on ? 1 : 0,
            cur_state.ip,
            cur_state.wifi_bars,
            cur_state.data_held ? 1 : 0);
    fclose(f);
    chmod(tmp_path, 0644);
    rename(tmp_path, STATUS_PATH);

    pub_state = cur_state;
    pub_once = true;
    tell_shell("modem\n");
}

/* ---- ALSA & Q6Voice Call Audio Routing ---------------------------------- */

static void run_sync_tool(const char *const argv[]) {
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    if (pid > 0) {
        int st = 0;
        waitpid(pid, &st, 0);
    }
}

static bool alsa_cset(snd_ctl_t *ctl, const char *name, const char *val) {
    snd_ctl_elem_id_t *id;
    snd_ctl_elem_info_t *info;
    snd_ctl_elem_value_t *ev;
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_info_alloca(&info);
    snd_ctl_elem_value_alloca(&ev);

    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id, name);
    snd_ctl_elem_info_set_id(info, id);
    if (snd_ctl_elem_info(ctl, info) < 0) return false;

    snd_ctl_elem_id_t *real_id;
    snd_ctl_elem_id_alloca(&real_id);
    snd_ctl_elem_info_get_id(info, real_id);
    snd_ctl_elem_value_set_id(ev, real_id);
    if (snd_ctl_elem_read(ctl, ev) < 0) {
        /* Proceed with fresh write even if read fails */
    }

    snd_ctl_elem_type_t type = snd_ctl_elem_info_get_type(info);
    unsigned count = snd_ctl_elem_info_get_count(info);
    if (type == SND_CTL_ELEM_TYPE_BOOLEAN) {
        long b = (!strcasecmp(val, "on") || !strcasecmp(val, "true") || strcmp(val, "1") == 0) ? 1 : 0;
        for (unsigned i = 0; i < count; i++) snd_ctl_elem_value_set_boolean(ev, i, b);
    } else if (type == SND_CTL_ELEM_TYPE_INTEGER) {
        long n = strtol(val, NULL, 0);
        for (unsigned i = 0; i < count; i++) snd_ctl_elem_value_set_integer(ev, i, n);
    } else if (type == SND_CTL_ELEM_TYPE_ENUMERATED) {
        unsigned idx = 0;
        bool matched = false;
        unsigned items = snd_ctl_elem_info_get_items(info);
        for (unsigned i = 0; i < items; i++) {
            snd_ctl_elem_info_set_item(info, i);
            if (snd_ctl_elem_info(ctl, info) >= 0) {
                const char *iname = snd_ctl_elem_info_get_item_name(info);
                if (iname && !strcasecmp(iname, val)) {
                    idx = i;
                    matched = true;
                    break;
                }
            }
        }
        if (!matched && isdigit((unsigned char)val[0])) {
            unsigned num = (unsigned)atoi(val);
            if (num < items) {
                idx = num;
                matched = true;
            }
        }
        if (!matched) return false;
        for (unsigned i = 0; i < count; i++) snd_ctl_elem_value_set_enumerated(ev, i, idx);
    } else {
        return false;
    }

    return snd_ctl_elem_write(ctl, ev) >= 0;
}

static bool alsa_get_card_bool(snd_ctl_t *ctl, const char *name) {
    snd_ctl_elem_id_t *id;
    snd_ctl_elem_info_t *info;
    snd_ctl_elem_value_t *ev;
    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_info_alloca(&info);
    snd_ctl_elem_value_alloca(&ev);

    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_CARD);
    snd_ctl_elem_id_set_name(id, name);
    snd_ctl_elem_info_set_id(info, id);
    if (snd_ctl_elem_info(ctl, info) < 0) return false;
    snd_ctl_elem_id_t *real_id;
    snd_ctl_elem_id_alloca(&real_id);
    snd_ctl_elem_info_get_id(info, real_id);
    snd_ctl_elem_value_set_id(ev, real_id);
    if (snd_ctl_elem_read(ctl, ev) < 0) return false;
    return snd_ctl_elem_value_get_boolean(ev, 0) != 0;
}

static bool q6voice_open_one(snd_pcm_t **out, snd_pcm_stream_t dir, const char *label) {
    if (*out) return true;
    snd_pcm_t *pcm = NULL;
    int rc = snd_pcm_open(&pcm, VOICE_PCM, dir, 0);
    if (rc < 0) {
        g_warning("q6voice %s open failed: %s", label, snd_strerror(rc));
        return false;
    }
    rc = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                            1, 8000, 0, 20000);
    if (rc < 0) {
        g_warning("q6voice %s set_params failed: %s", label, snd_strerror(rc));
        snd_pcm_close(pcm);
        return false;
    }
    snd_pcm_sw_params_t *sw = NULL;
    snd_pcm_sw_params_alloca(&sw);
    if (snd_pcm_sw_params_current(pcm, sw) == 0) {
        snd_pcm_uframes_t boundary = 0;
        if (snd_pcm_sw_params_get_boundary(sw, &boundary) == 0 && boundary > 0) {
            snd_pcm_sw_params_set_stop_threshold(pcm, sw, boundary);
            snd_pcm_sw_params_set_silence_threshold(pcm, sw, 0);
        }
        snd_pcm_sw_params_set_start_threshold(pcm, sw, 1);
        snd_pcm_sw_params(pcm, sw);
    }
    rc = snd_pcm_prepare(pcm);
    if (rc < 0) {
        g_warning("q6voice %s prepare failed: %s", label, snd_strerror(rc));
        snd_pcm_close(pcm);
        return false;
    }
    rc = snd_pcm_start(pcm);
    if (rc < 0) {
        g_warning("q6voice %s start failed: %s", label, snd_strerror(rc));
        snd_pcm_close(pcm);
        return false;
    }
    *out = pcm;
    return true;
}

static void q6voice_open(void) {
    /* Capture side first or both cleanly */
    q6voice_open_one(&voice_play, SND_PCM_STREAM_PLAYBACK, "playback");
    q6voice_open_one(&voice_cap, SND_PCM_STREAM_CAPTURE, "capture");
}

static void q6voice_close(void) {
    if (voice_play) {
        snd_pcm_drop(voice_play);
        snd_pcm_close(voice_play);
        voice_play = NULL;
    }
    if (voice_cap) {
        snd_pcm_drop(voice_cap);
        snd_pcm_close(voice_cap);
        voice_cap = NULL;
    }
}

static void apply_mic_routing(snd_ctl_t *ctl) {
    if (!ctl) return;
    if (call_muted) {
        alsa_cset(ctl, "TX1 Digital Volume", "0");
        alsa_cset(ctl, "DEC1 MUX", "ZERO");
        return;
    }
    bool mic_jack = alsa_get_card_bool(ctl, "Mic Jack");
    if (mic_jack) {
        alsa_cset(ctl, "DEC1 MUX", "ADC2");
        alsa_cset(ctl, "CIC1 MUX", "AMIC");
        alsa_cset(ctl, "ADC2 MUX", "INP2");
        alsa_cset(ctl, "ADC2 Volume", "3");
    } else {
        alsa_cset(ctl, "DEC1 MUX", "ADC1");
        alsa_cset(ctl, "CIC1 MUX", "AMIC");
        alsa_cset(ctl, "ADC1 Volume", "3");
    }
    alsa_cset(ctl, "TX1 Digital Volume", "88");
    alsa_cset(ctl, "TX1 HPF Cutoff", "150Hz");
    alsa_cset(ctl, "TX1 HPF Switch", "1");
}

static void call_audio_set(int route) {
    snd_ctl_t *ctl = NULL;
    if (snd_ctl_open(&ctl, VOICE_CARD, 0) < 0) {
        g_warning("snd_ctl_open(%s) failed", VOICE_CARD);
        ctl = NULL;
    }

    if (route == 0) {
        q6voice_close();
        call_muted = false;
        if (ctl) {
            bool hp = alsa_get_card_bool(ctl, "Headphone Jack");
            alsa_cset(ctl, "EAR_S", "ZERO");
            alsa_cset(ctl, "EAR PA Gain", "POS_1P5_DB");
            alsa_cset(ctl, "RX1 DCB Switch", "0");
            alsa_cset(ctl, "DEC1 MUX", "ZERO");
            alsa_cset(ctl, "ADC2 MUX", "ZERO");
            alsa_cset(ctl, "ADC1 Volume", "0");
            alsa_cset(ctl, "ADC2 Volume", "0");
            alsa_cset(ctl, "TX1 Digital Volume", "84");
            alsa_cset(ctl, "TX1 HPF Cutoff", "4Hz");
            if (hp) {
                const char *off_cmd[] = { "/usr/local/bin/aw87319", "off", NULL };
                run_sync_tool(off_cmd);
                alsa_cset(ctl, "LINEOUT Ext", "ZERO");
                alsa_cset(ctl, "LINEOUT", "ZERO");
                alsa_cset(ctl, "RX3 MIX1 INP1", "ZERO");
                alsa_cset(ctl, "RX3 DCB Switch", "0");
                alsa_cset(ctl, "RX1 MIX1 INP1", "RX1");
                alsa_cset(ctl, "RX2 MIX1 INP1", "RX2");
                alsa_cset(ctl, "RDAC2 MUX", "RX2");
                alsa_cset(ctl, "RX1 Digital Volume", "84");
                alsa_cset(ctl, "RX2 Digital Volume", "84");
                alsa_cset(ctl, "HPHL", "Switch");
                alsa_cset(ctl, "HPHR", "Switch");
            } else {
                alsa_cset(ctl, "HPHL", "ZERO");
                alsa_cset(ctl, "HPHR", "ZERO");
                alsa_cset(ctl, "RX1 MIX1 INP1", "ZERO");
                alsa_cset(ctl, "RX2 MIX1 INP1", "ZERO");
                alsa_cset(ctl, "SPK DAC Switch", "0");
                alsa_cset(ctl, "RX3 MIX1 INP1", "RX1");
                alsa_cset(ctl, "LINEOUT", "Switch");
                alsa_cset(ctl, "LINEOUT Ext", "Switch");
                alsa_cset(ctl, "RX3 Digital Volume", "84");
                alsa_cset(ctl, "RX3 DCB Cutoff", "75Hz");
                alsa_cset(ctl, "RX3 DCB Switch", "1");
                const char *on_cmd[] = { "/usr/local/bin/aw87319", "on", NULL };
                run_sync_tool(on_cmd);
            }
            snd_ctl_close(ctl);
        }
        call_audio_route = 0;
        g_message("call audio: off");
        return;
    }

    if (ctl) {
        /* Ensure DSP VoiceMMode1 mixers are wired */
        alsa_cset(ctl, "PRI_MI2S_RX Voice Mixer VoiceMMode1", "1");
        alsa_cset(ctl, "VoiceMMode1 Capture Mixer TERT_MI2S_TX", "1");

        char rx_buf[16];
        bool hp = alsa_get_card_bool(ctl, "Headphone Jack");

        if (route == 2) {
            snprintf(rx_buf, sizeof(rx_buf), "%d", call_spk_vol);
            alsa_cset(ctl, "SPK DAC Switch", "0");
            alsa_cset(ctl, "EAR_S", "ZERO");
            alsa_cset(ctl, "HPHL", "ZERO");
            alsa_cset(ctl, "HPHR", "ZERO");
            alsa_cset(ctl, "RX1 MIX1 INP1", "ZERO");
            alsa_cset(ctl, "RX2 MIX1 INP1", "ZERO");
            alsa_cset(ctl, "RX1 DCB Switch", "0");
            alsa_cset(ctl, "RX3 MIX1 INP1", "RX1");
            alsa_cset(ctl, "LINEOUT", "Switch");
            alsa_cset(ctl, "LINEOUT Ext", "Switch");
            alsa_cset(ctl, "RX3 Digital Volume", rx_buf);
            alsa_cset(ctl, "RX3 DCB Cutoff", "75Hz");
            alsa_cset(ctl, "RX3 DCB Switch", "1");
            const char *on_cmd[] = { "/usr/local/bin/aw87319", "on", NULL };
            run_sync_tool(on_cmd);
        } else if (hp) {
            const char *off_cmd[] = { "/usr/local/bin/aw87319", "off", NULL };
            run_sync_tool(off_cmd);
            snprintf(rx_buf, sizeof(rx_buf), "%d", call_rx_vol);
            alsa_cset(ctl, "EAR_S", "ZERO");
            alsa_cset(ctl, "LINEOUT Ext", "ZERO");
            alsa_cset(ctl, "LINEOUT", "ZERO");
            alsa_cset(ctl, "SPK DAC Switch", "0");
            alsa_cset(ctl, "RX3 MIX1 INP1", "ZERO");
            alsa_cset(ctl, "RX3 DCB Switch", "0");
            alsa_cset(ctl, "RX1 MIX1 INP1", "RX1");
            alsa_cset(ctl, "RX2 MIX1 INP1", "RX2");
            alsa_cset(ctl, "RDAC2 MUX", "RX2");
            alsa_cset(ctl, "RX1 Digital Volume", rx_buf);
            alsa_cset(ctl, "RX2 Digital Volume", rx_buf);
            alsa_cset(ctl, "HPHL", "Switch");
            alsa_cset(ctl, "HPHR", "Switch");
        } else {
            const char *off_cmd[] = { "/usr/local/bin/aw87319", "off", NULL };
            run_sync_tool(off_cmd);
            snprintf(rx_buf, sizeof(rx_buf), "%d", call_rx_vol);
            alsa_cset(ctl, "LINEOUT Ext", "ZERO");
            alsa_cset(ctl, "LINEOUT", "ZERO");
            alsa_cset(ctl, "SPK DAC Switch", "0");
            alsa_cset(ctl, "RX3 MIX1 INP1", "ZERO");
            alsa_cset(ctl, "RX3 DCB Switch", "0");
            alsa_cset(ctl, "HPHL", "ZERO");
            alsa_cset(ctl, "HPHR", "ZERO");
            alsa_cset(ctl, "RX2 MIX1 INP1", "ZERO");
            alsa_cset(ctl, "RX1 MIX1 INP1", "RX1");
            alsa_cset(ctl, "RDAC2 MUX", "RX1");
            alsa_cset(ctl, "EAR PA Gain", "POS_6_DB");
            alsa_cset(ctl, "EAR_S", "Switch");
            alsa_cset(ctl, "RX1 Digital Volume", rx_buf);
            alsa_cset(ctl, "RX1 DCB Cutoff", "150Hz");
            alsa_cset(ctl, "RX1 DCB Switch", "1");
        }

        apply_mic_routing(ctl);
        snd_ctl_close(ctl);
    }

    q6voice_open();
    call_audio_route = route;
    g_message("call audio: %s", route == 2 ? "speaker" : "earpiece");
}

static void call_mute_set(bool muted) {
    call_muted = muted;
    if (!call_audio_route) return;
    snd_ctl_t *ctl = NULL;
    if (snd_ctl_open(&ctl, VOICE_CARD, 0) == 0) {
        apply_mic_routing(ctl);
        snd_ctl_close(ctl);
    }
    g_message("call mute: %s", muted ? "on" : "off");
}

/* ---- Call Lifecycle ----------------------------------------------------- */

static void detach_active_call(void) {
    if (active_call) {
        if (call_state_sig) {
            g_signal_handler_disconnect(active_call, call_state_sig);
            call_state_sig = 0;
        }
        g_object_unref(active_call);
        active_call = NULL;
    }
}

static const char *call_state_to_str(MMCallState st) {
    switch (st) {
    case MM_CALL_STATE_DIALING:     return "dialing";
    case MM_CALL_STATE_RINGING_OUT: return "ringing";
    case MM_CALL_STATE_RINGING_IN:  return "incoming";
    case MM_CALL_STATE_ACTIVE:
    case MM_CALL_STATE_HELD:        return "active";
    default:                        return "";
    }
}

static void handle_call_terminated(MMCall *call, MMCallStateReason reason) {
    const gchar *num = mm_call_get_number(call);
    const gchar *path = mm_call_get_path(call);
    if (!num) num = cur_state.call_number;

    call_audio_set(0);

    if (reason == MM_CALL_STATE_REASON_REFUSED_OR_BUSY)
        snprintf(cur_state.call_result, sizeof(cur_state.call_result), "busy");
    else if (reason == MM_CALL_STATE_REASON_ERROR || reason == MM_CALL_STATE_REASON_AUDIO_SETUP_FAILED)
        snprintf(cur_state.call_result, sizeof(cur_state.call_result), "drop");
    else
        snprintf(cur_state.call_result, sizeof(cur_state.call_result), "ended");

    if (!fake_call && call_started_at > 0) {
        long dur = call_answered_at > 0 ? (long)(time(NULL) - call_answered_at) : 0;
        if (dur < 0) dur = 0;
        const char *ctype = !call_incoming ? "out" : call_answered_at ? "in" : "missed";
        log_tsv_line(CALL_LOG, "%s\t%ld\t%s\t%ld\n",
                     ctype, (long)(call_answered_at ? call_answered_at : call_started_at),
                     num && num[0] ? num : "unknown", dur);
        if (!strcmp(ctype, "missed") && num && num[0]) {
            char note[192];
            snprintf(note, sizeof(note), "notify Phone|Missed call|%s\n", num);
            tell_shell(note);
        }
    }

    cur_state.call[0] = '\0';
    cur_state.call_number[0] = '\0';
    call_started_at = 0;
    call_answered_at = 0;
    call_incoming = false;
    publish_status();
    tell_shell("call_screen end\n");

    if (mm_voice && path) {
        gchar *p_copy = g_strdup(path);
        mm_modem_voice_delete_call(mm_voice, p_copy, NULL, NULL, NULL);
        g_free(p_copy);
    }
    if (active_call == call)
        detach_active_call();
}

static void apply_call_state(MMCall *call, MMCallState new_st, MMCallStateReason reason) {
    if (new_st == MM_CALL_STATE_TERMINATED) {
        handle_call_terminated(call, reason);
        return;
    }

    const char *s = call_state_to_str(new_st);
    const gchar *num = mm_call_get_number(call);
    bool was_empty = (cur_state.call[0] == '\0');

    if (was_empty && s[0]) {
        cur_state.call_result[0] = '\0';
        call_started_at = time(NULL);
        call_answered_at = 0;
        call_incoming = (new_st == MM_CALL_STATE_RINGING_IN);
        call_muted = false;
    }

    snprintf(cur_state.call, sizeof(cur_state.call), "%s", s);
    if (num && num[0])
        snprintf(cur_state.call_number, sizeof(cur_state.call_number), "%.47s", num);

    if (new_st == MM_CALL_STATE_ACTIVE && !call_answered_at)
        call_answered_at = time(NULL);

    if (new_st == MM_CALL_STATE_RINGING_IN) {
        call_audio_set(0);
    } else if (new_st == MM_CALL_STATE_DIALING || new_st == MM_CALL_STATE_RINGING_OUT ||
               new_st == MM_CALL_STATE_ACTIVE) {
        if (!call_audio_route)
            call_audio_set(1);
    }

    publish_status();
    if (was_empty && s[0]) {
        tell_shell("screen on\n");
        tell_shell("call_screen\n");
    }
}

static void on_call_state_changed(MMCall *call, MMCallState old_st, MMCallState new_st,
                                  MMCallStateReason reason, gpointer user_data) {
    (void)old_st;
    (void)user_data;
    apply_call_state(call, new_st, reason);
}

static void attach_call_object(MMCall *call) {
    if (!call) return;
    MMCallState st = mm_call_get_state(call);
    if (st == MM_CALL_STATE_TERMINATED) {
        const gchar *path = mm_call_get_path(call);
        if (mm_voice && path)
            mm_modem_voice_delete_call(mm_voice, path, NULL, NULL, NULL);
        return;
    }
    if (active_call == call) return;
    detach_active_call();
    active_call = g_object_ref(call);
    call_state_sig = g_signal_connect(active_call, "state-changed",
                                      G_CALLBACK(on_call_state_changed), NULL);
    apply_call_state(active_call, st, mm_call_get_state_reason(active_call));
}

static void on_call_added(MMModemVoice *voice, const gchar *path, gpointer user_data) {
    (void)user_data;
    GList *calls = mm_modem_voice_list_calls_sync(voice, NULL, NULL);
    for (GList *l = calls; l; l = l->next) {
        MMCall *c = MM_CALL(l->data);
        if (!g_strcmp0(mm_call_get_path(c), path)) {
            attach_call_object(c);
            break;
        }
    }
    g_list_free_full(calls, g_object_unref);
}

static void on_call_deleted(MMModemVoice *voice, const gchar *path, gpointer user_data) {
    (void)voice;
    (void)user_data;
    if (active_call && !g_strcmp0(mm_call_get_path(active_call), path)) {
        call_audio_set(0);
        cur_state.call[0] = '\0';
        cur_state.call_number[0] = '\0';
        call_started_at = 0;
        call_answered_at = 0;
        call_incoming = false;
        detach_active_call();
        publish_status();
        tell_shell("call_screen end\n");
    }
}

/* ---- SMS Handling ------------------------------------------------------- */

static void process_sms_obj(MMSms *sms) {
    if (!sms) return;
    if (mm_sms_get_state(sms) != MM_SMS_STATE_RECEIVED) return;

    const gchar *num = mm_sms_get_number(sms);
    const gchar *text = mm_sms_get_text(sms);
    const gchar *path = mm_sms_get_path(sms);
    if (!text) text = "";
    if (!num) num = "unknown";

    char escaped[1536];
    escape_text(text, escaped, sizeof(escaped));
    log_tsv_line(SMS_LOG, "in\t%ld\t%s\t%s\n", (long)time(NULL), num, escaped);

    char note[512];
    char clean_t[256];
    size_t j = 0;
    for (size_t i = 0; text[i] && j + 1 < sizeof(clean_t); i++) {
        clean_t[j++] = (text[i] == '\n' || text[i] == '\r' || text[i] == '|') ? ' ' : text[i];
    }
    clean_t[j] = '\0';
    snprintf(note, sizeof(note), "notify Messages|%s|%s\n", num, clean_t);
    tell_shell(note);

    if (mm_msg && path)
        mm_modem_messaging_delete(mm_msg, path, NULL, NULL, NULL);
}

static void on_sms_added(MMModemMessaging *messaging, const gchar *path, gboolean received,
                         gpointer user_data) {
    (void)user_data;
    if (!received) return;
    GList *list = mm_modem_messaging_list_sync(messaging, NULL, NULL);
    for (GList *l = list; l; l = l->next) {
        MMSms *s = MM_SMS(l->data);
        if (!g_strcmp0(mm_sms_get_path(s), path)) {
            process_sms_obj(s);
            break;
        }
    }
    g_list_free_full(list, g_object_unref);
}

static void send_sms_cmd(const char *number, const char *text) {
    if (!mm_msg || !number[0] || !text[0]) {
        log_tsv_line(SMS_LOG, "out\t%ld\t%s\tfailed\n", (long)time(NULL), number[0] ? number : "unknown");
        return;
    }
    MMSmsProperties *props = mm_sms_properties_new();
    mm_sms_properties_set_number(props, number);
    mm_sms_properties_set_text(props, text);

    GError *err = NULL;
    MMSms *sms = mm_modem_messaging_create_sync(mm_msg, props, NULL, &err);
    g_object_unref(props);
    if (!sms) {
        g_warning("sms create failed: %s", err ? err->message : "unknown");
        g_clear_error(&err);
        log_tsv_line(SMS_LOG, "out\t%ld\t%s\tfailed\n", (long)time(NULL), number);
        return;
    }
    gboolean ok = mm_sms_send_sync(sms, NULL, &err);
    if (!ok) {
        g_warning("sms send failed: %s", err ? err->message : "unknown");
        g_clear_error(&err);
    }
    const gchar *spath = mm_sms_get_path(sms);
    if (spath) mm_modem_messaging_delete(mm_msg, spath, NULL, NULL, NULL);
    g_object_unref(sms);

    char escaped[1536];
    escape_text(text, escaped, sizeof(escaped));
    log_tsv_line(SMS_LOG, "out\t%ld\t%s\t%s\n", (long)time(NULL), number, ok ? escaped : "failed");
}

/* ---- Modem State & Object Lifecycle ------------------------------------- */

static const char *map_tech(MMModemAccessTechnology tech_bits) {
    if (tech_bits & (MM_MODEM_ACCESS_TECHNOLOGY_5GNR | MM_MODEM_ACCESS_TECHNOLOGY_LTE))
        return "4G";
    if (tech_bits & (MM_MODEM_ACCESS_TECHNOLOGY_HSPA_PLUS | MM_MODEM_ACCESS_TECHNOLOGY_HSDPA |
                     MM_MODEM_ACCESS_TECHNOLOGY_HSUPA | MM_MODEM_ACCESS_TECHNOLOGY_HSPA))
        return (tech_bits & MM_MODEM_ACCESS_TECHNOLOGY_HSPA_PLUS) ? "H+" : "H";
    if (tech_bits & MM_MODEM_ACCESS_TECHNOLOGY_UMTS)
        return "3G";
    if (tech_bits & MM_MODEM_ACCESS_TECHNOLOGY_EDGE)
        return "E";
    if (tech_bits & (MM_MODEM_ACCESS_TECHNOLOGY_GPRS | MM_MODEM_ACCESS_TECHNOLOGY_GSM |
                     MM_MODEM_ACCESS_TECHNOLOGY_GSM_COMPACT))
        return "G";
    return "";
}

static const char *map_reg(MMModem3gppRegistrationState reg) {
    switch (reg) {
    case MM_MODEM_3GPP_REGISTRATION_STATE_HOME:
    case MM_MODEM_3GPP_REGISTRATION_STATE_HOME_SMS_ONLY:
    case MM_MODEM_3GPP_REGISTRATION_STATE_HOME_CSFB_NOT_PREFERRED:
        return "home";
    case MM_MODEM_3GPP_REGISTRATION_STATE_ROAMING:
    case MM_MODEM_3GPP_REGISTRATION_STATE_ROAMING_SMS_ONLY:
    case MM_MODEM_3GPP_REGISTRATION_STATE_ROAMING_CSFB_NOT_PREFERRED:
        return "roaming";
    case MM_MODEM_3GPP_REGISTRATION_STATE_SEARCHING:
        return "searching";
    case MM_MODEM_3GPP_REGISTRATION_STATE_DENIED:
        return "denied";
    default:
        return "none";
    }
}

static void sync_modem_state(void) {
    if (!mm_modem) {
        snprintf(cur_state.sim, sizeof(cur_state.sim), "?");
        cur_state.operator[0] = '\0';
        cur_state.bars = -1;
        snprintf(cur_state.registered, sizeof(cur_state.registered), "none");
        cur_state.tech[0] = '\0';
        cur_state.airplane = airplane_wanted;
        cur_state.data = false;
        cur_state.ip[0] = '\0';
        publish_status();
        return;
    }

    MMModemState mstate = mm_modem_get_state(mm_modem);
    MMModemPowerState pstate = mm_modem_get_power_state(mm_modem);
    MMModemLock lock = mm_modem_get_unlock_required(mm_modem);

    if (mstate == MM_MODEM_STATE_FAILED && mm_modem_get_state_failed_reason(mm_modem) == MM_MODEM_STATE_FAILED_REASON_SIM_MISSING)
        snprintf(cur_state.sim, sizeof(cur_state.sim), "absent");
    else if (lock == MM_MODEM_LOCK_SIM_PIN)
        snprintf(cur_state.sim, sizeof(cur_state.sim), "pin");
    else if (lock == MM_MODEM_LOCK_SIM_PUK)
        snprintf(cur_state.sim, sizeof(cur_state.sim), "puk");
    else if (lock == MM_MODEM_LOCK_NONE || lock == MM_MODEM_LOCK_SIM_PIN2)
        snprintf(cur_state.sim, sizeof(cur_state.sim), "ready");
    else
        snprintf(cur_state.sim, sizeof(cur_state.sim), "error");

    gboolean recent = FALSE;
    guint pct = mm_modem_get_signal_quality(mm_modem, &recent);
    (void)recent;
    if (pct == 0 && mstate < MM_MODEM_STATE_ENABLED)
        cur_state.bars = -1;
    else if (pct >= 80) cur_state.bars = 5;
    else if (pct >= 60) cur_state.bars = 4;
    else if (pct >= 40) cur_state.bars = 3;
    else if (pct >= 20) cur_state.bars = 2;
    else if (pct > 0)   cur_state.bars = 1;
    else                cur_state.bars = 0;

    snprintf(cur_state.tech, sizeof(cur_state.tech), "%s",
             map_tech(mm_modem_get_access_technologies(mm_modem)));

    cur_state.airplane = (pstate == MM_MODEM_POWER_STATE_LOW || pstate == MM_MODEM_POWER_STATE_OFF) ||
                         (mstate == MM_MODEM_STATE_DISABLED && airplane_wanted);

    if (mm_3gpp) {
        const gchar *op = mm_modem_3gpp_get_operator_name(mm_3gpp);
        snprintf(cur_state.operator, sizeof(cur_state.operator), "%.63s", op ? op : "");
        snprintf(cur_state.registered, sizeof(cur_state.registered), "%s",
                 map_reg(mm_modem_3gpp_get_registration_state(mm_3gpp)));
        if (!strcmp(cur_state.registered, "home") || !strcmp(cur_state.registered, "roaming"))
            cur_state.airplane = false;
    }

    cur_state.data = (mstate == MM_MODEM_STATE_CONNECTED);
    cur_state.data_on = data_wanted;
    cur_state.data_held = data_wanted && (cur_state.wifi_bars >= 0);

    publish_status();
}

static void on_props_changed(GObject *obj, GParamSpec *pspec, gpointer user_data) {
    (void)obj;
    (void)pspec;
    (void)user_data;
    sync_modem_state();
}

static void detach_modem(void) {
    detach_active_call();
    if (mm_modem && modem_props_sig) { g_signal_handler_disconnect(mm_modem, modem_props_sig); modem_props_sig = 0; }
    if (mm_3gpp && gpp_props_sig) { g_signal_handler_disconnect(mm_3gpp, gpp_props_sig); gpp_props_sig = 0; }
    if (mm_voice && voice_added_sig) { g_signal_handler_disconnect(mm_voice, voice_added_sig); voice_added_sig = 0; }
    if (mm_voice && voice_deleted_sig) { g_signal_handler_disconnect(mm_voice, voice_deleted_sig); voice_deleted_sig = 0; }
    if (mm_msg && msg_added_sig) { g_signal_handler_disconnect(mm_msg, msg_added_sig); msg_added_sig = 0; }

    g_clear_object(&mm_simple);
    g_clear_object(&mm_msg);
    g_clear_object(&mm_voice);
    g_clear_object(&mm_3gpp);
    g_clear_object(&mm_modem);
    g_clear_object(&mm_obj);
}

static void attach_modem(MMObject *obj) {
    if (!obj || mm_obj == obj) return;
    detach_modem();

    mm_obj = g_object_ref(obj);
    mm_modem = mm_object_get_modem(obj);
    mm_3gpp = mm_object_get_modem_3gpp(obj);
    mm_voice = mm_object_get_modem_voice(obj);
    mm_msg = mm_object_get_modem_messaging(obj);
    mm_simple = mm_object_get_modem_simple(obj);

    if (mm_modem) {
        if (mm_modem_get_state(mm_modem) == MM_MODEM_STATE_DISABLED && !airplane_wanted) {
            mm_modem_enable(mm_modem, NULL, NULL, NULL);
        }
        modem_props_sig = g_signal_connect(mm_modem, "notify", G_CALLBACK(on_props_changed), NULL);
    }
    if (mm_3gpp) {
        gpp_props_sig = g_signal_connect(mm_3gpp, "notify", G_CALLBACK(on_props_changed), NULL);
    }
    if (mm_voice) {
        voice_added_sig = g_signal_connect(mm_voice, "call-added", G_CALLBACK(on_call_added), NULL);
        voice_deleted_sig = g_signal_connect(mm_voice, "call-deleted", G_CALLBACK(on_call_deleted), NULL);
        GList *calls = mm_modem_voice_list_calls_sync(mm_voice, NULL, NULL);
        for (GList *l = calls; l; l = l->next) {
            attach_call_object(MM_CALL(l->data));
        }
        g_list_free_full(calls, g_object_unref);
    }
    if (mm_msg) {
        msg_added_sig = g_signal_connect(mm_msg, "added", G_CALLBACK(on_sms_added), NULL);
        GList *msgs = mm_modem_messaging_list_sync(mm_msg, NULL, NULL);
        for (GList *l = msgs; l; l = l->next) {
            process_sms_obj(MM_SMS(l->data));
        }
        g_list_free_full(msgs, g_object_unref);
    }

    sync_modem_state();
}

static void on_object_added(GDBusObjectManager *mgr, GDBusObject *obj, gpointer user_data) {
    (void)mgr;
    (void)user_data;
    if (MM_IS_OBJECT(obj) && !mm_obj)
        attach_modem(MM_OBJECT(obj));
}

static void on_object_removed(GDBusObjectManager *mgr, GDBusObject *obj, gpointer user_data) {
    (void)mgr;
    (void)user_data;
    if (obj == G_DBUS_OBJECT(mm_obj)) {
        call_audio_set(0);
        cur_state.call[0] = '\0';
        cur_state.call_number[0] = '\0';
        detach_modem();
        sync_modem_state();
    }
}

static gboolean on_poll_timer(gpointer user_data) {
    (void)user_data;
    sync_modem_state();
    return G_SOURCE_CONTINUE;
}

static void reset_poll_timer(void) {
    if (poll_timer) g_source_remove(poll_timer);
    poll_timer = g_timeout_add_seconds(screen_off ? 60 : 15, on_poll_timer, NULL);
}

/* ---- Control Pipe Commands ---------------------------------------------- */

static gboolean on_fake_timeout(gpointer user_data) {
    (void)user_data;
    fake_timer = 0;
    if (fake_call) {
        fake_call = false;
        cur_state.call[0] = '\0';
        cur_state.call_number[0] = '\0';
        publish_status();
        tell_shell("call_screen end\n");
    }
    return G_SOURCE_REMOVE;
}

static void handle_ctl_line(char *l) {
    if (strncmp(l, "sms ", 4) && strncmp(l, "smse ", 5))
        g_message("asked: %.48s", l);

    if (!strcmp(l, "screen off") || !strcmp(l, "screen on")) {
        bool off = !strcmp(l, "screen off");
        if (off != screen_off) {
            screen_off = off;
            reset_poll_timer();
            if (!screen_off) sync_modem_state();
        }
        return;
    }

    if ((!strncmp(l, "fake_ring ", 10) || !strncmp(l, "fake_dial ", 10)) && !cur_state.call[0]) {
        fake_call = true;
        if (fake_timer) g_source_remove(fake_timer);
        fake_timer = g_timeout_add_seconds(120, on_fake_timeout, NULL);
        cur_state.call_result[0] = '\0';
        snprintf(cur_state.call, sizeof(cur_state.call), "%s",
                 !strncmp(l, "fake_ring ", 10) ? "incoming" : "dialing");
        snprintf(cur_state.call_number, sizeof(cur_state.call_number), "%.47s", l + 10);
        publish_status();
        tell_shell("screen on\n");
        tell_shell("call_screen\n");
        return;
    }
    if (fake_call) {
        if (!strcmp(l, "answer") || !strcmp(l, "fake_answer")) {
            snprintf(cur_state.call, sizeof(cur_state.call), "active");
            publish_status();
        } else if (!strcmp(l, "hangup") || !strcmp(l, "fake_end") ||
                   !strcmp(l, "fake_busy") || !strcmp(l, "fake_drop")) {
            if (!strcmp(l, "fake_busy")) snprintf(cur_state.call_result, sizeof(cur_state.call_result), "busy");
            else if (!strcmp(l, "fake_drop")) snprintf(cur_state.call_result, sizeof(cur_state.call_result), "drop");
            else snprintf(cur_state.call_result, sizeof(cur_state.call_result), "ended");
            cur_state.call[0] = '\0';
            cur_state.call_number[0] = '\0';
            fake_call = false;
            if (fake_timer) { g_source_remove(fake_timer); fake_timer = 0; }
            publish_status();
            tell_shell("call_screen end\n");
        }
        return;
    }
    if (!strncmp(l, "fake_", 5)) return;

    if (!strncmp(l, "call ", 5)) {
        char number[48];
        if (sscanf(l + 5, "%47[0-9+*#]", number) == 1 && !cur_state.call[0] && mm_voice) {
            MMCallProperties *props = mm_call_properties_new();
            mm_call_properties_set_number(props, number);
            GError *err = NULL;
            MMCall *call = mm_modem_voice_create_call_sync(mm_voice, props, NULL, &err);
            g_object_unref(props);
            if (!call) {
                g_warning("create_call(%s) failed: %s", number, err ? err->message : "unknown");
                g_clear_error(&err);
                snprintf(cur_state.call_result, sizeof(cur_state.call_result), "drop");
                publish_status();
                return;
            }
            cur_state.call_result[0] = '\0';
            snprintf(cur_state.call, sizeof(cur_state.call), "dialing");
            snprintf(cur_state.call_number, sizeof(cur_state.call_number), "%.47s", number);
            call_started_at = time(NULL);
            call_answered_at = 0;
            call_incoming = false;
            call_muted = false;
            attach_call_object(call);
            if (!mm_call_start_sync(call, NULL, &err)) {
                g_warning("mm_call_start(%s) failed: %s", number, err ? err->message : "unknown");
                g_clear_error(&err);
                mm_modem_voice_delete_call(mm_voice, mm_call_get_path(call), NULL, NULL, NULL);
                detach_active_call();
                call_audio_set(0);
                snprintf(cur_state.call_result, sizeof(cur_state.call_result), "drop");
                cur_state.call[0] = '\0';
                cur_state.call_number[0] = '\0';
                publish_status();
            } else {
                call_audio_set(1);
                publish_status();
            }
            g_object_unref(call);
        }
    } else if (!strcmp(l, "answer")) {
        if (active_call) {
            mm_call_accept(active_call, NULL, NULL, NULL);
            if (!strcmp(cur_state.call, "incoming")) {
                snprintf(cur_state.call, sizeof(cur_state.call), "active");
                call_answered_at = time(NULL);
            }
            call_audio_set(1);
            publish_status();
        }
    } else if (!strcmp(l, "hangup")) {
        call_audio_set(0);
        if (active_call)
            mm_call_hangup(active_call, NULL, NULL, NULL);
        else if (mm_voice)
            mm_modem_voice_hangup_all(mm_voice, NULL, NULL, NULL);
    } else if (!strncmp(l, "dtmf ", 5)) {
        char d = l[5];
        if (d && strchr("0123456789*#ABCD", d) && active_call) {
            char seq[2] = { d, '\0' };
            mm_call_send_dtmf(active_call, seq, NULL, NULL, NULL);
        }
    } else if (!strcmp(l, "speaker on") || !strcmp(l, "speaker off")) {
        if (call_audio_route || cur_state.call[0])
            call_audio_set(!strcmp(l, "speaker on") ? 2 : 1);
    } else if (!strcmp(l, "mute on") || !strcmp(l, "mute off")) {
        call_mute_set(!strcmp(l, "mute on"));
    } else if (!strncmp(l, "call_vol ", 9)) {
        int pct = atoi(l + 9);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        call_rx_vol = 64 + pct * 34 / 100;
        call_spk_vol = 64 + pct * 32 / 100;
        if (call_audio_route)
            call_audio_set(call_audio_route);
    } else if (!strcmp(l, "airplane on") || !strcmp(l, "airplane off")) {
        airplane_wanted = !strcmp(l, "airplane on");
        if (mm_modem) {
            if (airplane_wanted) {
                mm_modem_set_power_state(mm_modem, MM_MODEM_POWER_STATE_LOW, NULL, NULL, NULL);
            } else {
                mm_modem_set_power_state_sync(mm_modem, MM_MODEM_POWER_STATE_ON, NULL, NULL);
                mm_modem_enable(mm_modem, NULL, NULL, NULL);
            }
        }
        sync_modem_state();
    } else if (!strcmp(l, "data on") || !strcmp(l, "data off") || !strcmp(l, "apn")) {
        if (!strcmp(l, "data on")) data_wanted = true;
        else if (!strcmp(l, "data off")) data_wanted = false;
        if (mm_simple) {
            if (data_wanted && !cur_state.data_held) {
                char apn[96] = "";
                FILE *f = fopen(APN_FILE, "r");
                if (f) {
                    if (fgets(apn, sizeof(apn), f))
                        apn[strcspn(apn, "\r\n")] = '\0';
                    fclose(f);
                }
                if (apn[0]) {
                    MMSimpleConnectProperties *cp = mm_simple_connect_properties_new();
                    mm_simple_connect_properties_set_apn(cp, apn);
                    mm_modem_simple_connect(mm_simple, cp, NULL, NULL, NULL);
                    g_object_unref(cp);
                }
            } else {
                mm_modem_simple_disconnect(mm_simple, NULL, NULL, NULL, NULL);
            }
        }
        sync_modem_state();
    } else if (!strncmp(l, "sms ", 4) || !strncmp(l, "smse ", 5)) {
        bool escaped = (l[3] == 'e');
        char *body = l + (escaped ? 5 : 4);
        char number[48];
        int skip = 0;
        if (sscanf(body, "%47s %n", number, &skip) == 1 && skip > 0) {
            const char *in = body + skip;
            char text[1801];
            size_t o = 0;
            while (*in && o + 1 < sizeof(text)) {
                if (escaped && in[0] == '\\' && in[1]) {
                    in++;
                    text[o++] = (*in == 'n') ? '\n' : (*in == 't') ? '\t' : *in;
                    in++;
                } else {
                    text[o++] = *in++;
                }
            }
            text[o] = '\0';
            send_sms_cmd(number, text);
        }
    }
}

static gboolean on_ctl_readable(GIOChannel *source, GIOCondition cond, gpointer user_data) {
    (void)source;
    (void)cond;
    (void)user_data;
    static char buf[4096];
    static size_t used = 0;

    for (;;) {
        ssize_t n = read(ctl_fd, buf + used, sizeof(buf) - 1 - used);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }
        if (n == 0) break;
        used += (size_t)n;
        buf[used] = '\0';

        char *nl;
        char *cur = buf;
        while ((nl = strchr(cur, '\n')) != NULL) {
            *nl = '\0';
            if (cur[0]) handle_ctl_line(cur);
            cur = nl + 1;
        }
        size_t rem = (size_t)(buf + used - cur);
        if (rem > 0 && cur != buf) memmove(buf, cur, rem);
        used = rem;
        if (used >= sizeof(buf) - 1) used = 0;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean on_signal_quit(gpointer user_data) {
    (void)user_data;
    if (main_loop) g_main_loop_quit(main_loop);
    return G_SOURCE_REMOVE;
}

int main(void) {
    ensure_dir_mode(STATUS_DIR, 0755);
    ensure_dir_mode(STATE_DIR, 0755);
    ensure_dir_mode(SMS_DIR, 0755);

    unlink(CTL_PATH);
    if (mkfifo(CTL_PATH, 0666) == 0)
        chmod(CTL_PATH, 0666);
    ctl_fd = open(CTL_PATH, O_RDWR | O_NONBLOCK | O_CLOEXEC);

    main_loop = g_main_loop_new(NULL, FALSE);

    if (ctl_fd >= 0) {
        ctl_chan = g_io_channel_unix_new(ctl_fd);
        ctl_watch = g_io_add_watch(ctl_chan, G_IO_IN, on_ctl_readable, NULL);
    }

    g_unix_signal_add(SIGTERM, on_signal_quit, NULL);
    g_unix_signal_add(SIGINT, on_signal_quit, NULL);

    GError *err = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    if (!bus) {
        g_warning("system D-Bus unavailable: %s", err ? err->message : "unknown");
        g_clear_error(&err);
    } else {
        mm_mgr = mm_manager_new_sync(bus, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_NONE, NULL, &err);
        if (!mm_mgr) {
            g_warning("MMManager init failed: %s", err ? err->message : "unknown");
            g_clear_error(&err);
        } else {
            g_signal_connect(mm_mgr, "object-added", G_CALLBACK(on_object_added), NULL);
            g_signal_connect(mm_mgr, "object-removed", G_CALLBACK(on_object_removed), NULL);
            GList *objs = g_dbus_object_manager_get_objects(G_DBUS_OBJECT_MANAGER(mm_mgr));
            for (GList *l = objs; l; l = l->next) {
                if (MM_IS_OBJECT(l->data)) {
                    attach_modem(MM_OBJECT(l->data));
                    break;
                }
            }
            g_list_free_full(objs, g_object_unref);
        }
        g_object_unref(bus);
    }

    sync_modem_state();
    reset_poll_timer();
    g_message("ztoscorenetworkingd-mm: up");

    g_main_loop_run(main_loop);

    call_audio_set(0);
    detach_modem();
    if (poll_timer) g_source_remove(poll_timer);
    if (fake_timer) g_source_remove(fake_timer);
    if (ctl_watch) g_source_remove(ctl_watch);
    if (ctl_chan) g_io_channel_unref(ctl_chan);
    if (ctl_fd >= 0) close(ctl_fd);
    g_clear_object(&mm_mgr);
    g_main_loop_unref(main_loop);
    return 0;
}
