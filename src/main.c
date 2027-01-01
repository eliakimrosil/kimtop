#include "kimtop.h"
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_resized = 0;
static volatile sig_atomic_t g_quit = 0;

double now_mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

void app_toast(app_t *app, bool is_err, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(app->toast, sizeof(app->toast), fmt, ap);
    va_end(ap);
    app->toast_is_err = is_err;
    app->toast_expire_mono = now_mono() + 3.0;
    app->need_redraw = true;
}

static void on_winch(int sig) {
    (void)sig;
    g_resized = 1;
}

static void on_term(int sig) {
    (void)sig;
    g_quit = 1;
}

static void update_winsize(app_t *app) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        app->cols = ws.ws_col;
        app->rows = ws.ws_row;
    } else {
        app->cols = 80;
        app->rows = 24;
    }
}

static void print_help(void) {
    printf(
        "kimtop v%s — Native C11 System Monitor & Task Manager for KimSystem\n"
        "\n"
        "Usage: kimtop [OPTIONS]\n"
        "\n"
        "Options:\n"
        "  -v, --view <name>      Start view: tasks | jobs | hw | bridge (default: tasks)\n"
        "  -i, --interval <sec>   Refresh interval in seconds, 0.2..10.0 (default: 1.0)\n"
        "  -t, --theme <name>     Theme: cyber | catppuccin | dracula | nord | mono\n"
        "      --no-mouse         Disable SGR mouse/touch reporting\n"
        "      --once             Print a one-shot system snapshot and exit\n"
        "      --json             Output full machine-readable JSON telemetry and exit\n"
        "      --version          Show version and exit\n"
        "  -h, --help             Show this help message\n"
        "\n"
        "Interactive Keys:\n"
        "  1-4 / Tab   Switch views (Tasks, Jobs, Hardware, Bridge)\n"
        "  /  s  t     Filter processes, cycle sort column, toggle process tree\n"
        "  Enter       Inspect process / tail automation log / read notification\n"
        "  x / X       SIGTERM / SIGKILL selected process (protected core guarded)\n"
        "  p / r / x   Pause / Resume / Force-run automation (Jobs view)\n"
        "  w / c / ?   Toggle Android WakeLock / cycle color theme / full help\n",
        KIMTOP_VERSION);
}

static int find_theme(const char *name) {
    for (int i = 0; i < KIMTOP_THEME_COUNT; i++) {
        if (strcasecmp(KIMTOP_THEMES[i].id, name) == 0) return i;
    }
    return 0;
}

