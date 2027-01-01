#include "kimtop.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool is_all_digits(const char *s) {
    if (!s || !*s) return false;
    while (*s) {
        if (!isdigit((unsigned char)*s)) return false;
        s++;
    }
    return true;
}

static bool contains_ci(const char *hay, const char *needle) {
    if (!needle || !*needle) return true;
    if (!hay || !*hay) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static proc_cat_t classify_proc(pid_t pid, const char *comm, const char *cmdline) {
    if (pid == getpid()) return CAT_PROTECTED;
    if (strstr(cmdline, "com.kimsystem") || strstr(cmdline, "libproot.so") ||
        strcmp(comm, "com.kimsystem") == 0 || strcmp(comm, "libproot.so") == 0) {
        return CAT_PROTECTED;
    }
    if (strstr(cmdline, "/Automation/") || strstr(cmdline, "automation")) {
        return CAT_AUTO;
    }
    if (strcmp(comm, "crond") == 0 || strcmp(comm, "cloudflared") == 0 ||
        strcmp(comm, "pulseaudio") == 0 || strcmp(comm, "dbus-daemon") == 0 ||
        strcmp(comm, "sshd") == 0 || strcmp(comm, "openbox") == 0 ||
        strcmp(comm, "Xvnc") == 0 || strcmp(comm, "Xorg") == 0 ||
        strstr(cmdline, "kimsystem")) {
        return CAT_SYS;
    }
    return CAT_APP;
}

void proc_init(proc_table_t *pt) {
    memset(pt, 0, sizeof(*pt));
    long tck = sysconf(_SC_CLK_TCK);
    pt->clk_tck = (tck > 0) ? tck : 100;
}

static bool find_prev(const proc_table_t *pt, pid_t pid, uint64_t starttime, proc_prev_t *out) {
    for (int i = 0; i < pt->prev_count; i++) {
        if (pt->prev[i].pid == pid && pt->prev[i].starttime == starttime) {
            *out = pt->prev[i];
            return true;
        }
    }
    return false;
}

static bool read_proc_entry(pid_t pid, proc_entry_t *pe) {
    memset(pe, 0, sizeof(*pe));
    pe->pid = pid;

    char path[96];
    char buf[1024];

    /* 1. /proc/<pid>/stat */
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    if (n == 0) return false;
    buf[n] = '\0';

    char *lp = strchr(buf, '(');
    char *rp = strrchr(buf, ')');
    if (!lp || !rp || rp <= lp) return false;

    size_t clen = (size_t)(rp - lp - 1);
    if (clen >= sizeof(pe->comm)) clen = sizeof(pe->comm) - 1;
    memcpy(pe->comm, lp + 1, clen);
    pe->comm[clen] = '\0';

    /* Fields after ") ":
     * 0:state 1:ppid 2:pgrp 3:session 4:tty_nr 5:tpgid 6:flags
     * 7:minflt 8:cminflt 9:majflt 10:cmajflt 11:utime 12:stime
     * 13:cutime 14:cstime 15:priority 16:nice 17:num_threads 18:itrealvalue 19:starttime
     */
    char state = '?';
    int ppid = 0, nice_v = 0, nthreads = 1;
    unsigned long long utime = 0, stime = 0, starttime = 0;
    int matched = sscanf(rp + 2,
        "%c %d %*d %*d %*d %*d %*u "
        "%*u %*u %*u %*u %llu %llu "
        "%*d %*d %*d %d %d %*d %llu",
        &state, &ppid, &utime, &stime, &nice_v, &nthreads, &starttime);
    if (matched < 7) return false;

    pe->state = state;
    pe->ppid = (pid_t)ppid;
    pe->utime = utime;
    pe->stime = stime;
    pe->nice = nice_v;
    pe->threads = (nthreads > 0) ? nthreads : 1;
    pe->starttime = starttime;

    /* 2. /proc/<pid>/status (Uid, VmRSS, VmSize) */
    snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
    f = fopen(path, "r");
    if (f) {
        char line[160];
        while (fgets(line, sizeof(line), f)) {
            unsigned long long v = 0;
            unsigned int u = 0;
            if (strncmp(line, "Uid:", 4) == 0 && sscanf(line + 4, "%u", &u) == 1) {
                pe->uid = (uid_t)u;
            } else if (strncmp(line, "VmRSS:", 6) == 0 && sscanf(line + 6, "%llu", &v) == 1) {
                pe->rss_kb = v;
            } else if (strncmp(line, "VmSize:", 7) == 0 && sscanf(line + 7, "%llu", &v) == 1) {
                pe->vsize_kb = v;
            }
        }
        fclose(f);
    }

    /* 3. /proc/<pid>/cmdline */
    snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)pid);
    f = fopen(path, "r");
    if (f) {
        size_t rn = fread(pe->cmdline, 1, sizeof(pe->cmdline) - 1, f);
        fclose(f);
        if (rn > 0) {
            while (rn > 0 && pe->cmdline[rn - 1] == '\0') rn--;
            for (size_t i = 0; i < rn; i++) {
                if (pe->cmdline[i] == '\0' || pe->cmdline[i] == '\n' || pe->cmdline[i] == '\r') {
                    pe->cmdline[i] = ' ';
                }
            }
            pe->cmdline[rn] = '\0';
        }
    }
    if (pe->cmdline[0] == '\0') {
        snprintf(pe->cmdline, sizeof(pe->cmdline), "[%s]", pe->comm);
    }

    /* 4. /proc/<pid>/io */
    snprintf(path, sizeof(path), "/proc/%d/io", (int)pid);
    f = fopen(path, "r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof(line), f)) {
            unsigned long long v = 0;
            if (sscanf(line, "rchar: %llu", &v) == 1) pe->io_rchar = v;
            else if (sscanf(line, "wchar: %llu", &v) == 1) pe->io_wchar = v;
            else if (sscanf(line, "read_bytes: %llu", &v) == 1) pe->io_read_bytes = v;
            else if (sscanf(line, "write_bytes: %llu", &v) == 1) pe->io_write_bytes = v;
        }
        fclose(f);
    }

    pe->cat = classify_proc(pe->pid, pe->comm, pe->cmdline);
    return true;
}

