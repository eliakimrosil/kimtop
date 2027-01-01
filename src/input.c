#include "kimtop.h"
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <termios.h>
#include <unistd.h>

static struct termios g_orig_term;
static bool           g_raw_active = false;
static bool           g_mouse_active = false;

void input_enter_raw(bool enable_mouse) {
    if (!isatty(STDIN_FILENO)) return;
    if (tcgetattr(STDIN_FILENO, &g_orig_term) == 0) {
        struct termios raw = g_orig_term;
        raw.c_iflag &= (tcflag_t)~(IXON | ICRNL | BRKINT | INPCK | ISTRIP);
        raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
        g_raw_active = true;
    }
    /* Enter alternate screen, hide cursor, clear */
    const char *enter_seq = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
    (void)write(STDOUT_FILENO, enter_seq, strlen(enter_seq));
    if (enable_mouse) {
        const char *m = "\x1b[?1000h\x1b[?1006h";
        (void)write(STDOUT_FILENO, m, strlen(m));
        g_mouse_active = true;
    }
}

void input_leave_raw(void) {
    if (g_mouse_active) {
        const char *m = "\x1b[?1006l\x1b[?1000l";
        (void)write(STDOUT_FILENO, m, strlen(m));
        g_mouse_active = false;
    }
    if (g_raw_active) {
        const char *leave_seq = "\x1b[0m\x1b[?25h\x1b[?1049l";
        (void)write(STDOUT_FILENO, leave_seq, strlen(leave_seq));
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_term);
        g_raw_active = false;
    }
}

static const proc_entry_t *get_selected_proc(const app_t *app) {
    if (app->procs.view_count <= 0) return NULL;
    int idx = app->proc_sel;
    if (idx < 0) idx = 0;
    if (idx >= app->procs.view_count) idx = app->procs.view_count - 1;
    return &app->procs.procs[app->procs.view_idx[idx]];
}

static void request_signal(app_t *app, int sig) {
    const proc_entry_t *pe = get_selected_proc(app);
    if (!pe) return;
    if (pe->cat == CAT_PROTECTED) {
        app_toast(app, true, "Protected core process (%s PID %d) — kill blocked!", pe->comm, (int)pe->pid);
        return;
    }
    if (sig == SIGSTOP || sig == SIGCONT) {
        if (kill(pe->pid, sig) == 0) {
            app_toast(app, false, "Sent %s to PID %d (%s)",
                      sig == SIGSTOP ? "SIGSTOP" : "SIGCONT", (int)pe->pid, pe->comm);
        } else {
            app_toast(app, true, "Failed to signal PID %d: %s", (int)pe->pid, strerror(errno));
        }
        return;
    }
    app->pending_sig = sig;
    app->pending_sig_pid = pe->pid;
    snprintf(app->pending_sig_name, sizeof(app->pending_sig_name), "%s", pe->comm);
    app->modal = MODAL_CONFIRM_SIG;
}

static void renice_selected(app_t *app, int delta) {
    const proc_entry_t *pe = get_selected_proc(app);
    if (!pe) return;
    if (pe->cat == CAT_PROTECTED) {
        app_toast(app, true, "Protected process (%s) — renice skipped", pe->comm);
        return;
    }
    int n = pe->nice + delta;
    if (n < -20) n = -20;
    if (n > 19) n = 19;
    if (setpriority(PRIO_PROCESS, (id_t)pe->pid, n) == 0) {
        app_toast(app, false, "Reniced PID %d (%s) -> nice %d", (int)pe->pid, pe->comm, n);
    } else {
        app_toast(app, true, "Renice failed for PID %d: %s", (int)pe->pid, strerror(errno));
    }
}

static void open_selected_job_log(app_t *app) {
    job_entry_t je;
    bool ok = false;
    pthread_mutex_lock(&app->bridge.lock);
    if (app->bridge.job_count > 0 && app->job_sel >= 0 && app->job_sel < app->bridge.job_count) {
        je = app->bridge.jobs[app->job_sel];
        ok = true;
    }
    pthread_mutex_unlock(&app->bridge.lock);
    if (!ok) return;

    if (!je.latest_log[0]) {
        app_toast(app, true, "No log file found for %s", je.name);
        return;
    }
    snprintf(app->log_title, sizeof(app->log_title), "Log Tail: %s", je.name);
    snprintf(app->log_path, sizeof(app->log_path), "%s", je.latest_log);
    app->log_line_count = bridge_read_tail(app->log_path, app->log_lines, MAX_LOG_LINES);
    app->log_scroll = app->log_line_count; /* auto-scroll to bottom */
    app->modal = MODAL_LOG_VIEW;
}

