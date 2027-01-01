#ifndef KIMTOP_H
#define KIMTOP_H

#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>
#include <pthread.h>

#define KIMTOP_VERSION "1.1.0"

#define MAX_CORES       64
#define MAX_THERMALS    96
#define MAX_NET_IFACES  16
#define MAX_PROCS       1024
#define MAX_JOBS        64
#define MAX_NOTIFS      16
#define HISTORY_LEN     120
#define MAX_LOG_LINES   120

/* ---- Color & Theme ---- */
typedef struct {
    uint8_t r, g, b;
} rgb_t;

typedef struct {
    const char *id;
    const char *name;
    rgb_t bg;
    rgb_t bg_panel;
    rgb_t bg_sel;
    rgb_t border;
    rgb_t border_focus;
    rgb_t fg;
    rgb_t fg_dim;
    rgb_t accent;
    rgb_t accent2;
    rgb_t ok;
    rgb_t warn;
    rgb_t crit;
    rgb_t grad_lo;
    rgb_t grad_mid;
    rgb_t grad_hi;
    bool  mono;
} theme_t;

extern const theme_t KIMTOP_THEMES[];
extern const int     KIMTOP_THEME_COUNT;

/* ---- Minimal JSON DOM ---- */
typedef enum {
    JSON_NULL = 0,
    JSON_BOOL,
    JSON_NUM,
    JSON_STR,
    JSON_ARR,
    JSON_OBJ
} json_type_t;

typedef struct json_val json_val_t;

typedef struct {
    char       *key;
    json_val_t *val;
} json_pair_t;

struct json_val {
    json_type_t type;
    union {
        bool   b;
        double n;
        char  *s;
        struct {
            json_val_t **items;
            size_t       len;
            size_t       cap;
        } arr;
        struct {
            json_pair_t *pairs;
            size_t       len;
            size_t       cap;
        } obj;
    } u;
};

json_val_t       *json_parse(const char *src);
void              json_free(json_val_t *v);
const json_val_t *json_obj_get(const json_val_t *obj, const char *key);
const char       *json_as_str(const json_val_t *v, const char *def);
double            json_as_num(const json_val_t *v, double def);
int64_t           json_as_int(const json_val_t *v, int64_t def);
bool              json_as_bool(const json_val_t *v, bool def);

/* ---- Ring Buffer ---- */
typedef struct {
    float vals[HISTORY_LEN];
    int   head;
    int   count;
} hist_t;

static inline void hist_push(hist_t *h, float v) {
    h->vals[h->head] = v;
    h->head = (h->head + 1) % HISTORY_LEN;
    if (h->count < HISTORY_LEN) h->count++;
}

static inline float hist_get(const hist_t *h, int age_from_oldest) {
    if (h->count <= 0) return 0.0f;
    if (age_from_oldest < 0) age_from_oldest = 0;
    if (age_from_oldest >= h->count) age_from_oldest = h->count - 1;
    int start = (h->head - h->count + HISTORY_LEN) % HISTORY_LEN;
    return h->vals[(start + age_from_oldest) % HISTORY_LEN];
}

/* ---- Hardware Telemetry ---- */
typedef enum {
    GPU_NONE = 0,
    GPU_ADRENO_KGSL,
    GPU_AMDGPU,
    GPU_INTEL_DRM,
    GPU_NVIDIA_DRM
} gpu_backend_t;

typedef struct {
    int      id;
    int      cur_khz;
    int      min_khz;
    int      max_khz;
    float    freq_pct;
    bool     has_cpufreq;
    char     governor[32];
    /* Frequency residency delta (from cpufreq/stats/time_in_state) */
    uint64_t prev_weighted_khz;
    uint64_t prev_total_ticks;
    int      eff_khz;
    bool     has_tis;
    /* Real kernel /proc/stat per-core ticks (live on native Linux, static on PRoot) */
    uint64_t prev_stat_busy;
    uint64_t prev_stat_total;
    bool     has_prev_stat;
    float    usage_pct;
    hist_t   freq_hist;
} cpu_core_t;

typedef struct {
    bool          available;
    gpu_backend_t backend;
    char          name[48];
    char          sysfs_path[128];
    int           clock_mhz;
    int           max_clock_mhz;
    float         busy_pct;
    float         temp_c;
    bool          has_vram;
    uint64_t      vram_used_bytes;
    uint64_t      vram_total_bytes;
    hist_t        busy_hist;
    hist_t        clk_hist;
} gpu_info_t;

typedef struct {
    char  name[48];
    float temp_c;
} thermal_zone_t;

typedef struct {
    char     name[32];
    uint64_t rx_bytes;
    uint64_t tx_bytes;
    double   rx_bps;
    double   tx_bps;
} net_iface_t;

typedef struct {
    bool     valid;
    int      pct;
    char     status[32];
    char     plugged[32];
    char     health[32];
    float    temp_c;
    float    power_w;
    bool     from_sysfs;
} sys_batt_t;

