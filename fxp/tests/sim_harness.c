/* Portable Windows host HAL + ctypes simulator harness for FXP V2.0 Exokernel. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <direct.h>
#include <windows.h>

#include "../include/fxp_sdk.h"
#include "../host/fxp_gfx.h"
#include "../dsp/fxp_dsp.h"
#include "../sdk_lib/fxp_tlsf.h"

#ifdef _WIN32
#define FXP_EXPORT __declspec(dllexport)
#else
#define FXP_EXPORT
#endif

enum {
    SIM_TX_CAP   = 5000000u,
    SIM_RX_SLOTS = 16u,
    SIM_IN_CAP   = 64u,
    SIM_MAX_FLGS = 16u,
    SIM_MAX_SEMS = 16u,
    SIM_MAX_TSKS = 8u,
};

struct sim_rx_slot {
    uint32_t count;
    uint32_t first_sample;
    uint32_t irq_us;
    int16_t  pcm[2000];
};

struct sim_flg {
    CRITICAL_SECTION cs;
    CONDITION_VARIABLE cv;
    uint32_t ptn;
    int used;
};

struct sim_task {
    HANDLE th;
    void (*fn)(void *);
    void *arg;
    int used;
    volatile long running;
};

struct sim_state {
    uint8_t  main_vram[0x107000u]; /* DISPLAY after its minimum 64 KiB plugin slot */
    uint8_t  extra_vram[272u * 1024u];
    uint8_t  fast_sram[208u * 1024u];
    struct fxp_mem_span spans[3];

    uint16_t fb_a[FXP_SCREEN_W * FXP_SCREEN_H];
    uint16_t fb_b[FXP_SCREEN_W * FXP_SCREEN_H];
    uint8_t  back_idx;
    uint32_t flip_count;
    uint8_t  last_presented_id;

    struct fxp_v2_ctx ctx;
    char     sd_root[512];
    volatile uint32_t sim_ms;
    uint64_t utc_base_us;
    int32_t  utc_adj_ms;
    struct fxp_radio_state radio;

    CRITICAL_SECTION io_cs;
    struct fxp_input_event in_q[SIM_IN_CAP];
    uint32_t in_wr, in_rd;
    uint32_t key_passthrough_mask;
    uint8_t  dial_passthrough_mask;
    uint32_t forward_key_count;
    uint16_t last_forwarded_key;
    uint32_t beep_count;
    uint8_t  last_beep_tone;

    uint32_t sample_rate_hz;
    uint32_t rx_total_samples;
    uint8_t  rx_enabled;
    int      rx_flgid;
    uint32_t rx_flgbit;
    struct sim_rx_slot rx_slots[SIM_RX_SLOTS];
    uint32_t rx_wr, rx_rd;

    int      tx_state;
    uint32_t tx_rem_ms;
    int      tx_flgid;
    uint32_t tx_flgbit;
    size_t   tx_total_samples;
    uint32_t tx_begin_count;
    uint32_t tx_key_delay_ms, tx_ready_ms, tx_last_ms;
    uint32_t tx_end_count, tx_abort_count, tx_underruns;
    size_t tx_queued;
    int tx_closing;
    int16_t  tx_capture[SIM_TX_CAP];

    struct fxp_swr_status swr;

    struct sim_flg  flgs[SIM_MAX_FLGS];
    HANDLE          sems[SIM_MAX_SEMS];
    struct sim_task tasks[SIM_MAX_TSKS];

    HMODULE loaded_dll;
    HANDLE  plugin_thread;
    volatile long plugin_exit_req;
    volatile int  plugin_rc;
};

static struct sim_state G;

static void map_sd_path(const char *sd_path, char *host_out, size_t cap)
{
    const char *prefix = "I:\\FTX-1";
    size_t plen = strlen(prefix);
    if (sd_path && _strnicmp(sd_path, prefix, plen) == 0) {
        const char *rel = sd_path + plen;
        if (*rel == '\\' || *rel == '/') ++rel;
        snprintf(host_out, cap, "%s/%s", G.sd_root, rel);
    } else {
        snprintf(host_out, cap, "%s/%s", G.sd_root, sd_path ? sd_path : "");
    }
    for (char *p = host_out; *p; ++p)
        if (*p == '\\') *p = '/';
}

static void mkdir_recursive(const char *dir)
{
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            _mkdir(tmp);
            *p = '/';
        }
    }
    _mkdir(tmp);
}

static void ensure_parent_dir(const char *file_path)
{
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", file_path);
    char *slash = strrchr(tmp, '/');
    if (slash) {
        *slash = '\0';
        mkdir_recursive(tmp);
    }
}