void proc_sample(proc_table_t *pt, uint64_t mem_total_kb) {
    DIR *d = opendir("/proc");
    if (!d) return;

    double now = now_mono();
    double dt = (pt->prev_mono > 0.0) ? (now - pt->prev_mono) : 0.0;

    int count = 0;
    int total_threads = 0;
    int running = 0;
    int auto_cnt = 0;
    float total_cpu = 0.0f;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && count < MAX_PROCS) {
        if (!is_all_digits(ent->d_name)) continue;
        pid_t pid = (pid_t)atoi(ent->d_name);
        if (pid <= 0) continue;

        proc_entry_t *pe = &pt->procs[count];
        if (!read_proc_entry(pid, pe)) continue;

        if (mem_total_kb > 0) {
            pe->mem_pct = (float)pe->rss_kb * 100.0f / (float)mem_total_kb;
        }

        uint64_t ticks = pe->utime + pe->stime;
        uint64_t io_tot = pe->io_rchar + pe->io_wchar;
        proc_prev_t pr;
        if (dt > 0.05 && find_prev(pt, pe->pid, pe->starttime, &pr)) {
            if (ticks >= pr.total_ticks) {
                double dsec = (double)(ticks - pr.total_ticks) / (double)pt->clk_tck;
                pe->cpu_pct = (float)(dsec / dt * 100.0);
            }
            if (io_tot >= pr.io_total) {
                pe->io_rate_bps = (double)(io_tot - pr.io_total) / dt;
            }
        }

        total_threads += pe->threads;
        if (pe->state == 'R') running++;
        if (pe->cat == CAT_AUTO) auto_cnt++;
        total_cpu += pe->cpu_pct;
        count++;
    }
    closedir(d);

    pt->count = count;
    pt->total_threads = total_threads;
    pt->running_count = running;
    pt->auto_count = auto_cnt;
    pt->total_cpu_pct = total_cpu;

    /* Save current snapshot as prev for next tick */
    pt->prev_count = count;
    for (int i = 0; i < count; i++) {
        pt->prev[i].pid = pt->procs[i].pid;
        pt->prev[i].starttime = pt->procs[i].starttime;
        pt->prev[i].total_ticks = pt->procs[i].utime + pt->procs[i].stime;
        pt->prev[i].io_total = pt->procs[i].io_rchar + pt->procs[i].io_wchar;
    }
    pt->prev_mono = now;
}

