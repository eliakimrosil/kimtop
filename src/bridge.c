#include "kimtop.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BRIDGE_HOST "127.0.0.1"
#define BRIDGE_PORT 48292
#define HTTP_TIMEOUT_MS 350

/* Raw POSIX HTTP/1.1 request to 127.0.0.1:48292. Caller frees returned body. */
static char *http_request(const char *method, const char *path, const char *body) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return NULL;

    struct timeval tv;
    tv.tv_sec = HTTP_TIMEOUT_MS / 1000;
    tv.tv_usec = (HTTP_TIMEOUT_MS % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(BRIDGE_PORT);
    inet_pton(AF_INET, BRIDGE_HOST, &addr.sin_addr);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return NULL;
    }

    char req[1024];
    int rlen = 0;
    if (body && *body) {
        rlen = snprintf(req, sizeof(req),
            "%s %s HTTP/1.1\r\n"
            "Host: 127.0.0.1:%d\r\n"
            "Content-Type: application/x-www-form-urlencoded\r\n"
            "Content-Length: %zu\r\n"
            "Connection: close\r\n\r\n%s",
            method, path, BRIDGE_PORT, strlen(body), body);
    } else {
        rlen = snprintf(req, sizeof(req),
            "%s %s HTTP/1.1\r\n"
            "Host: 127.0.0.1:%d\r\n"
            "Connection: close\r\n\r\n",
            method, path, BRIDGE_PORT);
    }
    if (rlen <= 0 || rlen >= (int)sizeof(req)) {
        close(fd);
        return NULL;
    }

    ssize_t sent = 0;
    while (sent < rlen) {
        ssize_t n = send(fd, req + sent, (size_t)(rlen - sent), MSG_NOSIGNAL);
        if (n <= 0) {
            close(fd);
            return NULL;
        }
        sent += n;
    }

    size_t cap = 4096, len = 0;
    char *raw = malloc(cap);
    if (!raw) {
        close(fd);
        return NULL;
    }
    for (;;) {
        if (len + 2048 >= cap) {
            if (cap >= 256 * 1024) break; /* safety cap 256KB */
            cap *= 2;
            char *nr = realloc(raw, cap);
            if (!nr) {
                free(raw);
                close(fd);
                return NULL;
            }
            raw = nr;
        }
        ssize_t n = recv(fd, raw + len, cap - len - 1, 0);
        if (n <= 0) break;
        len += (size_t)n;
    }
    close(fd);
    raw[len] = '\0';

    char *hdr_end = strstr(raw, "\r\n\r\n");
    if (!hdr_end) {
        free(raw);
        return NULL;
    }
    *hdr_end = '\0';
    char *payload = hdr_end + 4;
    size_t plen = len - (size_t)(payload - raw);

    bool is_chunked = (strcasestr(raw, "Transfer-Encoding: chunked") != NULL);
    char *out = malloc(plen + 1);
    if (!out) {
        free(raw);
        return NULL;
    }

    if (!is_chunked) {
        memcpy(out, payload, plen);
        out[plen] = '\0';
    } else {
        /* Decode chunked transfer encoding */
        size_t opos = 0;
        char *p = payload;
        while (*p) {
            char *crlf = strstr(p, "\r\n");
            if (!crlf) break;
            unsigned long csz = strtoul(p, NULL, 16);
            p = crlf + 2;
            if (csz == 0) break;
            if ((size_t)(p - payload) + csz > plen) {
                csz = plen - (size_t)(p - payload);
            }
            memcpy(out + opos, p, csz);
            opos += csz;
            p += csz;
            if (p[0] == '\r' && p[1] == '\n') p += 2;
        }
        out[opos] = '\0';
    }

    free(raw);
    return out;
}

static char *read_whole_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0 || sz > 128 * 1024) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = '\0';
    return buf;
}