static void do_job_action(app_t *app, char op) {
    job_entry_t je;
    bool ok = false;
    pthread_mutex_lock(&app->bridge.lock);
    if (app->bridge.job_count > 0 && app->job_sel >= 0 && app->job_sel < app->bridge.job_count) {
        je = app->bridge.jobs[app->job_sel];
        ok = true;
    }
    pthread_mutex_unlock(&app->bridge.lock);
    if (!ok) return;

    if (op == 'p') {
        if (bridge_job_action(je.job_id, "--pause")) {
            app_toast(app, false, "Paused job #%d (%s)", je.job_id, je.name);
            bridge_request_refresh(&app->bridge);
        } else {
            app_toast(app, true, "Failed to pause job #%d", je.job_id);
        }
    } else if (op == 'r') {
        if (bridge_job_action(je.job_id, "--resume")) {
            app_toast(app, false, "Resumed job #%d (%s)", je.job_id, je.name);
            bridge_request_refresh(&app->bridge);
        } else {
            app_toast(app, true, "Failed to resume job #%d", je.job_id);
        }
    } else if (op == 'x') {
        if (je.full_script[0] && bridge_job_force_run(je.full_script)) {
            app_toast(app, false, "Launched %s (--force) in background", je.name);
        } else {
            app_toast(app, true, "Cannot run script for %s", je.name);
        }
    }
}

static void move_selection(app_t *app, int delta) {
    if (app->modal == MODAL_LOG_VIEW) {
        app->log_scroll += delta;
        if (app->log_scroll < 0) app->log_scroll = 0;
        return;
    }
    if (app->view == VIEW_TASKS) {
        app->proc_sel += delta;
        if (app->proc_sel < 0) app->proc_sel = 0;
        if (app->proc_sel >= app->procs.view_count) app->proc_sel = app->procs.view_count - 1;
        if (app->proc_sel < 0) app->proc_sel = 0;
    } else if (app->view == VIEW_JOBS) {
        int jc = 0;
        pthread_mutex_lock(&app->bridge.lock);
        jc = app->bridge.job_count;
        pthread_mutex_unlock(&app->bridge.lock);
        app->job_sel += delta;
        if (app->job_sel < 0) app->job_sel = 0;
        if (app->job_sel >= jc) app->job_sel = jc - 1;
        if (app->job_sel < 0) app->job_sel = 0;
    } else if (app->view == VIEW_HARDWARE) {
        app->therm_scroll += delta;
        if (app->therm_scroll < 0) app->therm_scroll = 0;
    } else if (app->view == VIEW_BRIDGE) {
        int nc = 0;
        pthread_mutex_lock(&app->bridge.lock);
        nc = app->bridge.notif_count;
        pthread_mutex_unlock(&app->bridge.lock);
        app->notif_sel += delta;
        if (app->notif_sel < 0) app->notif_sel = 0;
        if (app->notif_sel >= nc) app->notif_sel = nc - 1;
        if (app->notif_sel < 0) app->notif_sel = 0;
    }
}