/* Global comparator context (single-threaded UI thread) */
static const proc_table_t *g_sort_pt = NULL;
static sort_col_t          g_sort_col = SORT_CPU;
static bool                g_sort_desc = true;

static int cmp_proc_idx(const void *a, const void *b) {
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    const proc_entry_t *pa = &g_sort_pt->procs[ia];
    const proc_entry_t *pb = &g_sort_pt->procs[ib];
    int cmp = 0;

    switch (g_sort_col) {
        case SORT_CPU:
            if (pa->cpu_pct < pb->cpu_pct) cmp = -1;
            else if (pa->cpu_pct > pb->cpu_pct) cmp = 1;
            else if (pa->rss_kb < pb->rss_kb) cmp = -1;
            else if (pa->rss_kb > pb->rss_kb) cmp = 1;
            break;
        case SORT_MEM:
            if (pa->rss_kb < pb->rss_kb) cmp = -1;
            else if (pa->rss_kb > pb->rss_kb) cmp = 1;
            break;
        case SORT_IO:
            if (pa->io_rate_bps < pb->io_rate_bps) cmp = -1;
            else if (pa->io_rate_bps > pb->io_rate_bps) cmp = 1;
            else if (pa->io_rchar + pa->io_wchar < pb->io_rchar + pb->io_wchar) cmp = -1;
            else if (pa->io_rchar + pa->io_wchar > pb->io_rchar + pb->io_wchar) cmp = 1;
            break;
        case SORT_PID:
            cmp = (pa->pid < pb->pid) ? -1 : (pa->pid > pb->pid ? 1 : 0);
            break;
        case SORT_THREADS:
            cmp = (pa->threads < pb->threads) ? -1 : (pa->threads > pb->threads ? 1 : 0);
            break;
        case SORT_NAME:
            cmp = strcasecmp(pa->comm, pb->comm);
            break;
        default:
            break;
    }
    if (cmp == 0) cmp = (pa->pid < pb->pid) ? -1 : (pa->pid > pb->pid ? 1 : 0);
    return g_sort_desc ? -cmp : cmp;
}

static const char *cat_tag(proc_cat_t c) {
    switch (c) {
        case CAT_PROTECTED: return "CORE";
        case CAT_AUTO:      return "AUTO";
        case CAT_SYS:       return "SYS";
        default:            return "APP";
    }
}

static bool matches_filter(const proc_entry_t *pe, const char *filter) {
    if (!filter || !*filter) return true;
    char pids[16];
    snprintf(pids, sizeof(pids), "%d", (int)pe->pid);
    return contains_ci(pe->comm, filter) ||
           contains_ci(pe->cmdline, filter) ||
           contains_ci(pids, filter) ||
           contains_ci(cat_tag(pe->cat), filter);
}

static void dfs_tree(proc_table_t *pt, int idx, int depth, const char *prefix,
                     bool is_last, bool is_root, bool *visited) {
    if (visited[idx] || pt->view_count >= MAX_PROCS) return;
    visited[idx] = true;

    proc_entry_t *pe = &pt->procs[idx];
    pe->tree_depth = depth;
    if (is_root) {
        pe->tree_prefix[0] = '\0';
    } else {
        snprintf(pe->tree_prefix, sizeof(pe->tree_prefix), "%s%s",
                 prefix, is_last ? "└─" : "├─");
    }
    pt->view_idx[pt->view_count++] = idx;

    /* Find children of this PID */
    int kids[MAX_PROCS];
    int nkids = 0;
    for (int i = 0; i < pt->count; i++) {
        if (!visited[i] && pt->procs[i].ppid == pe->pid && pt->procs[i].pid != pe->pid) {
            kids[nkids++] = i;
        }
    }
    if (nkids > 1) {
        qsort(kids, (size_t)nkids, sizeof(int), cmp_proc_idx);
    }

    char next_prefix[48];
    if (is_root) {
        next_prefix[0] = '\0';
    } else if (strlen(prefix) < sizeof(next_prefix) - 6) {
        snprintf(next_prefix, sizeof(next_prefix), "%s%s", prefix, is_last ? "  " : "│ ");
    } else {
        snprintf(next_prefix, sizeof(next_prefix), "%s", prefix);
    }

    for (int k = 0; k < nkids; k++) {
        dfs_tree(pt, kids[k], depth + 1, next_prefix, (k == nkids - 1), false, visited);
    }
}

