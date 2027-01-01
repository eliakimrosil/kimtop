#include "kimtop.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

static bool read_file_str(const char *path, char *buf, size_t sz) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    size_t n = fread(buf, 1, sz - 1, f);
    fclose(f);
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
        buf[--n] = '\0';
    }
    return n > 0;
}

static bool read_file_int(const char *path, int64_t *out) {
    char buf[64];
    if (!read_file_str(path, buf, sizeof(buf))) return false;
    char *end = NULL;
    long long v = strtoll(buf, &end, 10);
    if (end == buf) return false;
    *out = (int64_t)v;
    return true;
}

static int cmp_thermal_desc(const void *a, const void *b) {
    const thermal_zone_t *ta = (const thermal_zone_t *)a;
    const thermal_zone_t *tb = (const thermal_zone_t *)b;
    if (tb->temp_c > ta->temp_c) return 1;
    if (tb->temp_c < ta->temp_c) return -1;
    return strcmp(ta->name, tb->name);
}

static void detect_os_and_cpu(hw_metrics_t *hw) {
    /* Distro from /etc/os-release */
    FILE *f = fopen("/etc/os-release", "r");
    if (f) {
        char line[160];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "PRETTY_NAME=", 12) == 0) {
                char *s = line + 12;
                size_t len = strlen(s);
                while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == '"')) {
                    s[--len] = '\0';
                }
                if (*s == '"') s++;
                snprintf(hw->distro, sizeof(hw->distro), "%.63s", s);
                break;
            }
        }
        fclose(f);
    }
    if (!hw->distro[0]) snprintf(hw->distro, sizeof(hw->distro), "Linux");

    /* CPU model name from /proc/cpuinfo (x86 "model name" or ARM "Model"/"Hardware") */
    f = fopen("/proc/cpuinfo", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "model name", 10) == 0 ||
                strncmp(line, "Model", 5) == 0 ||
                strncmp(line, "Hardware", 8) == 0) {
                char *colon = strchr(line, ':');
                if (colon) {
                    colon++;
                    while (*colon == ' ' || *colon == '\t') colon++;
                    size_t len = strlen(colon);
                    while (len > 0 && (colon[len - 1] == '\n' || colon[len - 1] == '\r' || colon[len - 1] == ' ')) {
                        colon[--len] = '\0';
                    }
                    if (len > 0) {
                        snprintf(hw->cpu_model, sizeof(hw->cpu_model), "%.95s", colon);
                        if (strncmp(line, "model name", 10) == 0) break;
                    }
                }
            }
        }
        fclose(f);
    }
}

static bool read_drm_hwmon_temp(const char *dev_dir, float *out_c) {
    char hwdir[256];
    snprintf(hwdir, sizeof(hwdir), "%.200s/hwmon", dev_dir);
    DIR *d = opendir(hwdir);
    if (!d) return false;
    bool ok = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "hwmon", 5) != 0) continue;
        char tpath[320];
        snprintf(tpath, sizeof(tpath), "%.220s/%.40s/temp1_input", hwdir, ent->d_name);
        int64_t raw = 0;
        if (read_file_int(tpath, &raw) && raw > 0) {
            float tc = (raw > 1000) ? ((float)raw / 1000.0f) : (float)raw;
            if (tc > -20.0f && tc < 140.0f) {
                *out_c = tc;
                ok = true;
                break;
            }
        }
    }
    closedir(d);
    return ok;
}