/* ---- V2.0 Kernel Implementations ---------------------------------------- */

static void sim_pump(void)
{
    if (!G.tx_key_delay_ms)
        return;
    if (G.tx_state == FXP_TX_STATE_REQUESTING && G.sim_ms >= G.tx_ready_ms) {
        G.tx_state = FXP_TX_STATE_KEYED;
        G.radio.is_tx = 1u;
        G.tx_last_ms = G.sim_ms;
    }
    if (G.tx_state != FXP_TX_STATE_KEYED)
        return;
    size_t played = (size_t)(G.sim_ms - G.tx_last_ms) * G.sample_rate_hz / 1000u;
    G.tx_last_ms = G.sim_ms;
    if (played > G.tx_queued && G.tx_queued && !G.tx_closing)
        ++G.tx_underruns;
    G.tx_queued = played < G.tx_queued ? G.tx_queued - played : 0u;
    if (G.tx_closing && !G.tx_queued) {
        G.tx_state = FXP_TX_STATE_IDLE;
        G.radio.is_tx = 0u;
    }
}
static int  sim_exit_requested(void) { return (int)InterlockedCompareExchange(&G.plugin_exit_req, 0, 0); }

static int sim_acquire_back(struct fxp_fb_buf *out, int wait_vsync)
{
    (void)wait_vsync;
    if (!out) return -1;
    out->surf.pixels = G.back_idx ? G.fb_b : G.fb_a;
    out->surf.width = FXP_SCREEN_W;
    out->surf.height = FXP_SCREEN_H;
    out->surf.stride_px = FXP_SCREEN_W;
    out->surf.format = FXP_FMT_RGB565;
    out->surf.flags = 0u;
    out->buffer_id = G.back_idx;
    return 0;
}

static void sim_present(void)
{
    G.last_presented_id = G.back_idx;
    G.back_idx ^= 1u;
    G.flip_count++;
}

static DWORD WINAPI sim_task_tramp(LPVOID param)
{
    struct sim_task *t = (struct sim_task *)param;
    if (t->fn) t->fn(t->arg);
    InterlockedExchange(&t->running, 0);
    return 0;
}

static int sim_task_create(void (*entry)(void *), void *arg, void *stack, size_t stack_bytes, int prio, const char *name)
{
    (void)stack; (void)stack_bytes; (void)prio; (void)name;
    if (!entry) return -1;
    for (int i = 0; i < (int)SIM_MAX_TSKS; ++i) {
        if (!G.tasks[i].used) {
            G.tasks[i].used = 1;
            G.tasks[i].fn = entry;
            G.tasks[i].arg = arg;
            InterlockedExchange(&G.tasks[i].running, 1);
            G.tasks[i].th = CreateThread(NULL, 0, sim_task_tramp, &G.tasks[i], 0, NULL);
            if (!G.tasks[i].th) {
                G.tasks[i].used = 0;
                InterlockedExchange(&G.tasks[i].running, 0);
                return -1;
            }
            return i;
        }
    }
    return -1;
}

static int sim_task_join(int handle, uint32_t timeout_ms)
{
    if (handle < 0 || handle >= (int)SIM_MAX_TSKS || !G.tasks[handle].used) return -1;
    DWORD r = WaitForSingleObject(G.tasks[handle].th, timeout_ms == FXP_WAIT_FOREVER ? INFINITE : timeout_ms);
    if (r != WAIT_OBJECT_0) return -1;
    CloseHandle(G.tasks[handle].th);
    G.tasks[handle].th = NULL;
    G.tasks[handle].used = 0;
    return 0;
}

static void sim_delay_ms(uint32_t ms) { Sleep(ms > 20u ? 20u : (ms ? ms : 1u)); }
static void sim_yield(void) { SwitchToThread(); }

static int sim_flg_create(void)
{
    for (int i = 0; i < (int)SIM_MAX_FLGS; ++i) {
        if (!G.flgs[i].used) {
            InitializeCriticalSection(&G.flgs[i].cs);
            InitializeConditionVariable(&G.flgs[i].cv);
            G.flgs[i].ptn = 0u;
            G.flgs[i].used = 1;
            return i + 1;
        }
    }
    return -1;
}

static void sim_flg_delete(int flgid)
{
    int idx = flgid - 1;
    if (idx >= 0 && idx < (int)SIM_MAX_FLGS && G.flgs[idx].used) {
        DeleteCriticalSection(&G.flgs[idx].cs);
        G.flgs[idx].used = 0;
    }
}