typedef struct {
    uint64_t total_kb;
    uint64_t free_kb;
    uint64_t avail_kb;
    uint64_t used_kb;
    uint64_t cached_kb;
    uint64_t buffers_kb;
    uint64_t swap_total_kb;
    uint64_t swap_free_kb;
    uint64_t swap_used_kb;
    float    used_pct;
    float    swap_pct;
    hist_t   mem_hist;
} mem_info_t;

typedef struct {
    bool     valid;
    char     mount[32];
    uint64_t total_bytes;
    uint64_t used_bytes;
    uint64_t avail_bytes;
    float    used_pct;
} disk_info_t;

typedef struct {
    int            core_count;
    cpu_core_t     cores[MAX_CORES];
    float          avg_freq_pct;
    int            avg_freq_mhz;
    int            max_freq_mhz;
    char           cpu_model[96];

    /* Native /proc/stat + /proc/loadavg (auto-detected live vs PRoot static) */
    bool           proc_stat_live;
    uint64_t       prev_cpu_busy;
    uint64_t       prev_cpu_total;
    bool           has_prev_cpu_stat;
    float          sys_cpu_pct;        /* Real kernel CPU% when proc_stat_live */
    float          loadavg[3];

    float          proc_cpu_sum_pct;   /* Raw sum across visible processes (0..cores*100%) */
    float          proc_cpu_norm_pct;  /* Normalized 0..100% of total capacity */
    hist_t         cpu_hist;

    gpu_info_t     gpu;

    int            thermal_count;
    thermal_zone_t thermals[MAX_THERMALS];
    float          cpu_max_temp;
    float          soc_max_temp;

    /* Native Linux /proc/net/dev (auto-enabled when readable) */
    bool           net_available;
    net_iface_t    net_ifaces[MAX_NET_IFACES];
    int            net_iface_count;
    double         net_rx_bps;
    double         net_tx_bps;
    uint64_t       prev_net_rx;
    uint64_t       prev_net_tx;
    bool           has_prev_net;
    double         prev_net_mono;
    hist_t         net_hist;

    /* Native Linux /proc/diskstats (auto-enabled when readable) */
    bool           diskio_available;
    double         disk_read_bps;
    double         disk_write_bps;
    uint64_t       prev_disk_rsect;
    uint64_t       prev_disk_wsect;
    bool           has_prev_diskio;
    double         prev_diskio_mono;

    /* Native Linux /sys/class/power_supply laptop battery fallback */
    sys_batt_t     sys_batt;

    mem_info_t     mem;
    disk_info_t    disk_root;
    disk_info_t    disk_sdcard;

    double         boottime_sec;
    double         last_sample_mono;
    char           hostname[64];
    char           kernel[64];
    char           distro[64];
} hw_metrics_t;

/* ---- Process Manager ---- */
typedef enum {
    CAT_APP = 0,
    CAT_AUTO,
    CAT_SYS,
    CAT_PROTECTED
} proc_cat_t;

typedef enum {
    SORT_CPU = 0,
    SORT_MEM,
    SORT_IO,
    SORT_PID,
    SORT_THREADS,
    SORT_NAME,
    SORT_COUNT
} sort_col_t;

typedef struct {
    pid_t       pid;
    pid_t       ppid;
    uid_t       uid;
    char        state;
    int         nice;
    int         threads;
    uint64_t    utime;
    uint64_t    stime;
    uint64_t    starttime;
    uint64_t    rss_kb;
    uint64_t    vsize_kb;
    uint64_t    io_rchar;
    uint64_t    io_wchar;
    uint64_t    io_read_bytes;
    uint64_t    io_write_bytes;
    double      io_rate_bps;   /* live rchar+wchar delta bytes/sec */
    float       cpu_pct;
    float       mem_pct;
    proc_cat_t  cat;
    char        comm[64];
    char        cmdline[256];
    /* Tree rendering metadata */
    int         tree_depth;
    char        tree_prefix[48];
} proc_entry_t;

typedef struct {
    pid_t    pid;
    uint64_t starttime;
    uint64_t total_ticks;
    uint64_t io_total;
} proc_prev_t;

typedef struct {
    proc_entry_t  procs[MAX_PROCS];
    int           count;
    int           total_threads;
    int           running_count;
    int           auto_count;
    float         total_cpu_pct;

    /* Filtered / sorted display indices */
    int           view_idx[MAX_PROCS];
    int           view_count;

    /* Previous snapshot for deltas */
    proc_prev_t   prev[MAX_PROCS];
    int           prev_count;
    double        prev_mono;
    long          clk_tck;
} proc_table_t;

typedef struct {
    bool     valid;
    proc_entry_t proc;
    int      fd_count;
    char     cwd[256];
    char     exe[256];
    char     full_cmd[1024];
} proc_detail_t;

/* ---- KimSystem Bridge & Automations ---- */
typedef struct {
    bool     online;
    char     version[32];
    bool     wakelock;
    int      audio_pcm_port;
    int      audio_pcm_streams;
    int      audio_mic_port;
    int      audio_mic_streams;
    bool     audio_mic_perm;
    bool     audio_mic_muted;
    int      camera_port;
    int      camera_streams;
    bool     camera_perm;
    char     camera_facing[16];
    bool     sms_read_perm;
    bool     sms_send_perm;
    bool     sms_send_enabled;
    int      sms_unread;
    int      jobs_count;
    int      unread_notifs;

    /* Battery */
    bool     batt_valid;
    int      batt_pct;
    char     batt_status[32];
    char     batt_plugged[32];
    char     batt_health[32];
    float    batt_temp_c;
} bridge_status_t;