static void detect_gpu(hw_metrics_t *hw) {
    int64_t v = 0;
    /* 1. Qualcomm Adreno KGSL (Android / KimSystem) */
    if (read_file_int("/sys/class/kgsl/kgsl-3d0/max_gpuclk", &v) ||
        read_file_int("/sys/class/kgsl/kgsl-3d0/clock_mhz", &v)) {
        hw->gpu.available = true;
        hw->gpu.backend = GPU_ADRENO_KGSL;
        snprintf(hw->gpu.name, sizeof(hw->gpu.name), "Adreno GPU (KGSL)");
        snprintf(hw->gpu.sysfs_path, sizeof(hw->gpu.sysfs_path), "/sys/class/kgsl/kgsl-3d0");
        int64_t mx = 0;
        if (read_file_int("/sys/class/kgsl/kgsl-3d0/max_gpuclk", &mx) && mx > 0) {
            hw->gpu.max_clock_mhz = (int)(mx / 1000000LL);
        }
        if (hw->gpu.max_clock_mhz <= 0) hw->gpu.max_clock_mhz = 1200;
        return;
    }

    /* 2. Linux DRM cards (/sys/class/drm/card*) — AMD, Intel, NVIDIA/Nouveau */
    DIR *d = opendir("/sys/class/drm");
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "card", 4) != 0) continue;
        if (strchr(ent->d_name, '-') != NULL) continue; /* skip card0-DP-1 */

        char card_dir[160], dev_dir[192], probe[256];
        snprintf(card_dir, sizeof(card_dir), "/sys/class/drm/%.32s", ent->d_name);
        snprintf(dev_dir, sizeof(dev_dir), "%.160s/device", card_dir);

        /* 2a. AMD amdgpu */
        snprintf(probe, sizeof(probe), "%.192s/gpu_busy_percent", dev_dir);
        if (read_file_int(probe, &v)) {
            hw->gpu.available = true;
            hw->gpu.backend = GPU_AMDGPU;
            snprintf(hw->gpu.name, sizeof(hw->gpu.name), "AMD GPU (amdgpu)");
            snprintf(hw->gpu.sysfs_path, sizeof(hw->gpu.sysfs_path), "%.127s", dev_dir);
            break;
        }

        /* 2b. Intel i915 DRM */
        snprintf(probe, sizeof(probe), "%.160s/gt_cur_freq_mhz", card_dir);
        if (read_file_int(probe, &v)) {
            hw->gpu.available = true;
            hw->gpu.backend = GPU_INTEL_DRM;
            snprintf(hw->gpu.name, sizeof(hw->gpu.name), "Intel GPU (i915)");
            snprintf(hw->gpu.sysfs_path, sizeof(hw->gpu.sysfs_path), "%.127s", card_dir);
            int64_t mx = 0;
            snprintf(probe, sizeof(probe), "%.160s/gt_max_freq_mhz", card_dir);
            if (read_file_int(probe, &mx) && mx > 0) hw->gpu.max_clock_mhz = (int)mx;
            else hw->gpu.max_clock_mhz = 1500;
            break;
        }

        /* 2c. Intel xe DRM */
        snprintf(probe, sizeof(probe), "%.192s/tile0/gt0/freq0/cur_freq", dev_dir);
        if (read_file_int(probe, &v)) {
            hw->gpu.available = true;
            hw->gpu.backend = GPU_INTEL_DRM;
            snprintf(hw->gpu.name, sizeof(hw->gpu.name), "Intel GPU (xe)");
            snprintf(hw->gpu.sysfs_path, sizeof(hw->gpu.sysfs_path), "%.127s", dev_dir);
            int64_t mx = 0;
            snprintf(probe, sizeof(probe), "%.192s/tile0/gt0/freq0/max_freq", dev_dir);
            if (read_file_int(probe, &mx) && mx > 0) hw->gpu.max_clock_mhz = (int)mx;
            else hw->gpu.max_clock_mhz = 1500;
            break;
        }

        /* 2d. NVIDIA / Nouveau DRM (vendor 0x10de + hwmon temp) */
        char vendor[32];
        snprintf(probe, sizeof(probe), "%.192s/vendor", dev_dir);
        float tmp_c = 0.0f;
        if (read_file_str(probe, vendor, sizeof(vendor)) &&
            strcasecmp(vendor, "0x10de") == 0 &&
            read_drm_hwmon_temp(dev_dir, &tmp_c)) {
            hw->gpu.available = true;
            hw->gpu.backend = GPU_NVIDIA_DRM;
            snprintf(hw->gpu.name, sizeof(hw->gpu.name), "NVIDIA GPU (DRM)");
            snprintf(hw->gpu.sysfs_path, sizeof(hw->gpu.sysfs_path), "%.127s", dev_dir);
            break;
        }
    }
    closedir(d);
}