static int sim_flg_set(int flgid, uint32_t bits)
{
    int idx = flgid - 1;
    if (idx < 0 || idx >= (int)SIM_MAX_FLGS || !G.flgs[idx].used) return -1;
    EnterCriticalSection(&G.flgs[idx].cs);
    G.flgs[idx].ptn |= bits;
    WakeAllConditionVariable(&G.flgs[idx].cv);
    LeaveCriticalSection(&G.flgs[idx].cs);
    return 0;
}

static int sim_flg_clear(int flgid, uint32_t mask)
{
    int idx = flgid - 1;
    if (idx < 0 || idx >= (int)SIM_MAX_FLGS || !G.flgs[idx].used) return -1;
    EnterCriticalSection(&G.flgs[idx].cs);
    G.flgs[idx].ptn &= mask;
    LeaveCriticalSection(&G.flgs[idx].cs);
    return 0;
}

static int sim_flg_wait(int flgid, uint32_t pattern, uint32_t mode, uint32_t *out_ptn, uint32_t timeout_ms)
{
    int idx = flgid - 1;
    if (idx < 0 || idx >= (int)SIM_MAX_FLGS || !G.flgs[idx].used) return -1;
    EnterCriticalSection(&G.flgs[idx].cs);
    int is_and = (mode & FXP_FLG_WAIT_AND) != 0u;
    DWORD rem = (timeout_ms == FXP_WAIT_FOREVER) ? INFINITE : timeout_ms;
    while (!(is_and ? ((G.flgs[idx].ptn & pattern) == pattern) : ((G.flgs[idx].ptn & pattern) != 0u))) {
        if (!SleepConditionVariableCS(&G.flgs[idx].cv, &G.flgs[idx].cs, rem)) {
            LeaveCriticalSection(&G.flgs[idx].cs);
            return -50; /* E_TMOUT */
        }
    }
    if (out_ptn) *out_ptn = G.flgs[idx].ptn;
    if (mode & FXP_FLG_WAIT_CLR) G.flgs[idx].ptn = 0u;
    LeaveCriticalSection(&G.flgs[idx].cs);
    return 0;
}

static int sim_sem_create(int init_cnt, int max_cnt)
{
    for (int i = 0; i < (int)SIM_MAX_SEMS; ++i) {
        if (!G.sems[i]) {
            G.sems[i] = CreateSemaphoreA(NULL, init_cnt, max_cnt > 0 ? max_cnt : 1, NULL);
            return G.sems[i] ? (i + 1) : -1;
        }
    }
    return -1;
}

static void sim_sem_delete(int semid)
{
    int idx = semid - 1;
    if (idx >= 0 && idx < (int)SIM_MAX_SEMS && G.sems[idx]) {
        CloseHandle(G.sems[idx]);
        G.sems[idx] = NULL;
    }
}

static int sim_sem_wait(int semid, uint32_t timeout_ms)
{
    int idx = semid - 1;
    if (idx < 0 || idx >= (int)SIM_MAX_SEMS || !G.sems[idx]) return -1;
    return WaitForSingleObject(G.sems[idx], timeout_ms == FXP_WAIT_FOREVER ? INFINITE : timeout_ms) == WAIT_OBJECT_0 ? 0 : -1;
}

static int sim_sem_signal(int semid)
{
    int idx = semid - 1;
    if (idx < 0 || idx >= (int)SIM_MAX_SEMS || !G.sems[idx]) return -1;
    return ReleaseSemaphore(G.sems[idx], 1, NULL) ? 0 : -1;
}

static uint32_t sim_now_ms(void) { return G.sim_ms; }
static uint32_t sim_now_us(void) { return G.sim_ms * 1000u; }

static int sim_get_utc_sync(struct fxp_time_sync *out)
{
    if (!out) return -1;
    out->utc_us = G.utc_base_us + (uint64_t)G.sim_ms * 1000ull + (int64_t)G.utc_adj_ms * 1000ll;
    out->mono_us = G.sim_ms * 1000u;
    out->drift_ppb = 0;
    out->source = 1u;
    out->locked = 1u;
    return 0;
}

static int sim_adjust_utc_ms(int32_t delta_ms) { G.utc_adj_ms += delta_ms; return 0; }

static int sim_input_poll(struct fxp_input_event *out)
{
    if (!out) return 0;
    EnterCriticalSection(&G.io_cs);
    if (G.in_rd == G.in_wr) {
        LeaveCriticalSection(&G.io_cs);
        return 0;
    }
    *out = G.in_q[G.in_rd % SIM_IN_CAP];
    G.in_rd++;
    LeaveCriticalSection(&G.io_cs);
    return 1;
}