static void find_latest_log(const char *dir, char *out_path, size_t psz, char *out_mtime, size_t msz) {
    out_path[0] = '\0';
    out_mtime[0] = '\0';
    char logs_dir[320];
    snprintf(logs_dir, sizeof(logs_dir), "%.300s/logs", dir);
    DIR *d = opendir(logs_dir);
    if (!d) return;

    time_t best_t = 0;
    char best_p[384] = "";
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        size_t nlen = strlen(ent->d_name);
        if (nlen < 4 || strcmp(ent->d_name + nlen - 4, ".log") != 0) continue;
        char fp[384];
        snprintf(fp, sizeof(fp), "%.280s/%.96s", logs_dir, ent->d_name);
        struct stat st;
        if (stat(fp, &st) == 0 && S_ISREG(st.st_mode)) {
            if (st.st_mtime >= best_t) {
                best_t = st.st_mtime;
                memcpy(best_p, fp, sizeof(best_p));
            }
        }
    }
    closedir(d);

    if (best_p[0]) {
        snprintf(out_path, psz, "%s", best_p);
        struct tm tm_buf;
        if (localtime_r(&best_t, &tm_buf)) {
            strftime(out_mtime, msz, "%m-%d %H:%M", &tm_buf);
        }
    }
}

static int cmp_jobs(const void *a, const void *b) {
    const job_entry_t *ja = (const job_entry_t *)a;
    const job_entry_t *jb = (const job_entry_t *)b;
    /* Active/scheduled first, then enabled, then by job_id */
    int sa = (ja->scheduled ? 2 : 0) + (ja->enabled ? 1 : 0);
    int sb = (jb->scheduled ? 2 : 0) + (jb->enabled ? 1 : 0);
    if (sa != sb) return sb - sa;
    return ja->job_id - jb->job_id;
}

static void scan_local_automations(job_entry_t *jobs, int *job_count) {
    *job_count = 0;
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/root";

    char auto_root[256];
    snprintf(auto_root, sizeof(auto_root), "%s/Automation", home);
    DIR *d = opendir(auto_root);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *job_count < MAX_JOBS) {
        if (ent->d_name[0] == '.') continue;
        char dirp[256], jsonp[320];
        snprintf(dirp, sizeof(dirp), "%.140s/%.110s", auto_root, ent->d_name);
        snprintf(jsonp, sizeof(jsonp), "%.255s/automation.json", dirp);
        char *txt = read_whole_file(jsonp);
        if (!txt) continue;

        json_val_t *root = json_parse(txt);
        free(txt);
        if (!root || root->type != JSON_OBJ) {
            json_free(root);
            continue;
        }

        job_entry_t *je = &jobs[(*job_count)++];
        memset(je, 0, sizeof(*je));
        je->job_id = (int)json_as_int(json_obj_get(root, "job_id"), 0);
        snprintf(je->name, sizeof(je->name), "%s",
                 json_as_str(json_obj_get(root, "name"), ent->d_name));
        memcpy(je->dir, dirp, sizeof(je->dir));
        snprintf(je->script, sizeof(je->script), "%s",
                 json_as_str(json_obj_get(root, "script"), ""));
        if (je->script[0] == '/') {
            snprintf(je->full_script, sizeof(je->full_script), "%s", je->script);
        } else if (je->script[0]) {
            snprintf(je->full_script, sizeof(je->full_script), "%.250s/%.127s", dirp, je->script);
        }
        snprintf(je->schedule, sizeof(je->schedule), "%s",
                 json_as_str(json_obj_get(root, "schedule"), ""));
        snprintf(je->target_hm, sizeof(je->target_hm), "%s",
                 json_as_str(json_obj_get(root, "target_hm"), ""));
        snprintf(je->network, sizeof(je->network), "%s",
                 json_as_str(json_obj_get(root, "network"), "any"));
        je->period_ms = json_as_int(json_obj_get(root, "period_ms"), 900000);
        je->enabled = json_as_bool(json_obj_get(root, "enabled"), true);
        je->has_venv = json_as_bool(json_obj_get(root, "has_venv"), false);

        find_latest_log(dirp, je->latest_log, sizeof(je->latest_log),
                        je->last_log_mtime, sizeof(je->last_log_mtime));
        json_free(root);
    }
    closedir(d);
}