void metrics_init(hw_metrics_t *hw) {
    memset(hw, 0, sizeof(*hw));

    struct utsname u;
    if (uname(&u) == 0) {
        snprintf(hw->hostname, sizeof(hw->hostname), "%.63s", u.nodename);
        snprintf(hw->kernel, sizeof(hw->kernel), "%.47s %.15s", u.release, u.machine);
    } else {
        snprintf(hw->hostname, sizeof(hw->hostname), "localhost");
        snprintf(hw->kernel, sizeof(hw->kernel), "linux");
    }

    detect_os_and_cpu(hw);

    /* Discover CPU cores: prefer cpufreq discovery, fallback to _SC_NPROCESSORS_ONLN */
    long onln = sysconf(_SC_NPROCESSORS_ONLN);
    if (onln < 1) onln = 1;
    if (onln > MAX_CORES) onln = MAX_CORES;

    int found = 0;
    for (int i = 0; i < MAX_CORES; i++) {
        char path[160];
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", i);
        int64_t cur = 0;
        if (read_file_int(path, &cur)) {
            cpu_core_t *c = &hw->cores[found++];
            c->id = i;
            c->has_cpufreq = true;
            c->cur_khz = (int)cur;
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
            int64_t mx = 0;
            if (read_file_int(path, &mx) && mx > 0) c->max_khz = (int)mx;
            else c->max_khz = (int)cur;
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_min_freq", i);
            int64_t mn = 0;
            if (read_file_int(path, &mn) && mn >= 0) c->min_khz = (int)mn;
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", i);
            if (!read_file_str(path, c->governor, sizeof(c->governor))) {
                snprintf(c->governor, sizeof(c->governor), "schedutil");
            }
            if (c->max_khz / 1000 > hw->max_freq_mhz) {
                hw->max_freq_mhz = c->max_khz / 1000;
            }
        }
    }
    if (found == 0) {
        found = (int)onln;
        for (int i = 0; i < found; i++) {
            hw->cores[i].id = i;
            hw->cores[i].has_cpufreq = false;
            hw->cores[i].max_khz = 1000000;
        }
    }
    hw->core_count = found;

    detect_gpu(hw);
}

/* Sample /proc/stat + /proc/loadavg and auto-detect whether /proc/stat actually ticks */
static void sample_proc_stat(hw_metrics_t *hw) {
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "cpu ", 4) == 0) {
            unsigned long long u = 0, ni = 0, sy = 0, id = 0, io = 0, ir = 0, si = 0, st = 0;
            if (sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
                       &u, &ni, &sy, &id, &io, &ir, &si, &st) >= 4) {
                uint64_t busy = u + ni + sy + ir + si + st;
                uint64_t tot = busy + id + io;
                if (hw->has_prev_cpu_stat) {
                    if (tot > hw->prev_cpu_total) {
                        uint64_t dt = tot - hw->prev_cpu_total;
                        uint64_t db = (busy >= hw->prev_cpu_busy) ? (busy - hw->prev_cpu_busy) : 0;
                        hw->sys_cpu_pct = (float)db * 100.0f / (float)dt;
                        if (hw->sys_cpu_pct > 100.0f) hw->sys_cpu_pct = 100.0f;
                        hw->proc_stat_live = true;
                    }
                    /* If tot == prev_cpu_total (PRoot static bind-mount), proc_stat_live stays false */
                }
                hw->prev_cpu_busy = busy;
                hw->prev_cpu_total = tot;
                hw->has_prev_cpu_stat = true;
            }
        } else if (strncmp(line, "cpu", 3) == 0 && isdigit((unsigned char)line[3])) {
            int cid = atoi(line + 3);
            const char *sp = strchr(line, ' ');
            if (!sp) continue;
            unsigned long long u = 0, ni = 0, sy = 0, id = 0, io = 0, ir = 0, si = 0, st = 0;
            if (sscanf(sp + 1, "%llu %llu %llu %llu %llu %llu %llu %llu",
                       &u, &ni, &sy, &id, &io, &ir, &si, &st) >= 4) {
                for (int i = 0; i < hw->core_count; i++) {
                    if (hw->cores[i].id == cid) {
                        cpu_core_t *c = &hw->cores[i];
                        uint64_t busy = u + ni + sy + ir + si + st;
                        uint64_t tot = busy + id + io;
                        if (c->has_prev_stat && tot > c->prev_stat_total) {
                            uint64_t dt = tot - c->prev_stat_total;
                            uint64_t db = (busy >= c->prev_stat_busy) ? (busy - c->prev_stat_busy) : 0;
                            c->usage_pct = (float)db * 100.0f / (float)dt;
                            if (c->usage_pct > 100.0f) c->usage_pct = 100.0f;
                        }
                        c->prev_stat_busy = busy;
                        c->prev_stat_total = tot;
                        c->has_prev_stat = true;
                        break;
                    }
                }
            }
        } else if (strncmp(line, "intr", 4) == 0) {
            break;
        }
    }
    fclose(f);

    if (hw->proc_stat_live) {
        FILE *lf = fopen("/proc/loadavg", "r");
        if (lf) {
            float l1 = 0, l5 = 0, l15 = 0;
            if (fscanf(lf, "%f %f %f", &l1, &l5, &l15) == 3) {
                hw->loadavg[0] = l1;
                hw->loadavg[1] = l5;
                hw->loadavg[2] = l15;
            }
            fclose(lf);
        }
    }
}