static void sim_set_key_pt(uint16_t key_code, int pt)
{
    if (key_code >= FXP_KEY_GM && (uint32_t)(key_code - FXP_KEY_GM) < 32u) {
        uint32_t bit = 1u << (key_code - FXP_KEY_GM);
        if (pt) G.key_passthrough_mask |= bit;
        else    G.key_passthrough_mask &= ~bit;
    }
}

static void sim_forward_key(uint16_t key_code, uint8_t action)
{
    (void)action;
    G.forward_key_count++;
    G.last_forwarded_key = key_code;
}

static void sim_set_dial_pt(uint8_t dial_id, int pt)
{
    if (dial_id < FXP_DIAL_COUNT) {
        if (pt) G.dial_passthrough_mask |= (uint8_t)(1u << dial_id);
        else    G.dial_passthrough_mask &= (uint8_t)~(1u << dial_id);
    }
}

static void sim_beep(uint8_t tone) { G.beep_count++; G.last_beep_tone = tone; }

static int sim_audio_set_rate(uint32_t hz) { G.sample_rate_hz = hz; return 0; }

static void sim_audio_rx_enable(int en, int flgid, uint32_t bit)
{
    G.rx_flgid = flgid;
    G.rx_flgbit = bit ? bit : 1u;
    G.rx_enabled = en ? 1u : 0u;
}

static size_t sim_audio_rx_read(int16_t *pcm, size_t max_n, uint32_t *fs_out, uint32_t *irq_out)
{
    EnterCriticalSection(&G.io_cs);
    if (G.rx_rd == G.rx_wr) {
        LeaveCriticalSection(&G.io_cs);
        return 0u;
    }
    struct sim_rx_slot *s = &G.rx_slots[G.rx_rd % SIM_RX_SLOTS];
    size_t n = s->count > max_n ? max_n : s->count;
    memcpy(pcm, s->pcm, n * sizeof(int16_t));
    if (fs_out) *fs_out = s->first_sample;
    if (irq_out) *irq_out = s->irq_us;
    G.rx_rd++;
    LeaveCriticalSection(&G.io_cs);
    return n;
}

static int sim_audio_tx_available(void)
{
    uint8_t m = G.radio.mode;
    return G.tx_state == FXP_TX_STATE_IDLE &&
           (m == FXP_MODE_LSB || m == FXP_MODE_USB || m == FXP_MODE_DATA_L || m == FXP_MODE_DATA_U);
}

static int sim_audio_tx_start(const struct fxp_tx_params *p, int flgid, uint32_t bit)
{
    if (!sim_audio_tx_available()) return -1;
    G.tx_state = G.tx_key_delay_ms ? FXP_TX_STATE_REQUESTING : FXP_TX_STATE_KEYED;
    G.tx_ready_ms = G.sim_ms + G.tx_key_delay_ms;
    G.tx_queued = 0u;
    G.tx_closing = 0;
    G.tx_rem_ms = (p && p->max_lease_ms) ? p->max_lease_ms : 15000u;
    G.tx_flgid = flgid;
    G.tx_flgbit = bit ? bit : 2u;
    G.tx_total_samples = 0u;
    G.tx_begin_count++;
    G.radio.is_tx = G.tx_key_delay_ms ? 0u : 1u;
    if (flgid > 0) sim_flg_set(flgid, G.tx_flgbit);
    return 0;
}

static size_t sim_audio_tx_space(void)
{
    if (G.tx_state != FXP_TX_STATE_KEYED || G.tx_closing) return 0u;
    return (G.tx_total_samples < SIM_TX_CAP) ? (G.tx_key_delay_ms ? 6400u - G.tx_queued : 4096u) : 0u;
}

static size_t sim_audio_tx_write(const int16_t *pcm, size_t n)
{
    if (G.tx_state != FXP_TX_STATE_KEYED || !pcm) return 0u;
    size_t space = SIM_TX_CAP - G.tx_total_samples;
    if (G.tx_key_delay_ms) {
        size_t ring_space = sim_audio_tx_space();
        if (space > ring_space) space = ring_space;
        if (G.tx_total_samples < 2400u && space > 257u) space = 257u;
        if (space < n) n = space;
        G.tx_queued += n;
    }
    if (n > space) n = space;
    memcpy(G.tx_capture + G.tx_total_samples, pcm, n * sizeof(int16_t));
    G.tx_total_samples += n;
    return n;
}