void bridge_poll_once(bridge_state_t *bs) {
    bridge_status_t st;
    memset(&st, 0, sizeof(st));

    /* 1. /api/status */
    char *sbody = http_request("GET", "/api/status", NULL);
    if (sbody) {
        json_val_t *j = json_parse(sbody);
        free(sbody);
        if (j && j->type == JSON_OBJ) {
            st.online = (strcmp(json_as_str(json_obj_get(j, "status"), ""), "online") == 0);
            snprintf(st.version, sizeof(st.version), "%s",
                     json_as_str(json_obj_get(j, "version"), "?"));
            st.wakelock          = json_as_bool(json_obj_get(j, "wakelock"), false);
            st.audio_pcm_port    = (int)json_as_int(json_obj_get(j, "audio_pcm_port"), 48293);
            st.audio_pcm_streams = (int)json_as_int(json_obj_get(j, "audio_pcm_streams"), 0);
            st.audio_mic_port    = (int)json_as_int(json_obj_get(j, "audio_mic_port"), 48295);
            st.audio_mic_streams = (int)json_as_int(json_obj_get(j, "audio_mic_streams"), 0);
            st.audio_mic_perm    = json_as_bool(json_obj_get(j, "audio_mic_permission"), false);
            st.audio_mic_muted   = json_as_bool(json_obj_get(j, "audio_mic_muted"), false);
            st.camera_port       = (int)json_as_int(json_obj_get(j, "camera_stream_port"), 48296);
            st.camera_streams    = (int)json_as_int(json_obj_get(j, "camera_streams"), 0);
            st.camera_perm       = json_as_bool(json_obj_get(j, "camera_permission"), false);
            snprintf(st.camera_facing, sizeof(st.camera_facing), "%s",
                     json_as_str(json_obj_get(j, "camera_facing"), "?"));
            st.sms_read_perm     = json_as_bool(json_obj_get(j, "sms_read_permission"), false);
            st.sms_send_perm     = json_as_bool(json_obj_get(j, "sms_send_permission"), false);
            st.sms_send_enabled  = json_as_bool(json_obj_get(j, "sms_send_enabled"), false);
            st.sms_unread        = (int)json_as_int(json_obj_get(j, "sms_unread_count"), 0);
            st.jobs_count        = (int)json_as_int(json_obj_get(j, "jobs_count"), 0);
            st.unread_notifs     = (int)json_as_int(json_obj_get(j, "unread_notifications"), 0);
        }
        json_free(j);
    }

    /* 2. /api/battery */
    char *bbody = http_request("GET", "/api/battery", NULL);
    if (bbody) {
        json_val_t *j = json_parse(bbody);
        free(bbody);
        if (j && j->type == JSON_OBJ && json_obj_get(j, "percentage")) {
            st.batt_valid = true;
            st.batt_pct = (int)json_as_int(json_obj_get(j, "percentage"), 0);
            snprintf(st.batt_status, sizeof(st.batt_status), "%s",
                     json_as_str(json_obj_get(j, "status"), "UNKNOWN"));
            snprintf(st.batt_plugged, sizeof(st.batt_plugged), "%s",
                     json_as_str(json_obj_get(j, "plugged"), "UNPLUGGED"));
            snprintf(st.batt_health, sizeof(st.batt_health), "%s",
                     json_as_str(json_obj_get(j, "health"), "UNKNOWN"));
            st.batt_temp_c = (float)json_as_num(json_obj_get(j, "temperature"), 0.0);
        }
        json_free(j);
    }

    /* 3. Local automations merged with live /api/jobs */
    job_entry_t jobs[MAX_JOBS];
    int job_count = 0;
    scan_local_automations(jobs, &job_count);

    char *jbody = http_request("GET", "/api/jobs", NULL);
    if (jbody) {
        json_val_t *arr = json_parse(jbody);
        free(jbody);
        if (arr && arr->type == JSON_ARR) {
            for (size_t i = 0; i < arr->u.arr.len; i++) {
                const json_val_t *item = arr->u.arr.items[i];
                int jid = (int)json_as_int(json_obj_get(item, "id"), -1);
                const char *scr = json_as_str(json_obj_get(item, "script"), "");
                int64_t pms = json_as_int(json_obj_get(item, "period_ms"), 900000);
                const char *net = json_as_str(json_obj_get(item, "network"), "any");

                bool matched = false;
                for (int k = 0; k < job_count; k++) {
                    if (jobs[k].job_id == jid) {
                        jobs[k].scheduled = true;
                        jobs[k].period_ms = pms;
                        if (scr[0]) snprintf(jobs[k].full_script, sizeof(jobs[k].full_script), "%s", scr);
                        matched = true;
                        break;
                    }
                }
                if (!matched && job_count < MAX_JOBS && jid >= 0) {
                    job_entry_t *je = &jobs[job_count++];
                    memset(je, 0, sizeof(*je));
                    je->job_id = jid;
                    je->scheduled = true;
                    je->enabled = true;
                    je->period_ms = pms;
                    snprintf(je->network, sizeof(je->network), "%s", net);
                    snprintf(je->full_script, sizeof(je->full_script), "%s", scr);
                    const char *base = strrchr(scr, '/');
                    snprintf(je->name, sizeof(je->name), "%s", base ? base + 1 : scr);
                    if (base && base > scr) {
                        size_t dlen = (size_t)(base - scr);
                        if (dlen >= sizeof(je->dir)) dlen = sizeof(je->dir) - 1;
                        memcpy(je->dir, scr, dlen);
                        je->dir[dlen] = '\0';
                        find_latest_log(je->dir, je->latest_log, sizeof(je->latest_log),
                                        je->last_log_mtime, sizeof(je->last_log_mtime));
                    }
                }
            }
        }
        json_free(arr);
    }

    if (job_count > 1) {
        qsort(jobs, (size_t)job_count, sizeof(job_entry_t), cmp_jobs);
    }

    /* 4. /api/notifications?limit=12 */
    notif_entry_t notifs[MAX_NOTIFS];
    int notif_count = 0;
    bool push_enabled = false;
    char *nbody = http_request("GET", "/api/notifications?limit=12", NULL);
    if (nbody) {
        json_val_t *root = json_parse(nbody);
        free(nbody);
        if (root && root->type == JSON_OBJ) {
            push_enabled = json_as_bool(json_obj_get(root, "android_push_enabled"), false);
            const json_val_t *arr = json_obj_get(root, "notifications");
            if (arr && arr->type == JSON_ARR) {
                for (size_t i = 0; i < arr->u.arr.len && notif_count < MAX_NOTIFS; i++) {
                    const json_val_t *it = arr->u.arr.items[i];
                    notif_entry_t *ne = &notifs[notif_count++];
                    memset(ne, 0, sizeof(*ne));
                    snprintf(ne->source, sizeof(ne->source), "%s",
                             json_as_str(json_obj_get(it, "source"), "KimSystem"));
                    snprintf(ne->title, sizeof(ne->title), "%s",
                             json_as_str(json_obj_get(it, "title"), "(untitled)"));
                    snprintf(ne->content, sizeof(ne->content), "%s",
                             json_as_str(json_obj_get(it, "content"), ""));
                    snprintf(ne->priority, sizeof(ne->priority), "%s",
                             json_as_str(json_obj_get(it, "priority"), "default"));
                    snprintf(ne->category, sizeof(ne->category), "%s",
                             json_as_str(json_obj_get(it, "category"), "info"));
                    snprintf(ne->timestamp, sizeof(ne->timestamp), "%s",
                             json_as_str(json_obj_get(it, "timestamp"), ""));
                    ne->job_id = (int)json_as_int(json_obj_get(it, "job_id"), -1);
                    ne->is_read = json_as_bool(json_obj_get(it, "is_read"), true);
                }
            }
        }
        json_free(root);
    }

    pthread_mutex_lock(&bs->lock);
    bs->status = st;
    memcpy(bs->jobs, jobs, (size_t)job_count * sizeof(job_entry_t));
    bs->job_count = job_count;
    memcpy(bs->notifs, notifs, (size_t)notif_count * sizeof(notif_entry_t));
    bs->notif_count = notif_count;
    bs->android_push_enabled = push_enabled;
    bs->poll_seq++;
    bs->last_poll_mono = now_mono();
    pthread_mutex_unlock(&bs->lock);
}