static void sample_cpu_cores(hw_metrics_t *hw) {
    float sum_pct = 0.0f;
    int64_t sum_mhz = 0;
    int freq_cores = 0;

    for (int i = 0; i < hw->core_count; i++) {
        cpu_core_t *c = &hw->cores[i];
        if (c->has_cpufreq) {
            char path[160];
            int64_t v = 0;
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", c->id);
            if (read_file_int(path, &v) && v > 0) {
                c->cur_khz = (int)v;
                if (c->cur_khz > c->max_khz) c->max_khz = c->cur_khz;
            }
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/stats/time_in_state", c->id);
            FILE *f = fopen(path, "r");
            if (f) {
                uint64_t wsum = 0, tsum = 0;
                unsigned long long freq = 0, ticks = 0;
                while (fscanf(f, "%llu %llu", &freq, &ticks) == 2) {
                    wsum += (freq / 1000ULL) * ticks;
                    tsum += ticks;
                }
                fclose(f);
                if (c->has_tis && tsum > c->prev_total_ticks) {
                    uint64_t dt = tsum - c->prev_total_ticks;
                    uint64_t dw = wsum - c->prev_weighted_khz;
                    c->eff_khz = (int)((dw / dt) * 1000ULL);
                } else {
                    c->eff_khz = c->cur_khz;
                }
                c->prev_weighted_khz = wsum;
                c->prev_total_ticks = tsum;
                c->has_tis = true;
            } else {
                c->eff_khz = c->cur_khz;
            }

            if (c->max_khz > 0) {
                c->freq_pct = (float)c->cur_khz * 100.0f / (float)c->max_khz;
                if (c->freq_pct > 100.0f) c->freq_pct = 100.0f;
                if (c->freq_pct < 0.0f) c->freq_pct = 0.0f;
            }
            sum_pct += c->freq_pct;
            sum_mhz += c->cur_khz / 1000;
            freq_cores++;
        }
        hist_push(&c->freq_hist, hw->proc_stat_live ? c->usage_pct : c->freq_pct);
    }
    if (freq_cores > 0) {
        hw->avg_freq_pct = sum_pct / (float)freq_cores;
        hw->avg_freq_mhz = (int)(sum_mhz / freq_cores);
    }
}