static int sim_audio_tx_end(void)
{
    ++G.tx_end_count;
    if (G.tx_key_delay_ms)
        G.tx_closing = 1;
    else {
        G.tx_state = FXP_TX_STATE_IDLE;
        G.radio.is_tx = 0u;
    }
    return 0;
}

static void sim_audio_tx_abort(void)
{
    ++G.tx_abort_count;
    G.tx_queued = 0u;
    G.tx_state = FXP_TX_STATE_IDLE;
    G.radio.is_tx = 0u;
}
static int  sim_audio_tx_state(void) { return G.tx_state; }

static void sim_audio_info(struct fxp_audio_info *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->sample_rate_hz = G.sample_rate_hz;
    out->rx_total_samples = G.rx_total_samples;
    out->tx_underruns = G.tx_underruns;
}

static void sim_radio_get(struct fxp_radio_state *out) { if (out) *out = G.radio; }
static int  sim_radio_freq(uint8_t vfo, uint64_t hz)
{
    if (vfo == 0u) G.radio.vfo_a_hz = hz; else G.radio.vfo_b_hz = hz;
    G.radio.tx_vfo_hz = G.radio.split_enabled ? G.radio.vfo_b_hz : G.radio.vfo_a_hz;
    return 0;
}
static int  sim_radio_mode(uint8_t vfo, uint8_t m) { (void)vfo; G.radio.mode = m; return 0; }
static int  sim_radio_filter(uint16_t hz) { G.radio.filter_hz = hz; return 0; }
static int  sim_radio_pwr(uint16_t dw) { G.radio.tx_power_deciwatts = dw; return 0; }
static int  sim_radio_split(int en, uint64_t hz) { G.radio.split_enabled = en ? 1u : 0u; G.radio.vfo_b_hz = hz; return 0; }
static int  sim_cw_key(int down, uint8_t wpm) { G.radio.is_tx = down ? 1u : 0u; if (wpm) G.radio.cw_wpm = wpm; return 0; }
static int  sim_cw_send(const char *s, uint8_t wpm) { (void)s; if (wpm) G.radio.cw_wpm = wpm; return 0; }
static void sim_cw_abort(void) { G.radio.is_tx = 0u; }
static int  sim_swr_open(uint8_t sp) { G.swr.hw_open = 1u; G.swr.span_idx = sp; return 0; }
static int  sim_swr_start(uint8_t sp) { G.swr.span_idx = sp; G.swr.state = 1u; return 0; }
static int  sim_swr_stop(void) { G.swr.state = 0u; return 0; }
static int  sim_swr_close(void) { G.swr.hw_open = 0u; G.swr.state = 0u; return 0; }
static int  sim_swr_poll(struct fxp_swr_status *out) { if (out) *out = G.swr; return 0; }