static void *bridge_worker(void *arg) {
    bridge_state_t *bs = (bridge_state_t *)arg;
    double last = 0.0;
    while (!bs->stop_flag) {
        double t = now_mono();
        if (bs->refresh_now || last == 0.0 || (t - last) >= 2.0) {
            bs->refresh_now = false;
            bridge_poll_once(bs);
            last = now_mono();
        }
        usleep(100000); /* 100ms sleep for responsive stop/refresh */
    }
    return NULL;
}

void bridge_init(bridge_state_t *bs) {
    memset(bs, 0, sizeof(*bs));
    pthread_mutex_init(&bs->lock, NULL);
}

void bridge_start(bridge_state_t *bs) {
    if (bs->started) return;
    bs->stop_flag = false;
    if (pthread_create(&bs->thread, NULL, bridge_worker, bs) == 0) {
        bs->started = true;
    }
}

void bridge_stop(bridge_state_t *bs) {
    if (!bs->started) return;
    bs->stop_flag = true;
    pthread_join(bs->thread, NULL);
    bs->started = false;
    pthread_mutex_destroy(&bs->lock);
}

void bridge_request_refresh(bridge_state_t *bs) {
    bs->refresh_now = true;
}

bool bridge_set_wakelock(bridge_state_t *bs, bool acquire) {
    char *resp = http_request("POST", "/api/wakelock",
                              acquire ? "action=acquire" : "action=release");
    bool ok = (resp != NULL);
    free(resp);
    if (ok) {
        pthread_mutex_lock(&bs->lock);
        bs->status.wakelock = acquire;
        pthread_mutex_unlock(&bs->lock);
        bs->refresh_now = true;
    }
    return ok;
}