static void sample_gpu(hw_metrics_t *hw) {
    if (!hw->gpu.available) return;

    char path[224], buf[128];
    int64_t v = 0;

    if (hw->gpu.backend == GPU_ADRENO_KGSL) {
        if (read_file_int("/sys/class/kgsl/kgsl-3d0/clock_mhz", &v)) {
            hw->gpu.clock_mhz = (int)v;
            if (hw->gpu.clock_mhz > hw->gpu.max_clock_mhz) hw->gpu.max_clock_mhz = hw->gpu.clock_mhz;
        }
        if (read_file_int("/sys/class/kgsl/kgsl-3d0/temp", &v)) {
            hw->gpu.temp_c = (v > 1000) ? ((float)v / 1000.0f) : (float)v;
        }
        bool got_busy = false;
        if (read_file_str("/sys/class/kgsl/kgsl-3d0/gpubusy", buf, sizeof(buf))) {
            unsigned long long b = 0, t = 0;
            if (sscanf(buf, "%llu %llu", &b, &t) == 2 && t > 0) {
                float pct = (float)b * 100.0f / (float)t;
                if (pct < 0.0f) pct = 0.0f;
                if (pct > 100.0f) pct = 100.0f;
                hw->gpu.busy_pct = pct;
                got_busy = true;
            }
        }
        if (!got_busy && read_file_str("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage", buf, sizeof(buf))) {
            float pct = 0.0f;
            if (sscanf(buf, "%f", &pct) == 1) {
                if (pct < 0.0f) pct = 0.0f;
                if (pct > 100.0f) pct = 100.0f;
                hw->gpu.busy_pct = pct;
            }
        }
    } else if (hw->gpu.backend == GPU_AMDGPU) {
        snprintf(path, sizeof(path), "%.127s/gpu_busy_percent", hw->gpu.sysfs_path);
        if (read_file_int(path, &v)) {
            hw->gpu.busy_pct = (float)v;
            if (hw->gpu.busy_pct < 0.0f) hw->gpu.busy_pct = 0.0f;
            if (hw->gpu.busy_pct > 100.0f) hw->gpu.busy_pct = 100.0f;
        }
        /* Parse active (*) and max clock from pp_dpm_sclk */
        snprintf(path, sizeof(path), "%.127s/pp_dpm_sclk", hw->gpu.sysfs_path);
        FILE *f = fopen(path, "r");
        if (f) {
            int max_m = 0, cur_m = 0;
            char ln[96];
            while (fgets(ln, sizeof(ln), f)) {
                int idx = 0, mhz = 0;
                if (sscanf(ln, "%d: %dMhz", &idx, &mhz) == 2) {
                    if (mhz > max_m) max_m = mhz;
                    if (strchr(ln, '*') != NULL) cur_m = mhz;
                }
            }
            fclose(f);
            if (cur_m > 0) hw->gpu.clock_mhz = cur_m;
            if (max_m > 0) hw->gpu.max_clock_mhz = max_m;
        }
        float tc = 0.0f;
        if (read_drm_hwmon_temp(hw->gpu.sysfs_path, &tc)) hw->gpu.temp_c = tc;

        int64_t vu = 0, vt = 0;
        snprintf(path, sizeof(path), "%.127s/mem_info_vram_used", hw->gpu.sysfs_path);
        bool hu = read_file_int(path, &vu);
        snprintf(path, sizeof(path), "%.127s/mem_info_vram_total", hw->gpu.sysfs_path);
        bool ht = read_file_int(path, &vt);
        if (hu && ht && vt > 0) {
            hw->gpu.has_vram = true;
            hw->gpu.vram_used_bytes = (uint64_t)vu;
            hw->gpu.vram_total_bytes = (uint64_t)vt;
        }
    } else if (hw->gpu.backend == GPU_INTEL_DRM) {
        snprintf(path, sizeof(path), "%.127s/gt_cur_freq_mhz", hw->gpu.sysfs_path);
        if (!read_file_int(path, &v)) {
            snprintf(path, sizeof(path), "%.127s/tile0/gt0/freq0/cur_freq", hw->gpu.sysfs_path);
            read_file_int(path, &v);
        }
        if (v > 0) hw->gpu.clock_mhz = (int)v;
        if (hw->gpu.max_clock_mhz > 0) {
            hw->gpu.busy_pct = (float)hw->gpu.clock_mhz * 100.0f / (float)hw->gpu.max_clock_mhz;
            if (hw->gpu.busy_pct > 100.0f) hw->gpu.busy_pct = 100.0f;
        }
        char devp[160];
        snprintf(devp, sizeof(devp), "%.127s/device", hw->gpu.sysfs_path);
        float tc = 0.0f;
        if (read_drm_hwmon_temp(devp, &tc) || read_drm_hwmon_temp(hw->gpu.sysfs_path, &tc)) {
            hw->gpu.temp_c = tc;
        }
    } else if (hw->gpu.backend == GPU_NVIDIA_DRM) {
        float tc = 0.0f;
        if (read_drm_hwmon_temp(hw->gpu.sysfs_path, &tc)) hw->gpu.temp_c = tc;
    }

    hist_push(&hw->gpu.busy_hist, hw->gpu.busy_pct);
    float clk_pct = (hw->gpu.max_clock_mhz > 0)
                    ? ((float)hw->gpu.clock_mhz * 100.0f / (float)hw->gpu.max_clock_mhz)
                    : 0.0f;
    hist_push(&hw->gpu.clk_hist, clk_pct);
}

static bool is_cpu_temp_name(const char *name) {
    return strncasecmp(name, "cpu", 3) == 0 ||
           strncasecmp(name, "coretemp", 8) == 0 ||
           strncasecmp(name, "k10temp", 7) == 0 ||
           strncasecmp(name, "zenpower", 8) == 0 ||
           strncasecmp(name, "x86_pkg", 7) == 0 ||
           strcasestr(name, "Tctl") != NULL ||
           strcasestr(name, "Tdie") != NULL;
}

static void add_thermal(hw_metrics_t *hw, const char *name, float tc, float *cpu_max, float *soc_max) {
    if (hw->thermal_count >= MAX_THERMALS) return;
    if (tc < -20.0f || tc > 140.0f) return;

    thermal_zone_t *tz = &hw->thermals[hw->thermal_count++];
    snprintf(tz->name, sizeof(tz->name), "%.47s", name);
    tz->temp_c = tc;

    if (tc > *soc_max) *soc_max = tc;
    if (is_cpu_temp_name(name) && tc > *cpu_max) *cpu_max = tc;
}