typedef struct {
    int      job_id;
    char     name[64];
    char     dir[256];
    char     script[128];
    char     full_script[384];
    char     schedule[64];
    char     target_hm[16];
    char     network[24];
    int64_t  period_ms;
    bool     enabled;          /* From automation.json */
    bool     scheduled;        /* Present in live /api/jobs */
    bool     running_now;      /* Matched to a live process */
    pid_t    running_pid;
    bool     has_venv;
    char     latest_log[384];
    char     last_log_mtime[32];
} job_entry_t;

typedef struct {
    char     source[64];
    char     title[160];
    char     content[512];
    char     priority[16];
    char     category[24];
    char     timestamp[32];
    int      job_id;
    bool     is_read;
} notif_entry_t;

typedef struct {
    pthread_mutex_t lock;
    pthread_t       thread;
    volatile bool   stop_flag;
    volatile bool   refresh_now;
    bool            started;

    bridge_status_t status;
    job_entry_t     jobs[MAX_JOBS];
    int             job_count;
    notif_entry_t   notifs[MAX_NOTIFS];
    int             notif_count;
    bool            android_push_enabled;
    uint64_t        poll_seq;
    double          last_poll_mono;
} bridge_state_t;

/* ---- Application UI State ---- */
typedef enum {
    VIEW_TASKS = 0,
    VIEW_JOBS,
    VIEW_HARDWARE,
    VIEW_BRIDGE,
    VIEW_COUNT
} view_t;

typedef enum {
    MODAL_NONE = 0,
    MODAL_PROC_DETAIL,
    MODAL_CONFIRM_SIG,
    MODAL_LOG_VIEW,
    MODAL_NOTIF_VIEW,
    MODAL_HELP
} modal_t;

typedef struct {
    view_t     view;
    int        theme_idx;
    double     interval_sec;
    bool       use_mouse;
    bool       paused;
    bool       running;
    bool       need_redraw;

    int        rows;
    int        cols;

    /* Tasks view state */
    sort_col_t sort_col;
    bool       sort_desc;
    bool       tree_mode;
    bool       filter_editing;
    char       filter[64];
    int        proc_sel;
    int        proc_scroll;
    pid_t      selected_pid;
    int        proc_list_y;
    int        proc_list_h;

    /* Jobs view state */
    int        job_sel;
    int        job_scroll;
    int        job_list_y;
    int        job_list_h;

    /* Hardware view state */
    int        therm_scroll;

    /* Bridge view state */
    int        notif_sel;
    int        notif_scroll;
    int        notif_list_y;
    int        notif_list_h;

    /* Modals */
    modal_t       modal;
    proc_detail_t detail;
    int           pending_sig;
    pid_t         pending_sig_pid;
    char          pending_sig_name[64];
    char          log_title[128];
    char          log_path[384];
    char          log_lines[MAX_LOG_LINES][256];
    int           log_line_count;
    int           log_scroll;
    notif_entry_t active_notif;

    /* Toast message */
    char          toast[160];
    bool          toast_is_err;
    double        toast_expire_mono;

    /* Subsystems */
    hw_metrics_t   hw;
    proc_table_t   procs;
    bridge_state_t bridge;
} app_t;

/* ---- Function Prototypes ---- */
double now_mono(void);
void   app_toast(app_t *app, bool is_err, const char *fmt, ...);

/* metrics.c */
void metrics_init(hw_metrics_t *hw);
void metrics_sample(hw_metrics_t *hw, float proc_cpu_sum_pct);

/* proc.c */
void proc_init(proc_table_t *pt);
void proc_sample(proc_table_t *pt, uint64_t mem_total_kb);
void proc_build_view(proc_table_t *pt, sort_col_t sort_col, bool desc, bool tree_mode, const char *filter);
bool proc_inspect(pid_t pid, const proc_entry_t *base, proc_detail_t *out);
void proc_match_jobs(const proc_table_t *pt, job_entry_t *jobs, int job_count);

/* bridge.c */
void bridge_init(bridge_state_t *bs);
void bridge_start(bridge_state_t *bs);
void bridge_stop(bridge_state_t *bs);
void bridge_poll_once(bridge_state_t *bs);
void bridge_request_refresh(bridge_state_t *bs);
bool bridge_set_wakelock(bridge_state_t *bs, bool acquire);
bool bridge_job_action(int job_id, const char *action);
bool bridge_job_force_run(const char *full_script);
int  bridge_read_tail(const char *path, char lines[MAX_LOG_LINES][256], int max_lines);

/* ui.c */
void ui_render(app_t *app);
void ui_print_once(app_t *app);
void ui_print_json(app_t *app);

/* input.c */
void input_enter_raw(bool enable_mouse);
void input_leave_raw(void);
void input_handle(app_t *app, int timeout_ms);

#endif /* KIMTOP_H */