static void *sim_fopen(const char *p, const char *m)
{
    char hp[512];
    map_sd_path(p, hp, sizeof(hp));
    if (m && (m[0] == 'w' || m[0] == 'a')) ensure_parent_dir(hp);
    return fopen(hp, m);
}
static size_t sim_fread(void *p, size_t n, void *f) { return fread(p, 1, n, (FILE *)f); }
static size_t sim_fwrite(const void *p, size_t n, void *f) { return fwrite(p, 1, n, (FILE *)f); }
static int    sim_fclose(void *f) { return fclose((FILE *)f); }
static int    sim_remove(const char *p) { char hp[512]; map_sd_path(p, hp, sizeof(hp)); return remove(hp); }
static int    sim_rename(const char *o, const char *n) { char ho[512], hn[512]; map_sd_path(o, ho, sizeof(ho)); map_sd_path(n, hn, sizeof(hn)); ensure_parent_dir(hn); remove(hn); return rename(ho, hn); }
static int    sim_mkdir(const char *d) { char hp[512]; map_sd_path(d, hp, sizeof(hp)); mkdir_recursive(hp); return 0; }
static int    sim_stat(const char *p, struct fxp_file_stat *out)
{
    char hp[512];
    map_sd_path(p, hp, sizeof(hp));
    struct _stat st;
    if (!out || _stat(hp, &st) != 0) return -1;
    memset(out, 0, sizeof(*out));
    out->exists = 1u;
    out->is_dir = (st.st_mode & _S_IFDIR) ? 1u : 0u;
    out->size = (uint32_t)st.st_size;
    return 0;
}
struct sim_dir { WIN32_FIND_DATAA fd; HANDLE h; int first; };
static void *sim_opendir(const char *d)
{
    char hp[512], pat[520];
    map_sd_path(d, hp, sizeof(hp));
    snprintf(pat, sizeof(pat), "%s/*", hp);
    struct sim_dir *sd = (struct sim_dir *)calloc(1, sizeof(*sd));
    if (!sd) return NULL;
    sd->h = FindFirstFileA(pat, &sd->fd);
    if (sd->h == INVALID_HANDLE_VALUE) { free(sd); return NULL; }
    sd->first = 1;
    return sd;
}
static int sim_readdir(void *dp, struct fxp_dir_entry *out)
{
    struct sim_dir *sd = (struct sim_dir *)dp;
    if (!sd || !out) return -1;
    for (;;) {
        if (!sd->first && !FindNextFileA(sd->h, &sd->fd)) return 0;
        sd->first = 0;
        if (strcmp(sd->fd.cFileName, ".") == 0 || strcmp(sd->fd.cFileName, "..") == 0) continue;
        memset(out, 0, sizeof(*out));
        snprintf(out->name, sizeof(out->name), "%s", sd->fd.cFileName);
        out->is_dir = (sd->fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1u : 0u;
        out->size = sd->fd.nFileSizeLow;
        return 1;
    }
}
static int sim_closedir(void *dp)
{
    struct sim_dir *sd = (struct sim_dir *)dp;
    if (!sd) return -1;
    FindClose(sd->h);
    free(sd);
    return 0;
}

/* ---- Exports ----------------------------------------------------------- */

FXP_EXPORT void sim_init(const char *sd_root)
{
    memset(&G, 0, sizeof(G));
    InitializeCriticalSection(&G.io_cs);
    snprintf(G.sd_root, sizeof(G.sd_root), "%s", sd_root ? sd_root : ".");
    G.utc_base_us = 1795867200000000ull;
    G.sample_rate_hz = 16000u;
    G.radio.vfo_a_hz = 14074000ull;
    G.radio.vfo_b_hz = 7074000ull;
    G.radio.tx_vfo_hz = 14074000ull;
    G.radio.mode = FXP_MODE_DATA_U;
    G.radio.filter_hz = 2400u;
    G.radio.af_vol = 40u;
    G.radio.swr_x100 = 110u;
    snprintf(G.radio.my_call, sizeof(G.radio.my_call), "BG5XYZ");

    G.spans[0] = (struct fxp_mem_span){ G.main_vram, sizeof(G.main_vram), FXP_MEM_MAIN_VRAM };
    G.spans[1] = (struct fxp_mem_span){ G.extra_vram, sizeof(G.extra_vram), FXP_MEM_EXTRA_VRAM };
    G.spans[2] = (struct fxp_mem_span){ G.fast_sram, sizeof(G.fast_sram), FXP_MEM_FAST_SRAM };

    struct fxp_v2_ctx *c = &G.ctx;
    c->abi_version = FXP_ABI_VERSION;
    c->struct_size = sizeof(*c);
    c->mem = G.spans;
    c->mem_count = 3u;
    c->pump = sim_pump;
    c->exit_requested = sim_exit_requested;

    c->gfx.acquire_back = sim_acquire_back;
    c->gfx.present = sim_present;
    fxp_gfx_bind_table(&c->gfx);
    fxp_dsp_bind_table(&c->dsp);

    c->rtos.task_create = sim_task_create;
    c->rtos.task_join   = sim_task_join;
    c->rtos.delay_ms    = sim_delay_ms;
    c->rtos.yield       = sim_yield;
    c->rtos.flg_create  = sim_flg_create;
    c->rtos.flg_delete  = sim_flg_delete;
    c->rtos.flg_set     = sim_flg_set;
    c->rtos.flg_clear   = sim_flg_clear;
    c->rtos.flg_wait    = sim_flg_wait;
    c->rtos.sem_create  = sim_sem_create;
    c->rtos.sem_delete  = sim_sem_delete;
    c->rtos.sem_wait    = sim_sem_wait;
    c->rtos.sem_signal  = sim_sem_signal;

    c->time.now_ms = sim_now_ms;
    c->time.now_us = sim_now_us;
    c->time.get_utc_sync = sim_get_utc_sync;
    c->time.adjust_utc_ms = sim_adjust_utc_ms;

    c->input.poll = sim_input_poll;
    c->input.set_key_passthrough = sim_set_key_pt;
    c->input.forward_key = sim_forward_key;
    c->input.set_dial_passthrough = sim_set_dial_pt;
    c->input.beep = sim_beep;

    c->audio.set_sample_rate = sim_audio_set_rate;
    c->audio.rx_enable = sim_audio_rx_enable;
    c->audio.rx_read = sim_audio_rx_read;
    c->audio.tx_available = sim_audio_tx_available;
    c->audio.tx_start = sim_audio_tx_start;
    c->audio.tx_space = sim_audio_tx_space;
    c->audio.tx_write = sim_audio_tx_write;
    c->audio.tx_end = sim_audio_tx_end;
    c->audio.tx_abort = sim_audio_tx_abort;
    c->audio.tx_state = sim_audio_tx_state;
    c->audio.get_stream_info = sim_audio_info;

    c->radio.get_state = sim_radio_get;
    c->radio.set_freq_hz = sim_radio_freq;
    c->radio.set_mode = sim_radio_mode;
    c->radio.set_filter_hz = sim_radio_filter;
    c->radio.set_tx_power_dw = sim_radio_pwr;
    c->radio.set_split_hz = sim_radio_split;
    c->radio.cw_key = sim_cw_key;
    c->radio.cw_send_text = sim_cw_send;
    c->radio.cw_abort = sim_cw_abort;
    c->radio.swr_open = sim_swr_open;
    c->radio.swr_start = sim_swr_start;
    c->radio.swr_stop = sim_swr_stop;
    c->radio.swr_close = sim_swr_close;
    c->radio.swr_poll = sim_swr_poll;

    c->fs.fopen = sim_fopen;
    c->fs.fread = sim_fread;
    c->fs.fwrite = sim_fwrite;
    c->fs.fclose = sim_fclose;
    c->fs.remove = sim_remove;
    c->fs.rename = sim_rename;
    c->fs.mkdir = sim_mkdir;
    c->fs.stat = sim_stat;
    c->fs.opendir = sim_opendir;
    c->fs.readdir = sim_readdir;
    c->fs.closedir = sim_closedir;
}

static DWORD WINAPI sim_plugin_runner(LPVOID param)
{
    const struct fxp_plugin_entry *e = (const struct fxp_plugin_entry *)param;
    G.plugin_rc = e->on_main(&G.ctx);
    return 0;
}

FXP_EXPORT int sim_start_plugin_dll(const char *dll_path)
{
    G.loaded_dll = LoadLibraryA(dll_path);
    if (!G.loaded_dll) return -1;
    const struct fxp_plugin_entry *e =
        (const struct fxp_plugin_entry *)GetProcAddress(G.loaded_dll, "fxp_plugin_entry");
    if (!e || e->abi_version != FXP_ABI_VERSION || !e->on_main) return -2;
    InterlockedExchange(&G.plugin_exit_req, 0);
    G.flip_count = 0u;
    G.plugin_thread = CreateThread(NULL, 0, sim_plugin_runner, (LPVOID)e, 0, NULL);
    return G.plugin_thread ? 0 : -3;
}

FXP_EXPORT int sim_stop_plugin(void)
{
    InterlockedExchange(&G.plugin_exit_req, 1);
    if (G.plugin_thread) {
        WaitForSingleObject(G.plugin_thread, 3000);
        CloseHandle(G.plugin_thread);
        G.plugin_thread = NULL;
    }
    if (G.loaded_dll) {
        FreeLibrary(G.loaded_dll);
        G.loaded_dll = NULL;
    }
    return G.plugin_rc;
}

FXP_EXPORT void sim_advance_ms(uint32_t dt_ms) { G.sim_ms += dt_ms; Sleep(dt_ms > 20u ? 20u : 5u); }

FXP_EXPORT void sim_push_pcm(const int16_t *pcm, int count)
{
    if (!pcm || count <= 0) return;
    EnterCriticalSection(&G.io_cs);
    G.rx_total_samples += (uint32_t)count;
    if (G.rx_enabled && (G.rx_wr - G.rx_rd) < SIM_RX_SLOTS) {
        struct sim_rx_slot *s = &G.rx_slots[G.rx_wr % SIM_RX_SLOTS];
        size_t n = (size_t)count > 2000u ? 2000u : (size_t)count;
        s->count = (uint32_t)n;
        s->first_sample = G.rx_total_samples - (uint32_t)count;
        s->irq_us = G.sim_ms * 1000u;
        memcpy(s->pcm, pcm, n * sizeof(int16_t));
        G.rx_wr++;
    }
    LeaveCriticalSection(&G.io_cs);
    if (G.rx_enabled && G.rx_flgid > 0)
        sim_flg_set(G.rx_flgid, G.rx_flgbit);
}

FXP_EXPORT void sim_touch(int x, int y, int action)
{
    EnterCriticalSection(&G.io_cs);
    if (G.in_wr - G.in_rd < SIM_IN_CAP) {
        struct fxp_input_event *e = &G.in_q[G.in_wr % SIM_IN_CAP];
        e->type = FXP_IN_TOUCH; e->action = (uint8_t)action; e->code = 0u;
        e->x = (int16_t)x; e->y = (int16_t)y; e->delta = 0;
        G.in_wr++;
    }
    LeaveCriticalSection(&G.io_cs);
}

FXP_EXPORT void sim_key(int code, int action)
{
    if (code >= FXP_KEY_GM && (uint32_t)(code - FXP_KEY_GM) < 32u &&
        ((G.key_passthrough_mask >> (code - FXP_KEY_GM)) & 1u)) {
        sim_forward_key((uint16_t)code, (uint8_t)action);
        return;
    }
    EnterCriticalSection(&G.io_cs);
    if (G.in_wr - G.in_rd < SIM_IN_CAP) {
        struct fxp_input_event *e = &G.in_q[G.in_wr % SIM_IN_CAP];
        e->type = FXP_IN_KEY; e->action = (uint8_t)action; e->code = (uint16_t)code;
        e->x = 0; e->y = 0; e->delta = 0;
        G.in_wr++;
    }
    LeaveCriticalSection(&G.io_cs);
}

FXP_EXPORT void sim_dial(int dial_id, int delta)
{
    EnterCriticalSection(&G.io_cs);
    if (G.in_wr - G.in_rd < SIM_IN_CAP) {
        struct fxp_input_event *e = &G.in_q[G.in_wr % SIM_IN_CAP];
        e->type = FXP_IN_DIAL; e->action = 0u; e->code = (uint16_t)dial_id;
        e->x = 0; e->y = 0; e->delta = (int16_t)delta;
        G.in_wr++;
    }
    LeaveCriticalSection(&G.io_cs);
}

FXP_EXPORT const uint16_t *sim_front_fb(void) { return G.last_presented_id ? G.fb_b : G.fb_a; }
FXP_EXPORT uint32_t sim_flip_count(void) { return G.flip_count; }
FXP_EXPORT uint8_t  sim_last_buf_id(void) { return G.last_presented_id; }
FXP_EXPORT uint64_t sim_vfo_a_hz(void) { return G.radio.vfo_a_hz; }
FXP_EXPORT uint32_t sim_forward_key_count(void) { return G.forward_key_count; }
FXP_EXPORT uint32_t sim_beep_count(void) { return G.beep_count; }
FXP_EXPORT size_t   sim_tx_samples(void) { return G.tx_total_samples; }
FXP_EXPORT const int16_t *sim_tx_pcm(void) { return G.tx_capture; }
FXP_EXPORT int sim_tx_state(void) { return G.tx_state; }
FXP_EXPORT uint32_t sim_tx_begin_count(void) { return G.tx_begin_count; }
FXP_EXPORT uint32_t sim_tx_end_count(void) { return G.tx_end_count; }
FXP_EXPORT uint32_t sim_tx_abort_count(void) { return G.tx_abort_count; }
FXP_EXPORT void sim_set_paced_tx(uint32_t key_delay_ms) { G.tx_key_delay_ms = key_delay_ms; }
FXP_EXPORT void sim_set_radio_mode(uint8_t mode) { G.radio.mode = mode; }
FXP_EXPORT uint32_t sim_rx_pending(void)
{
    EnterCriticalSection(&G.io_cs);
    uint32_t pending = G.rx_wr - G.rx_rd;
    LeaveCriticalSection(&G.io_cs);
    return pending;
}

FXP_EXPORT int sim_test_tlsf_v2(void)
{
    struct fxp_tlsf_pool p;
    if (fxp_tlsf_init(&p, G.spans[0].base, G.spans[0].bytes) != 0) return -1;
    if (fxp_tlsf_add_region(&p, G.spans[1].base, G.spans[1].bytes) != 0) return -2;
    if (fxp_tlsf_add_region(&p, G.spans[2].base, G.spans[2].bytes) != 0) return -3;

    void *a = fxp_tlsf_alloc(&p, 32768u, 32u);
    void *b = fxp_tlsf_alloc(&p, 512u * 1024u, 64u);
    if (!a || !b || ((uintptr_t)b & 63u) != 0u) return -4;
    fxp_tlsf_free(&p, a);
    fxp_tlsf_free(&p, b);
    if (fxp_tlsf_used(&p) != 0u) return -5;
    return 0;
}