static void sample_thermals(hw_metrics_t *hw) {
    hw->thermal_count = 0;
    float cpu_max = 0.0f;
    float soc_max = 0.0f;

    /* 1. /sys/class/thermal/thermal_zone* (Android SoC + x86 ACPI) */
    DIR *d = opendir("/sys/class/thermal");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && hw->thermal_count < MAX_THERMALS) {
            if (strncmp(ent->d_name, "thermal_zone", 12) != 0) continue;
            char tpath[300], npath[300], tname[48];
            snprintf(tpath, sizeof(tpath), "/sys/class/thermal/%.255s/temp", ent->d_name);
            snprintf(npath, sizeof(npath), "/sys/class/thermal/%.255s/type", ent->d_name);
            int64_t raw = 0;
            if (!read_file_int(tpath, &raw)) continue;
            float tc = (raw > 1000 || raw < -1000) ? ((float)raw / 1000.0f) : (float)raw;
            if (!read_file_str(npath, tname, sizeof(tname))) {
                snprintf(tname, sizeof(tname), "%.47s", ent->d_name);
            }
            add_thermal(hw, tname, tc, &cpu_max, &soc_max);
        }
        closedir(d);
    }

    /* 2. /sys/class/hwmon/hwmon* (x86 coretemp, k10temp, amdgpu, nvme, etc.) */
    d = opendir("/sys/class/hwmon");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && hw->thermal_count < MAX_THERMALS) {
            if (strncmp(ent->d_name, "hwmon", 5) != 0) continue;
            char hname[32], npath[300];
            snprintf(npath, sizeof(npath), "/sys/class/hwmon/%.255s/name", ent->d_name);
            if (!read_file_str(npath, hname, sizeof(hname))) {
                snprintf(hname, sizeof(hname), "%.31s", ent->d_name);
            }
            for (int k = 1; k <= 16 && hw->thermal_count < MAX_THERMALS; k++) {
                char ipath[320], lpath[320], lbl[32], full[48];
                snprintf(ipath, sizeof(ipath), "/sys/class/hwmon/%.255s/temp%d_input", ent->d_name, k);
                int64_t raw = 0;
                if (!read_file_int(ipath, &raw)) continue;
                float tc = (raw > 1000 || raw < -1000) ? ((float)raw / 1000.0f) : (float)raw;
                snprintf(lpath, sizeof(lpath), "/sys/class/hwmon/%.255s/temp%d_label", ent->d_name, k);
                if (read_file_str(lpath, lbl, sizeof(lbl))) {
                    snprintf(full, sizeof(full), "%.18s/%.28s", hname, lbl);
                } else {
                    snprintf(full, sizeof(full), "%.38s/T%d", hname, k);
                }
                add_thermal(hw, full, tc, &cpu_max, &soc_max);
            }
        }
        closedir(d);
    }

    if (hw->thermal_count > 1) {
        qsort(hw->thermals, (size_t)hw->thermal_count, sizeof(thermal_zone_t), cmp_thermal_desc);
    }
    if (cpu_max <= 0.0f && soc_max > 0.0f) cpu_max = soc_max;
    hw->cpu_max_temp = cpu_max;
    hw->soc_max_temp = soc_max;
}

static void sample_net(hw_metrics_t *hw) {
    FILE *f = fopen("/proc/net/dev", "r");
    if (!f) {
        hw->net_available = false;
        return;
    }

    hw->net_available = true;
    double now = now_mono();
    double dt = (hw->has_prev_net) ? (now - hw->prev_net_mono) : 0.0;

    net_iface_t prev_copy[MAX_NET_IFACES];
    int prev_cnt = hw->net_iface_count;
    memcpy(prev_copy, hw->net_ifaces, (size_t)prev_cnt * sizeof(net_iface_t));

    int count = 0;
    uint64_t tot_rx = 0, tot_tx = 0;
    char line[256];
    int lineno = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        if (lineno <= 2) continue; /* skip 2 header lines */
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = '\0';
        char *name = line;
        while (*name == ' ' || *name == '\t') name++;
        if (strcmp(name, "lo") == 0) continue;

        unsigned long long rx_b = 0, tx_b = 0;
        if (sscanf(colon + 1, "%llu %*u %*u %*u %*u %*u %*u %*u %llu", &rx_b, &tx_b) == 2) {
            tot_rx += rx_b;
            tot_tx += tx_b;
            if (count < MAX_NET_IFACES) {
                net_iface_t *ni = &hw->net_ifaces[count++];
                memset(ni, 0, sizeof(*ni));
                snprintf(ni->name, sizeof(ni->name), "%.31s", name);
                ni->rx_bytes = rx_b;
                ni->tx_bytes = tx_b;
                if (dt > 0.05) {
                    for (int p = 0; p < prev_cnt; p++) {
                        if (strcmp(prev_copy[p].name, ni->name) == 0) {
                            if (rx_b >= prev_copy[p].rx_bytes)
                                ni->rx_bps = (double)(rx_b - prev_copy[p].rx_bytes) / dt;
                            if (tx_b >= prev_copy[p].tx_bytes)
                                ni->tx_bps = (double)(tx_b - prev_copy[p].tx_bytes) / dt;
                            break;
                        }
                    }
                }
            }
        }
    }
    fclose(f);
    hw->net_iface_count = count;

    if (hw->has_prev_net && dt > 0.05) {
        hw->net_rx_bps = (tot_rx >= hw->prev_net_rx) ? (double)(tot_rx - hw->prev_net_rx) / dt : 0.0;
        hw->net_tx_bps = (tot_tx >= hw->prev_net_tx) ? (double)(tot_tx - hw->prev_net_tx) / dt : 0.0;
        double mbps = (hw->net_rx_bps + hw->net_tx_bps) / (1024.0 * 1024.0);
        float scaled = (float)(mbps * 10.0); /* 10 MB/s = 100% sparkline */
        if (scaled > 100.0f) scaled = 100.0f;
        hist_push(&hw->net_hist, scaled);
    }
    hw->prev_net_rx = tot_rx;
    hw->prev_net_tx = tot_tx;
    hw->prev_net_mono = now;
    hw->has_prev_net = true;
}