static void handle_mouse_sgr(app_t *app, int btn, int col, int row, bool release) {
    if (release) return;

    /* Wheel scroll */
    if (btn == 64) { move_selection(app, -3); return; }
    if (btn == 65) { move_selection(app, +3); return; }
    if (btn != 0) return; /* Left click only */

    if (app->modal != MODAL_NONE) {
        app->modal = MODAL_NONE;
        return;
    }

    /* Row 1: Tab bar clicks */
    if (row == 1) {
        bool narrow = (app->cols < 72);
        int x = 10; /* After " kimtop  " */
        int widths[4];
        if (narrow) { widths[0] = 7; widths[1] = 7; widths[2] = 6; widths[3] = 7; }
        else        { widths[0] = 9; widths[1] = 8; widths[2] = 12; widths[3] = 10; }
        for (int i = 0; i < VIEW_COUNT; i++) {
            if (col >= x && col < x + widths[i]) {
                app->view = (view_t)i;
                return;
            }
            x += widths[i] + 1;
        }
        return;
    }

    /* List item clicks */
    if (app->view == VIEW_TASKS && row >= app->proc_list_y && row < app->proc_list_y + app->proc_list_h) {
        int idx = app->proc_scroll + (row - app->proc_list_y);
        if (idx >= 0 && idx < app->procs.view_count) {
            if (idx == app->proc_sel) {
                const proc_entry_t *pe = &app->procs.procs[app->procs.view_idx[idx]];
                if (proc_inspect(pe->pid, pe, &app->detail)) app->modal = MODAL_PROC_DETAIL;
            } else {
                app->proc_sel = idx;
            }
        }
    } else if (app->view == VIEW_JOBS && row >= app->job_list_y && row < app->job_list_y + app->job_list_h) {
        int idx = app->job_scroll + (row - app->job_list_y);
        int jc = 0;
        pthread_mutex_lock(&app->bridge.lock);
        jc = app->bridge.job_count;
        pthread_mutex_unlock(&app->bridge.lock);
        if (idx >= 0 && idx < jc) {
            if (idx == app->job_sel) open_selected_job_log(app);
            else app->job_sel = idx;
        }
    } else if (app->view == VIEW_BRIDGE && row >= app->notif_list_y && row < app->notif_list_y + app->notif_list_h) {
        int idx = app->notif_scroll + (row - app->notif_list_y);
        pthread_mutex_lock(&app->bridge.lock);
        if (idx >= 0 && idx < app->bridge.notif_count) {
            if (idx == app->notif_sel) {
                app->active_notif = app->bridge.notifs[idx];
                app->modal = MODAL_NOTIF_VIEW;
            } else {
                app->notif_sel = idx;
            }
        }
        pthread_mutex_unlock(&app->bridge.lock);
    }
}