int main(int argc, char **argv) {
    app_t app;
    memset(&app, 0, sizeof(app));
    app.view = VIEW_TASKS;
    app.theme_idx = 0;
    app.interval_sec = 1.0;
    app.use_mouse = true;
    app.running = true;
    app.sort_col = SORT_CPU;
    app.sort_desc = true;

    bool mode_once = false;
    bool mode_json = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_help();
            return 0;
        } else if (strcmp(argv[i], "--version") == 0) {
            printf("kimtop %s\n", KIMTOP_VERSION);
            return 0;
        } else if (strcmp(argv[i], "--once") == 0) {
            mode_once = true;
        } else if (strcmp(argv[i], "--json") == 0) {
            mode_json = true;
        } else if (strcmp(argv[i], "--no-mouse") == 0) {
            app.use_mouse = false;
        } else if ((strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--view") == 0) && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcasecmp(v, "tasks") == 0) app.view = VIEW_TASKS;
            else if (strcasecmp(v, "jobs") == 0) app.view = VIEW_JOBS;
            else if (strcasecmp(v, "hw") == 0 || strcasecmp(v, "hardware") == 0) app.view = VIEW_HARDWARE;
            else if (strcasecmp(v, "bridge") == 0) app.view = VIEW_BRIDGE;
            else {
                fprintf(stderr, "kimtop: unknown view '%s' (use tasks|jobs|hw|bridge)\n", v);
                return 2;
            }
        } else if ((strcmp(argv[i], "-t") == 0 || strcmp(argv[i], "--theme") == 0) && i + 1 < argc) {
            app.theme_idx = find_theme(argv[++i]);
        } else if ((strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--interval") == 0) && i + 1 < argc) {
            double iv = atof(argv[++i]);
            if (iv < 0.2) iv = 0.2;
            if (iv > 10.0) iv = 10.0;
            app.interval_sec = iv;
        } else {
            fprintf(stderr, "kimtop: unknown option '%s' (try --help)\n", argv[i]);
            return 2;
        }
    }

    metrics_init(&app.hw);
    proc_init(&app.procs);
    bridge_init(&app.bridge);

    /* Non-interactive snapshot modes (--once / --json) */
    if (mode_once || mode_json) {
        /* Two brief samples 250ms apart so per-PID CPU% deltas are real */
        metrics_sample(&app.hw, 0.0f);
        proc_sample(&app.procs, app.hw.mem.total_kb);
        bridge_poll_once(&app.bridge);
        usleep(250000);
        proc_sample(&app.procs, app.hw.mem.total_kb);
        metrics_sample(&app.hw, app.procs.total_cpu_pct);
        proc_build_view(&app.procs, app.sort_col, app.sort_desc, false, "");
        if (mode_json) ui_print_json(&app);
        else ui_print_once(&app);
        return 0;
    }

    /* Interactive TUI mode */
    signal(SIGWINCH, on_winch);
    signal(SIGINT, on_term);
    signal(SIGTERM, on_term);
    signal(SIGPIPE, SIG_IGN);
    atexit(input_leave_raw);

    /* Initial synchronous sample before entering raw screen */
    metrics_sample(&app.hw, 0.0f);
    proc_sample(&app.procs, app.hw.mem.total_kb);
    proc_build_view(&app.procs, app.sort_col, app.sort_desc, app.tree_mode, app.filter);
    bridge_poll_once(&app.bridge);
    bridge_start(&app.bridge);

    input_enter_raw(app.use_mouse);
    update_winsize(&app);
    ui_render(&app);

    uint64_t seen_poll_seq = app.bridge.poll_seq;
    double last_tick = now_mono();
    while (app.running && !g_quit) {
        if (g_resized) {
            g_resized = 0;
            update_winsize(&app);
            /* Full screen clear on resize to remove stale artifacts */
            (void)write(STDOUT_FILENO, "\x1b[2J\x1b[H", 7);
            app.need_redraw = true;
        }
        if (app.bridge.poll_seq != seen_poll_seq) {
            seen_poll_seq = app.bridge.poll_seq;
            app.need_redraw = true;
        }

        double now = now_mono();
        double rem = app.interval_sec - (now - last_tick);
        if (rem <= 0.0) {
            if (!app.paused) {
                pid_t keep_pid = app.selected_pid;
                proc_sample(&app.procs, app.hw.mem.total_kb);
                metrics_sample(&app.hw, app.procs.total_cpu_pct);
                proc_build_view(&app.procs, app.sort_col, app.sort_desc, app.tree_mode, app.filter);
                /* Keep selection pinned to same PID if still visible */
                if (keep_pid > 0 && app.view == VIEW_TASKS && app.modal == MODAL_NONE) {
                    for (int i = 0; i < app.procs.view_count; i++) {
                        if (app.procs.procs[app.procs.view_idx[i]].pid == keep_pid) {
                            app.proc_sel = i;
                            break;
                        }
                    }
                }
                if (app.modal == MODAL_PROC_DETAIL && app.detail.valid) {
                    proc_inspect(app.detail.proc.pid, NULL, &app.detail);
                } else if (app.modal == MODAL_LOG_VIEW && app.log_path[0]) {
                    app.log_line_count = bridge_read_tail(app.log_path, app.log_lines, MAX_LOG_LINES);
                }
            }
            last_tick = now_mono();
            app.need_redraw = true;
            rem = app.interval_sec;
        }

        if (app.need_redraw) {
            app.need_redraw = false;
            ui_render(&app);
        }

        int wait_ms = (int)(rem * 1000.0);
        if (wait_ms > 100) wait_ms = 100;
        if (wait_ms < 10) wait_ms = 10;
        input_handle(&app, wait_ms);
    }

    bridge_stop(&app.bridge);
    input_leave_raw();
    return 0;
}