static bool is_whole_disk(const char *name) {
    /* Match sd[a-z], vd[a-z], hd[a-z], nvmeXnY (no pZ), mmcblkX (no pZ) */
    size_t n = strlen(name);
    if (n < 3) return false;
    if ((strncmp(name, "sd", 2) == 0 || strncmp(name, "vd", 2) == 0 || strncmp(name, "hd", 2) == 0) &&
        isalpha((unsigned char)name[n - 1])) {
        return true;
    }
    if (strncmp(name, "nvme", 4) == 0 && strchr(name, 'p') == NULL) return true;
    if (strncmp(name, "mmcblk", 6) == 0 && strchr(name, 'p') == NULL) return true;
    return false;
}

static void sample_diskio(hw_metrics_t *hw) {
    FILE *f = fopen("/proc/diskstats", "r");
    if (!f) {
        hw->diskio_available = false;
        return;
    }
    hw->diskio_available = true;
    double now = now_mono();
    double dt = hw->has_prev_diskio ? (now - hw->prev_diskio_mono) : 0.0;

    uint64_t rsect = 0, wsect = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char dev[64];
        unsigned long long rs = 0, ws = 0;
        if (sscanf(line, "%*u %*u %63s %*u %*u %llu %*u %*u %*u %llu", dev, &rs, &ws) == 3) {
            if (is_whole_disk(dev)) {
                rsect += rs;
                wsect += ws;
            }
        }
    }
    fclose(f);

    if (hw->has_prev_diskio && dt > 0.05) {
        hw->disk_read_bps = (rsect >= hw->prev_disk_rsect)
                            ? (double)(rsect - hw->prev_disk_rsect) * 512.0 / dt : 0.0;
        hw->disk_write_bps = (wsect >= hw->prev_disk_wsect)
                             ? (double)(wsect - hw->prev_disk_wsect) * 512.0 / dt : 0.0;
    }
    hw->prev_disk_rsect = rsect;
    hw->prev_disk_wsect = wsect;
    hw->prev_diskio_mono = now;
    hw->has_prev_diskio = true;
}

static void sample_sys_battery(hw_metrics_t *hw) {
    DIR *d = opendir("/sys/class/power_supply");
    if (!d) {
        hw->sys_batt.valid = false;
        return;
    }
    bool found = false;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char tpath[300], typ[32];
        snprintf(tpath, sizeof(tpath), "/sys/class/power_supply/%.255s/type", ent->d_name);
        if (!read_file_str(tpath, typ, sizeof(typ)) || strcmp(typ, "Battery") != 0) continue;

        char p[320];
        int64_t cap = 0;
        snprintf(p, sizeof(p), "/sys/class/power_supply/%.255s/capacity", ent->d_name);
        if (!read_file_int(p, &cap)) continue;

        hw->sys_batt.valid = true;
        hw->sys_batt.from_sysfs = true;
        hw->sys_batt.pct = (int)cap;

        snprintf(p, sizeof(p), "/sys/class/power_supply/%.255s/status", ent->d_name);
        if (!read_file_str(p, hw->sys_batt.status, sizeof(hw->sys_batt.status))) {
            snprintf(hw->sys_batt.status, sizeof(hw->sys_batt.status), "Unknown");
        }
        snprintf(hw->sys_batt.plugged, sizeof(hw->sys_batt.plugged), "%s",
                 strcasecmp(hw->sys_batt.status, "Discharging") == 0 ? "BAT" : "AC");
        snprintf(hw->sys_batt.health, sizeof(hw->sys_batt.health), "OK");

        int64_t raw_t = 0;
        snprintf(p, sizeof(p), "/sys/class/power_supply/%.255s/temp", ent->d_name);
        if (read_file_int(p, &raw_t)) {
            hw->sys_batt.temp_c = (float)raw_t / 10.0f;
        }
        int64_t pw = 0;
        snprintf(p, sizeof(p), "/sys/class/power_supply/%.255s/power_now", ent->d_name);
        if (read_file_int(p, &pw) && pw > 0) {
            hw->sys_batt.power_w = (float)pw / 1000000.0f;
        }
        found = true;
        break;
    }
    closedir(d);
    if (!found) hw->sys_batt.valid = false;
}