void proc_build_view(proc_table_t *pt, sort_col_t sort_col, bool desc, bool tree_mode, const char *filter) {
    g_sort_pt = pt;
    g_sort_col = sort_col;
    g_sort_desc = desc;
    pt->view_count = 0;

    if (tree_mode && (!filter || !*filter)) {
        bool visited[MAX_PROCS] = {0};
        /* Identify root indices (whose ppid is not in pt->procs) */
        int roots[MAX_PROCS];
        int nroots = 0;
        for (int i = 0; i < pt->count; i++) {
            bool has_parent = false;
            for (int j = 0; j < pt->count; j++) {
                if (i != j && pt->procs[j].pid == pt->procs[i].ppid) {
                    has_parent = true;
                    break;
                }
            }
            if (!has_parent) roots[nroots++] = i;
        }
        if (nroots > 1) qsort(roots, (size_t)nroots, sizeof(int), cmp_proc_idx);
        for (int r = 0; r < nroots; r++) {
            dfs_tree(pt, roots[r], 0, "", true, true, visited);
        }
        /* Any remaining cyclic/unvisited nodes */
        for (int i = 0; i < pt->count; i++) {
            if (!visited[i]) dfs_tree(pt, i, 0, "", true, true, visited);
        }
        return;
    }

    for (int i = 0; i < pt->count; i++) {
        pt->procs[i].tree_depth = 0;
        pt->procs[i].tree_prefix[0] = '\0';
        if (matches_filter(&pt->procs[i], filter)) {
            pt->view_idx[pt->view_count++] = i;
        }
    }
    if (pt->view_count > 1) {
        qsort(pt->view_idx, (size_t)pt->view_count, sizeof(int), cmp_proc_idx);
    }
}

bool proc_inspect(pid_t pid, const proc_entry_t *base, proc_detail_t *out) {
    memset(out, 0, sizeof(*out));
    if (base) out->proc = *base;
    else if (!read_proc_entry(pid, &out->proc)) return false;

    char path[96];

    /* CWD */
    snprintf(path, sizeof(path), "/proc/%d/cwd", (int)pid);
    ssize_t n = readlink(path, out->cwd, sizeof(out->cwd) - 1);
    if (n > 0) out->cwd[n] = '\0';
    else snprintf(out->cwd, sizeof(out->cwd), "(unavailable)");

    /* EXE */
    snprintf(path, sizeof(path), "/proc/%d/exe", (int)pid);
    n = readlink(path, out->exe, sizeof(out->exe) - 1);
    if (n > 0) out->exe[n] = '\0';
    else snprintf(out->exe, sizeof(out->exe), "(unavailable)");

    /* Full cmdline */
    snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)pid);
    FILE *f = fopen(path, "r");
    if (f) {
        size_t rn = fread(out->full_cmd, 1, sizeof(out->full_cmd) - 1, f);
        fclose(f);
        while (rn > 0 && out->full_cmd[rn - 1] == '\0') rn--;
        for (size_t i = 0; i < rn; i++) {
            if (out->full_cmd[i] == '\0') out->full_cmd[i] = ' ';
        }
        out->full_cmd[rn] = '\0';
    }
    if (out->full_cmd[0] == '\0') {
        snprintf(out->full_cmd, sizeof(out->full_cmd), "%s", out->proc.cmdline);
    }

    /* Open FD count */
    snprintf(path, sizeof(path), "/proc/%d/fd", (int)pid);
    DIR *d = opendir(path);
    if (d) {
        int fds = 0;
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] != '.') fds++;
        }
        closedir(d);
        out->fd_count = fds;
    } else {
        out->fd_count = -1;
    }

    out->valid = true;
    return true;
}

void proc_match_jobs(const proc_table_t *pt, job_entry_t *jobs, int job_count) {
    for (int j = 0; j < job_count; j++) {
        jobs[j].running_now = false;
        jobs[j].running_pid = 0;
        if (jobs[j].dir[0] == '\0') continue;
        for (int i = 0; i < pt->count; i++) {
            if (strstr(pt->procs[i].cmdline, jobs[j].dir) != NULL) {
                jobs[j].running_now = true;
                jobs[j].running_pid = pt->procs[i].pid;
                break;
            }
        }
    }
}