void input_handle(app_t *app, int timeout_ms) {
    struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN };
    int ret = poll(&pfd, 1, timeout_ms);
    if (ret <= 0 || !(pfd.revents & POLLIN)) return;

    unsigned char buf[64];
    ssize_t n = read(STDIN_FILENO, buf, sizeof(buf) - 1);
    if (n <= 0) return;
    buf[n] = '\0';
    app->need_redraw = true;

    /* Ctrl-C always quits */
    if (buf[0] == 3) {
        app->running = false;
        return;
    }

    /* Confirm signal modal */
    if (app->modal == MODAL_CONFIRM_SIG) {
        if (buf[0] == 'y' || buf[0] == 'Y') {
            if (kill(app->pending_sig_pid, app->pending_sig) == 0) {
                app_toast(app, false, "Sent %s to PID %d (%s)",
                          app->pending_sig == SIGKILL ? "SIGKILL" : "SIGTERM",
                          (int)app->pending_sig_pid, app->pending_sig_name);
            } else {
                app_toast(app, true, "Signal failed: %s", strerror(errno));
            }
        } else {
            app_toast(app, false, "Cancelled");
        }
        app->modal = MODAL_NONE;
        return;
    }

    /* Filter input mode */
    if (app->filter_editing) {
        if (buf[0] == 27 && n == 1) { /* Esc clears */
            app->filter[0] = '\0';
            app->filter_editing = false;
            proc_build_view(&app->procs, app->sort_col, app->sort_desc, app->tree_mode, app->filter);
        } else if (buf[0] == '\r' || buf[0] == '\n') {
            app->filter_editing = false;
        } else if (buf[0] == 127 || buf[0] == 8) {
            size_t len = strlen(app->filter);
            if (len > 0) {
                app->filter[len - 1] = '\0';
                proc_build_view(&app->procs, app->sort_col, app->sort_desc, app->tree_mode, app->filter);
            }
        } else if (buf[0] >= 32 && buf[0] < 127) {
            size_t len = strlen(app->filter);
            if (len + 1 < sizeof(app->filter)) {
                app->filter[len] = (char)buf[0];
                app->filter[len + 1] = '\0';
                app->proc_sel = 0;
                app->proc_scroll = 0;
                proc_build_view(&app->procs, app->sort_col, app->sort_desc, app->tree_mode, app->filter);
            }
        }
        return;
    }

    /* Escape sequences (arrows, PgUp/Dn, F1/F10, SGR mouse) */
    if (buf[0] == 27) {
        if (n == 1) {
            if (app->modal != MODAL_NONE) app->modal = MODAL_NONE;
            else if (app->filter[0]) {
                app->filter[0] = '\0';
                proc_build_view(&app->procs, app->sort_col, app->sort_desc, app->tree_mode, app->filter);
            }
            return;
        }
        if (n >= 6 && buf[1] == '[' && buf[2] == '<') {
            int btn = 0, col = 0, row = 0;
            char kind = 0;
            if (sscanf((const char *)buf + 3, "%d;%d;%d%c", &btn, &col, &row, &kind) == 4) {
                handle_mouse_sgr(app, btn, col, row, kind == 'm');
            }
            return;
        }
        if (buf[1] == '[') {
            if (buf[2] == 'A') { move_selection(app, -1); return; }
            if (buf[2] == 'B') { move_selection(app, +1); return; }
            if (buf[2] == 'Z') { /* Shift-Tab */
                app->view = (view_t)((app->view + VIEW_COUNT - 1) % VIEW_COUNT);
                return;
            }
            if (buf[2] == '5' && buf[3] == '~') { move_selection(app, -10); return; }
            if (buf[2] == '6' && buf[3] == '~') { move_selection(app, +10); return; }
            if (n >= 5 && strncmp((const char *)buf + 2, "20~", 3) == 0) { /* F9 */
                if (app->view == VIEW_TASKS) request_signal(app, SIGTERM);
                return;
            }
            if (n >= 5 && strncmp((const char *)buf + 2, "21~", 3) == 0) { /* F10 */
                app->running = false;
                return;
            }
        }
        if (buf[1] == 'O' && buf[2] == 'P') { /* F1 */
            app->modal = (app->modal == MODAL_HELP) ? MODAL_NONE : MODAL_HELP;
            return;
        }
        return;
    }

    char ch = (char)buf[0];

    /* Modal-specific keys */
    if (app->modal == MODAL_HELP) {
        app->modal = MODAL_NONE;
        return;
    }
    if (app->modal == MODAL_NOTIF_VIEW) {
        if (ch == 'q' || ch == '\r' || ch == '\n' || ch == ' ') app->modal = MODAL_NONE;
        return;
    }
    if (app->modal == MODAL_LOG_VIEW) {
        if (ch == 'q' || ch == '\r' || ch == '\n') app->modal = MODAL_NONE;
        else if (ch == 'j') move_selection(app, +1);
        else if (ch == 'k') move_selection(app, -1);
        else if (ch == 'g') app->log_scroll = 0;
        else if (ch == 'G') app->log_scroll = app->log_line_count;
        else if (ch == 'r') {
            app->log_line_count = bridge_read_tail(app->log_path, app->log_lines, MAX_LOG_LINES);
            app->log_scroll = app->log_line_count;
            app_toast(app, false, "Reloaded log tail");
        }
        return;
    }
    if (app->modal == MODAL_PROC_DETAIL) {
        if (ch == 'q' || ch == '\r' || ch == '\n') { app->modal = MODAL_NONE; return; }
        if (ch == 'x') { request_signal(app, SIGTERM); return; }
        if (ch == 'X') { request_signal(app, SIGKILL); return; }
        if (ch == 'z') { request_signal(app, SIGSTOP); return; }
        if (ch == 'Z') { request_signal(app, SIGCONT); return; }
        if (ch == '+') { renice_selected(app, +1); return; }
        if (ch == '-') { renice_selected(app, -1); return; }
        return;
    }

    /* Global keys */
    switch (ch) {
        case 'q':
        case 'Q':
            app->running = false;
            return;
        case '?':
            app->modal = MODAL_HELP;
            return;
        case '1': app->view = VIEW_TASKS;    return;
        case '2': app->view = VIEW_JOBS;     return;
        case '3': app->view = VIEW_HARDWARE; return;
        case '4': app->view = VIEW_BRIDGE;   return;
        case '\t':
            app->view = (view_t)((app->view + 1) % VIEW_COUNT);
            return;
        case ' ':
            app->paused = !app->paused;
            app_toast(app, false, app->paused ? "Live sampling PAUSED" : "Live sampling RESUMED");
            return;
        case 'c':
        case 'C':
            app->theme_idx = (app->theme_idx + 1) % KIMTOP_THEME_COUNT;
            app_toast(app, false, "Theme: %s", KIMTOP_THEMES[app->theme_idx].name);
            return;
        case 'w':
        case 'W': {
            bool cur_wl = false;
            pthread_mutex_lock(&app->bridge.lock);
            cur_wl = app->bridge.status.wakelock;
            pthread_mutex_unlock(&app->bridge.lock);
            if (bridge_set_wakelock(&app->bridge, !cur_wl)) {
                app_toast(app, false, "Android WakeLock %s", !cur_wl ? "ACQUIRED" : "RELEASED");
            } else {
                app_toast(app, true, "WakeLock toggle failed (bridge offline?)");
            }
            return;
        }
        case 'j': move_selection(app, +1); return;
        case 'k': move_selection(app, -1); return;
        case 'g':
            if (app->view == VIEW_TASKS) { app->proc_sel = 0; app->proc_scroll = 0; }
            else if (app->view == VIEW_JOBS) { app->job_sel = 0; app->job_scroll = 0; }
            else if (app->view == VIEW_HARDWARE) { app->therm_scroll = 0; }
            else if (app->view == VIEW_BRIDGE) { app->notif_sel = 0; app->notif_scroll = 0; }
            return;
        case 'G':
            move_selection(app, 9999);
            return;
        default:
            break;
    }

    /* View-specific keys */
    if (app->view == VIEW_TASKS) {
        switch (ch) {
            case '/':
                app->filter_editing = true;
                return;
            case 's':
                app->sort_col = (sort_col_t)((app->sort_col + 1) % SORT_COUNT);
                proc_build_view(&app->procs, app->sort_col, app->sort_desc, app->tree_mode, app->filter);
                app_toast(app, false, "Sort by %s",
                          app->sort_col == SORT_CPU ? "CPU%" :
                          app->sort_col == SORT_MEM ? "MEM" :
                          app->sort_col == SORT_IO ? "I/O" :
                          app->sort_col == SORT_PID ? "PID" :
                          app->sort_col == SORT_THREADS ? "THREADS" : "NAME");
                return;
            case 'S':
                app->sort_desc = !app->sort_desc;
                proc_build_view(&app->procs, app->sort_col, app->sort_desc, app->tree_mode, app->filter);
                return;
            case 't':
            case 'T':
                app->tree_mode = !app->tree_mode;
                proc_build_view(&app->procs, app->sort_col, app->sort_desc, app->tree_mode, app->filter);
                app_toast(app, false, "Process tree: %s", app->tree_mode ? "ON" : "OFF");
                return;
            case '\r':
            case '\n': {
                const proc_entry_t *pe = get_selected_proc(app);
                if (pe && proc_inspect(pe->pid, pe, &app->detail)) {
                    app->modal = MODAL_PROC_DETAIL;
                }
                return;
            }
            case 'x': request_signal(app, SIGTERM); return;
            case 'X': request_signal(app, SIGKILL); return;
            case 'z': request_signal(app, SIGSTOP); return;
            case 'Z': request_signal(app, SIGCONT); return;
            case '+': renice_selected(app, +1); return;
            case '-': renice_selected(app, -1); return;
            default: break;
        }
    } else if (app->view == VIEW_JOBS) {
        switch (ch) {
            case 'p': do_job_action(app, 'p'); return;
            case 'r': do_job_action(app, 'r'); return;
            case 'x': do_job_action(app, 'x'); return;
            case 'l':
            case '\r':
            case '\n':
                open_selected_job_log(app);
                return;
            default: break;
        }
    } else if (app->view == VIEW_HARDWARE) {
        /* Up/Down handled globally */
    } else if (app->view == VIEW_BRIDGE) {
        if (ch == 'R') {
            bridge_request_refresh(&app->bridge);
            app_toast(app, false, "Refreshing KimSystem bridge...");
            return;
        }
        if (ch == '\r' || ch == '\n') {
            pthread_mutex_lock(&app->bridge.lock);
            if (app->bridge.notif_count > 0 && app->notif_sel < app->bridge.notif_count) {
                app->active_notif = app->bridge.notifs[app->notif_sel];
                app->modal = MODAL_NOTIF_VIEW;
            }
            pthread_mutex_unlock(&app->bridge.lock);
            return;
        }
    }
}