static void sample_mem(hw_metrics_t *hw) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return;

    uint64_t total = 0, mfree = 0, avail = 0, buffers = 0, cached = 0, sreclaim = 0;
    uint64_t stotal = 0, sfree = 0;

    char line[128];
    while (fgets(line, sizeof(line), f)) {
        unsigned long long val = 0;
        if (sscanf(line, "MemTotal: %llu kB", &val) == 1) total = val;
        else if (sscanf(line, "MemFree: %llu kB", &val) == 1) mfree = val;
        else if (sscanf(line, "MemAvailable: %llu kB", &val) == 1) avail = val;
        else if (sscanf(line, "Buffers: %llu kB", &val) == 1) buffers = val;
        else if (sscanf(line, "Cached: %llu kB", &val) == 1) cached = val;
        else if (sscanf(line, "SReclaimable: %llu kB", &val) == 1) sreclaim = val;
        else if (sscanf(line, "SwapTotal: %llu kB", &val) == 1) stotal = val;
        else if (sscanf(line, "SwapFree: %llu kB", &val) == 1) sfree = val;
    }
    fclose(f);

    hw->mem.total_kb = total;
    hw->mem.free_kb = mfree;
    hw->mem.avail_kb = avail ? avail : (mfree + buffers + cached);
    hw->mem.used_kb = (total > hw->mem.avail_kb) ? (total - hw->mem.avail_kb) : 0;
    hw->mem.buffers_kb = buffers;
    hw->mem.cached_kb = cached + sreclaim;
    hw->mem.swap_total_kb = stotal;
    hw->mem.swap_free_kb = sfree;
    hw->mem.swap_used_kb = (stotal > sfree) ? (stotal - sfree) : 0;

    hw->mem.used_pct = (total > 0) ? ((float)hw->mem.used_kb * 100.0f / (float)total) : 0.0f;
    hw->mem.swap_pct = (stotal > 0) ? ((float)hw->mem.swap_used_kb * 100.0f / (float)stotal) : 0.0f;
    hist_push(&hw->mem.mem_hist, hw->mem.used_pct);
}

static void sample_disk(disk_info_t *di, const char *mount) {
    snprintf(di->mount, sizeof(di->mount), "%s", mount);
    struct statvfs st;
    if (statvfs(mount, &st) == 0 && st.f_blocks > 0) {
        uint64_t fr = (uint64_t)st.f_frsize;
        di->total_bytes = (uint64_t)st.f_blocks * fr;
        di->avail_bytes = (uint64_t)st.f_bavail * fr;
        uint64_t free_b = (uint64_t)st.f_bfree * fr;
        di->used_bytes = (di->total_bytes > free_b) ? (di->total_bytes - free_b) : 0;
        di->used_pct = (di->total_bytes > 0)
                       ? ((float)di->used_bytes * 100.0f / (float)di->total_bytes)
                       : 0.0f;
        di->valid = true;
    } else {
        di->valid = false;
    }
}

void metrics_sample(hw_metrics_t *hw, float proc_cpu_sum_pct) {
    sample_proc_stat(hw);
    sample_cpu_cores(hw);
    sample_gpu(hw);
    sample_thermals(hw);
    sample_net(hw);
    sample_diskio(hw);
    sample_sys_battery(hw);
    sample_mem(hw);
    sample_disk(&hw->disk_root, "/");
    sample_disk(&hw->disk_sdcard, "/sdcard");

    hw->proc_cpu_sum_pct = proc_cpu_sum_pct;
    float norm = (hw->core_count > 0) ? (proc_cpu_sum_pct / (float)hw->core_count) : proc_cpu_sum_pct;
    if (norm > 100.0f) norm = 100.0f;
    if (norm < 0.0f) norm = 0.0f;
    hw->proc_cpu_norm_pct = norm;
    /* Use real kernel /proc/stat CPU% on native Linux, PID-sum normalized on PRoot */
    hist_push(&hw->cpu_hist, hw->proc_stat_live ? hw->sys_cpu_pct : norm);

    struct timespec bt;
    if (clock_gettime(CLOCK_BOOTTIME, &bt) == 0) {
        hw->boottime_sec = (double)bt.tv_sec + (double)bt.tv_nsec * 1e-9;
    }
    hw->last_sample_mono = now_mono();
}