static bool spawn_detached(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    return true;
}

bool bridge_job_action(int job_id, const char *action) {
    /* Run kimsystem-job-scheduler --pause/--resume <id> with short wait */
    char idbuf[24];
    snprintf(idbuf, sizeof(idbuf), "%d", job_id);
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        execlp("kimsystem-job-scheduler", "kimsystem-job-scheduler", action, idbuf, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool bridge_job_force_run(const char *full_script) {
    if (!full_script || !*full_script) return false;
    char *argv[] = { "bash", (char *)full_script, "--force", NULL };
    return spawn_detached(argv);
}

int bridge_read_tail(const char *path, char lines[MAX_LOG_LINES][256], int max_lines) {
    if (!path || !*path || max_lines <= 0) return 0;
    if (max_lines > MAX_LOG_LINES) max_lines = MAX_LOG_LINES;
    FILE *f = fopen(path, "r");
    if (!f) return 0;

    /* Seek to last 32KB if file is huge */
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz > 32768) {
            fseek(f, sz - 32768, SEEK_SET);
            char discard[256];
            (void)fgets(discard, sizeof(discard), f);
        } else {
            rewind(f);
        }
    }

    char ring[MAX_LOG_LINES][256];
    int head = 0, count = 0;
    char buf[512];
    while (fgets(buf, sizeof(buf), f)) {
        size_t len = strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
            buf[--len] = '\0';
        }
        /* Strip ANSI escape codes from log lines so they don't break modal */
        char clean[256];
        size_t ci = 0;
        for (size_t i = 0; i < len && ci < sizeof(clean) - 1; ) {
            if (buf[i] == '\x1b' && buf[i + 1] == '[') {
                i += 2;
                while (i < len && !((buf[i] >= '@' && buf[i] <= '~'))) i++;
                if (i < len) i++;
            } else if ((unsigned char)buf[i] == '\t') {
                clean[ci++] = ' ';
                i++;
            } else if ((unsigned char)buf[i] < 0x20) {
                i++;
            } else {
                clean[ci++] = buf[i++];
            }
        }
        clean[ci] = '\0';
        snprintf(ring[head], 256, "%s", clean);
        head = (head + 1) % max_lines;
        if (count < max_lines) count++;
    }
    fclose(f);

    int start = (head - count + max_lines) % max_lines;
    for (int i = 0; i < count; i++) {
        snprintf(lines[i], 256, "%s", ring[(start + i) % max_lines]);
    }
    return count;
}
