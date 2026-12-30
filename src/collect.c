/*
 * collect.c - Reads live system stats from /proc and /sys.
 *
 * Every file is read into a fixed buffer with a hard cap, every number is
 * parsed with strtoull/strtod (never sscanf into a fixed buffer), and every
 * string copy is bounds-checked. Missing files (for example no temperature
 * sensors) simply give empty results instead of errors.
 */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE 1

#include "bot29.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/statvfs.h>

#define READ_CAP (256 * 1024)   /* never read more than this from one file */

double mono_now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void safe_copy(char *dst, size_t dstsz, const char *src)
{
    size_t i = 0;
    if (dstsz == 0)
        return;
    if (src != NULL) {
        for (; src[i] != '\0' && i + 1 < dstsz; i++) {
            unsigned char ch = (unsigned char)src[i];
            /* Drop control characters and DEL so nothing read from the
             * system can inject terminal escape sequences into the HUD. */
            dst[i] = (ch < 0x20 || ch == 0x7f) ? '?' : (char)ch;
        }
    }
    dst[i] = '\0';
}

/* Read a whole (small) file into buf, NUL-terminated. Returns length or -1. */
static long read_file(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "re");   /* "e" = close-on-exec */
    size_t n;
    if (f == NULL)
        return -1;
    n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = '\0';
    return (long)n;
}

/* Parse an unsigned integer at *p, skipping leading spaces. Advances *p.
 * Returns 1 on success, 0 if there is no number. */
static int parse_ull(const char **p, unsigned long long *out)
{
    char *end;
    const char *s = *p;
    while (*s == ' ' || *s == '\t')
        s++;
    if (*s < '0' || *s > '9')
        return 0;
    errno = 0;
    *out = strtoull(s, &end, 10);
    if (end == s)
        return 0;
    *p = end;
    return 1;
}

static int parse_double(const char **p, double *out)
{
    char *end;
    const char *s = *p;
    while (*s == ' ' || *s == '\t')
        s++;
    errno = 0;
    *out = strtod(s, &end);
    if (end == s)
        return 0;
    *p = end;
    return 1;
}

/* Return a pointer to the start of the next line, or NULL at the end. */
static const char *next_line(const char *p)
{
    const char *nl = strchr(p, '\n');
    return nl ? nl + 1 : NULL;
}

/* ---------------------------------------------------------------- CPU */

/*
 * One /proc/stat cpu line: "cpu  user nice system idle iowait irq softirq
 * steal guest guest_nice". guest time is already included in user, so we
 * only add the first 8 fields to the total.
 */
static int parse_cpu_line(const char *p, CpuTicks *t)
{
    unsigned long long v[10];
    int n = 0;
    while (n < 10 && parse_ull(&p, &v[n]))
        n++;
    if (n < 4)
        return 0;
    {
        unsigned long long total = 0, idle;
        int i;
        for (i = 0; i < n && i < 8; i++)
            total += v[i];   /* ticks are small; 64-bit sum cannot overflow */
        idle = v[3] + (n > 4 ? v[4] : 0);   /* idle + iowait */
        t->total = total;
        t->busy = total - idle;            /* idle <= total, unsigned safe */
    }
    return 1;
}

/* Percentage of busy time between two samples. Returns 0 if no time passed
 * (also covers the first sample) or if a counter went backwards. Linux
 * /proc/stat can report a decrease, for example when iowait drops. */
static double cpu_pct(const CpuTicks *prev, const CpuTicks *cur)
{
    unsigned long long dt, db;
    if (cur->total < prev->total || cur->busy < prev->busy)
        return 0.0;
    dt = cur->total - prev->total;
    db = cur->busy - prev->busy;
    if (dt == 0)
        return 0.0;
    if (db > dt)
        db = dt;   /* counters can be slightly inconsistent; clamp */
    return 100.0 * (double)db / (double)dt;
}

static void collect_cpu(Collector *c, Snapshot *s, const char *buf)
{
    const char *p = buf;
    CpuTicks total = { 0, 0 }, cores[BOT29_MAX_CORES];
    int ncores = 0;
    int have_total = 0;

    while (p != NULL && *p != '\0') {
        if (strncmp(p, "cpu", 3) == 0) {
            const char *q = p + 3;
            if (*q == ' ') {
                have_total = parse_cpu_line(q, &total);
            } else if (*q >= '0' && *q <= '9') {
                unsigned long long idx;
                if (parse_ull(&q, &idx) && ncores < BOT29_MAX_CORES) {
                    if (parse_cpu_line(q, &cores[ncores]))
                        ncores++;
                }
            }
        } else if (have_total && ncores > 0) {
            break;   /* cpu lines are at the top of /proc/stat */
        }
        p = next_line(p);
    }

    s->ncores = ncores;
    if (c->have_prev && have_total) {
        int i;
        s->cpu_total_pct = cpu_pct(&c->prev_total, &total);
        for (i = 0; i < ncores; i++) {
            if (i < c->nprev_cores)
                s->cpu_core_pct[i] = cpu_pct(&c->prev_core[i], &cores[i]);
            else
                s->cpu_core_pct[i] = 0.0;   /* core appeared (hotplug) */
        }
    } else {
        int i;
        s->cpu_total_pct = 0.0;
        for (i = 0; i < ncores; i++)
            s->cpu_core_pct[i] = 0.0;
    }
    c->prev_total = total;
    memcpy(c->prev_core, cores, sizeof cores[0] * (size_t)ncores);
    c->nprev_cores = ncores;
}

/* ---------------------------------------------------------------- RAM */

static void collect_mem(Snapshot *s, const char *buf)
{
    const char *p = buf;
    unsigned long long mt = 0, ma = 0, mf = 0, st = 0, sf = 0, buffers = 0, cached = 0;
    int have_avail = 0;

    while (p != NULL && *p != '\0') {
        const char *colon = strchr(p, ':');
        const char *nl = strchr(p, '\n');
        if (colon != NULL && (nl == NULL || colon < nl)) {
            const char *q = colon + 1;
            unsigned long long kb = 0;
            size_t klen = (size_t)(colon - p);
            if (parse_ull(&q, &kb)) {
                /* values are in kB */
                if (klen == 8 && strncmp(p, "MemTotal", 8) == 0) mt = kb;
                else if (klen == 12 && strncmp(p, "MemAvailable", 12) == 0) { ma = kb; have_avail = 1; }
                else if (klen == 7 && strncmp(p, "MemFree", 7) == 0) mf = kb;
                else if (klen == 7 && strncmp(p, "Buffers", 7) == 0) buffers = kb;
                else if (klen == 6 && strncmp(p, "Cached", 6) == 0) cached = kb;
                else if (klen == 9 && strncmp(p, "SwapTotal", 9) == 0) st = kb;
                else if (klen == 8 && strncmp(p, "SwapFree", 8) == 0) sf = kb;
            }
        }
        p = next_line(p);
    }
    if (!have_avail)   /* very old kernels: approximate like old tools did */
        ma = mf + buffers + cached;
    if (ma > mt)
        ma = mt;

    s->mem_total = mt * 1024ULL;
    s->mem_avail = ma * 1024ULL;
    s->mem_used  = (mt - ma) * 1024ULL;
    s->mem_pct   = mt ? 100.0 * (double)(mt - ma) / (double)mt : 0.0;
    s->swap_total = st * 1024ULL;
    s->swap_free  = sf * 1024ULL;
    s->swap_pct   = st ? 100.0 * (double)(st - (sf < st ? sf : st)) / (double)st : 0.0;
}

/* --------------------------------------------------------------- DISK */

/* File systems that are not real storage. */
static int is_pseudo_fs(const char *t)
{
    static const char *const pseudo[] = {
        "proc", "sysfs", "devtmpfs", "devpts", "tmpfs", "cgroup", "cgroup2",
        "pstore", "securityfs", "selinuxfs", "debugfs", "tracefs", "fusectl",
        "configfs", "bpf", "mqueue", "hugetlbfs", "autofs", "binfmt_misc",
        "rpc_pipefs", "nsfs", "ramfs", "efivarfs", "overlay_root_skip_none",
        "fuse.gvfsd-fuse", "fuse.portal", "squashfs", NULL
    };
    int i;
    for (i = 0; pseudo[i] != NULL; i++)
        if (strcmp(t, pseudo[i]) == 0)
            return 1;
    return 0;
}

/* Decode the octal escapes (\040 for space etc.) used in /proc/self/mounts. */
static void unescape_mount(char *dst, size_t dstsz, const char *src, size_t len)
{
    size_t i = 0, o = 0;
    while (i < len && o + 1 < dstsz) {
        if (src[i] == '\\' && i + 3 < len &&
            src[i+1] >= '0' && src[i+1] <= '3' &&
            src[i+2] >= '0' && src[i+2] <= '7' &&
            src[i+3] >= '0' && src[i+3] <= '7') {
            int v = (src[i+1] - '0') * 64 + (src[i+2] - '0') * 8 + (src[i+3] - '0');
            dst[o++] = (v < 0x20 || v == 0x7f) ? '?' : (char)v;
            i += 4;
        } else {
            unsigned char ch = (unsigned char)src[i++];
            dst[o++] = (ch < 0x20 || ch == 0x7f) ? '?' : (char)ch;
        }
    }
    dst[o] = '\0';
}

/* Multiply a block count by a block size, saturating instead of overflowing. */
static unsigned long long mul_sat(unsigned long long a, unsigned long long b)
{
    if (b != 0 && a > ~0ULL / b)
        return ~0ULL;
    return a * b;
}

static void collect_disks(Snapshot *s, const char *buf)
{
    const char *p = buf;
    s->ndisks = 0;
    while (p != NULL && *p != '\0' && s->ndisks < BOT29_MAX_DISKS) {
        /* line: device mountpoint fstype options dump pass */
        const char *f[3];
        size_t flen[3];
        int nf = 0;
        const char *q = p;
        const char *eol = strchr(p, '\n');
        if (eol == NULL)
            eol = p + strlen(p);
        while (nf < 3 && q < eol) {
            const char *start;
            while (q < eol && *q == ' ')
                q++;
            start = q;
            while (q < eol && *q != ' ')
                q++;
            if (q > start) {
                f[nf] = start;
                flen[nf] = (size_t)(q - start);
                nf++;
            }
        }
        if (nf == 3) {
            char fstype[32] = {0}, mount[BOT29_NAME_LEN] = {0}, rawmount[512] = {0};
            size_t tl = flen[2] < sizeof fstype - 1 ? flen[2] : sizeof fstype - 1;
            int dup = 0, i;
            memcpy(fstype, f[2], tl);
            fstype[tl] = '\0';
            if (flen[1] < sizeof rawmount) {
                memcpy(rawmount, f[1], flen[1]);
                rawmount[flen[1]] = '\0';
                unescape_mount(mount, sizeof mount, rawmount, flen[1]);
            } else {
                mount[0] = '\0';
            }
            for (i = 0; i < s->ndisks; i++)
                if (strcmp(s->disks[i].mount, mount) == 0)
                    dup = 1;   /* bind mounts / duplicates */
            if (!dup && mount[0] != '\0' && !is_pseudo_fs(fstype)) {
                struct statvfs vfs;
                /* statvfs needs the real path; rebuild it unescaped but
                 * keep the original bytes for the syscall. */
                char real[512];
                size_t ri = 0, k;
                for (k = 0; k < flen[1] && ri + 1 < sizeof real; ) {
                    if (rawmount[k] == '\\' && k + 3 < flen[1] &&
                        rawmount[k+1] >= '0' && rawmount[k+1] <= '3' &&
                        rawmount[k+2] >= '0' && rawmount[k+2] <= '7' &&
                        rawmount[k+3] >= '0' && rawmount[k+3] <= '7') {
                        real[ri++] = (char)((rawmount[k+1]-'0')*64 + (rawmount[k+2]-'0')*8 + (rawmount[k+3]-'0'));
                        k += 4;
                    } else {
                        real[ri++] = rawmount[k++];
                    }
                }
                real[ri] = '\0';
                if (statvfs(real, &vfs) == 0 && vfs.f_blocks > 0) {
                    unsigned long long fr = vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize;
                    DiskInfo *d = &s->disks[s->ndisks];
                    unsigned long long used_blocks;
                    unsigned long long denom;
                    d->total_bytes = mul_sat(vfs.f_blocks, fr);
                    d->avail_bytes = mul_sat(vfs.f_bavail, fr);
                    used_blocks = vfs.f_blocks >= vfs.f_bfree ? vfs.f_blocks - vfs.f_bfree : 0;
                    d->used_bytes = mul_sat(used_blocks, fr);
                    /* df's Use%: used / (used + available) */
                    denom = used_blocks + vfs.f_bavail;
                    d->used_pct = denom ? 100.0 * (double)used_blocks / (double)denom : 0.0;
                    safe_copy(d->mount, sizeof d->mount, mount);
                    safe_copy(d->fstype, sizeof d->fstype, fstype);
                    s->ndisks++;
                }
            }
        }
        p = (*eol == '\0') ? NULL : eol + 1;
    }
}

/* ---------------------------------------------------------------- NET */

static void collect_net(Collector *c, Snapshot *s, const char *buf, double dt)
{
    const char *p = buf;
    int lineno = 0;
    char names[BOT29_MAX_NETS][32] = {{0}};
    unsigned long long rxs[BOT29_MAX_NETS], txs[BOT29_MAX_NETS];
    int n = 0;

    s->nnets = 0;
    s->rx_rate_total = s->tx_rate_total = 0.0;

    while (p != NULL && *p != '\0') {
        lineno++;
        if (lineno > 2) {   /* skip the two header lines */
            const char *colon = strchr(p, ':');
            const char *eol = strchr(p, '\n');
            if (eol == NULL)
                eol = p + strlen(p);
            if (colon != NULL && colon < eol && n < BOT29_MAX_NETS) {
                const char *ns = p;
                size_t nl;
                while (ns < colon && *ns == ' ')
                    ns++;
                nl = (size_t)(colon - ns);
                if (nl > 0 && nl < sizeof names[0]) {
                    char name[32] = {0};
                    const char *q = colon + 1;
                    unsigned long long v[16];
                    int k = 0;
                    memcpy(name, ns, nl);
                    name[nl] = '\0';
                    while (k < 16 && parse_ull(&q, &v[k]))
                        k++;
                    /* fields: rx bytes, packets, errs, drop, fifo, frame,
                     * compressed, multicast, tx bytes, ... so tx bytes = v[8] */
                    if (k >= 9 && strcmp(name, "lo") != 0) {
                        safe_copy(names[n], sizeof names[n], name);
                        rxs[n] = v[0];
                        txs[n] = v[8];
                        n++;
                    }
                }
            }
        }
        p = next_line(p);
    }

    for (int i = 0; i < n; i++) {
        NetInfo *ni = &s->nets[s->nnets];
        double rxr = 0.0, txr = 0.0;
        if (c->have_prev && dt > 0.0) {
            for (int j = 0; j < c->nprev_nets; j++) {
                if (strcmp(c->prev_net_name[j], names[i]) == 0) {
                    /* /proc/net/dev counters are 64-bit on modern kernels.
                     * A decrease means the interface was recreated or its
                     * counter was reset, so that interval's rate is 0. */
                    unsigned long long drx = rxs[i] >= c->prev_rx[j] ? rxs[i] - c->prev_rx[j] : 0;
                    unsigned long long dtx = txs[i] >= c->prev_tx[j] ? txs[i] - c->prev_tx[j] : 0;
                    rxr = (double)drx / dt;
                    txr = (double)dtx / dt;
                    break;
                }
            }
        }
        safe_copy(ni->name, sizeof ni->name, names[i]);
        ni->rx_bytes = rxs[i];
        ni->tx_bytes = txs[i];
        ni->rx_rate = rxr;
        ni->tx_rate = txr;
        s->rx_rate_total += rxr;
        s->tx_rate_total += txr;
        s->nnets++;
    }
    for (int i = 0; i < n; i++) {
        safe_copy(c->prev_net_name[i], sizeof c->prev_net_name[i], names[i]);
        c->prev_rx[i] = rxs[i];
        c->prev_tx[i] = txs[i];
    }
    c->nprev_nets = n;
}

/* -------------------------------------------------------------- TEMPS */

#include <dirent.h>

static int read_milli(const char *path, double *out)
{
    char buf[64];
    const char *p = buf;
    double v;
    if (read_file(path, buf, sizeof buf) <= 0)
        return 0;
    if (!parse_double(&p, &v))
        return 0;
    *out = v;
    return 1;
}

static void add_temp(Snapshot *s, const char *label, double celsius)
{
    if (s->ntemps >= BOT29_MAX_TEMPS)
        return;
    /* sanity: ignore clearly bogus readings (outside -50..200 C) */
    if (celsius < -50.0 || celsius > 200.0)
        return;
    safe_copy(s->temps[s->ntemps].label, sizeof s->temps[s->ntemps].label, label);
    s->temps[s->ntemps].celsius = celsius;
    s->ntemps++;
}

static void collect_temps(Snapshot *s)
{
    DIR *d;
    struct dirent *e;
    s->ntemps = 0;

    /* /sys/class/thermal/thermal_zoneN/{type,temp} (temp in millidegrees) */
    d = opendir("/sys/class/thermal");
    if (d != NULL) {
        while ((e = readdir(d)) != NULL && s->ntemps < BOT29_MAX_TEMPS) {
            char path[320], label[BOT29_NAME_LEN], type[48];
            double mv;
            int n;
            if (strncmp(e->d_name, "thermal_zone", 12) != 0)
                continue;
            n = snprintf(path, sizeof path, "/sys/class/thermal/%s/type", e->d_name);
            if (n < 0 || (size_t)n >= sizeof path)
                continue;
            if (read_file(path, type, sizeof type) > 0) {
                char *nl = strchr(type, '\n');
                if (nl) *nl = '\0';
            } else {
                safe_copy(type, sizeof type, e->d_name);
            }
            n = snprintf(path, sizeof path, "/sys/class/thermal/%s/temp", e->d_name);
            if (n < 0 || (size_t)n >= sizeof path)
                continue;
            if (!read_milli(path, &mv))
                continue;
            n = snprintf(label, sizeof label, "%s", type);
            if (n < 0 || (size_t)n >= sizeof label)
                label[sizeof label - 1] = '\0';
            add_temp(s, label, mv / 1000.0);
        }
        closedir(d);
    }

    /* /sys/class/hwmon/hwmonN/{name,tempM_input,tempM_label} */
    d = opendir("/sys/class/hwmon");
    if (d != NULL) {
        while ((e = readdir(d)) != NULL && s->ntemps < BOT29_MAX_TEMPS) {
            char path[320], chip[48];
            int n, m;
            if (strncmp(e->d_name, "hwmon", 5) != 0)
                continue;
            n = snprintf(path, sizeof path, "/sys/class/hwmon/%s/name", e->d_name);
            if (n < 0 || (size_t)n >= sizeof path)
                continue;
            if (read_file(path, chip, sizeof chip) > 0) {
                char *nl = strchr(chip, '\n');
                if (nl) *nl = '\0';
            } else {
                safe_copy(chip, sizeof chip, e->d_name);
            }
            for (m = 1; m <= 32 && s->ntemps < BOT29_MAX_TEMPS; m++) {
                char lbl[48], label[BOT29_NAME_LEN];
                double mv;
                n = snprintf(path, sizeof path, "/sys/class/hwmon/%s/temp%d_input", e->d_name, m);
                if (n < 0 || (size_t)n >= sizeof path)
                    continue;
                if (!read_milli(path, &mv))
                    continue;
                n = snprintf(path, sizeof path, "/sys/class/hwmon/%s/temp%d_label", e->d_name, m);
                lbl[0] = '\0';
                if (n > 0 && (size_t)n < sizeof path && read_file(path, lbl, sizeof lbl) > 0) {
                    char *nl = strchr(lbl, '\n');
                    if (nl) *nl = '\0';
                }
                if (lbl[0] != '\0')
                    n = snprintf(label, sizeof label, "%s/%s", chip, lbl);
                else
                    n = snprintf(label, sizeof label, "%s/temp%d", chip, m);
                if (n < 0 || (size_t)n >= sizeof label)
                    label[sizeof label - 1] = '\0';
                add_temp(s, label, mv / 1000.0);
            }
        }
        closedir(d);
    }
}

/* --------------------------------------------------------------- main */

void collector_init(Collector *c)
{
    memset(c, 0, sizeof *c);
}

void collect_live(Collector *c, Snapshot *s)
{
    static char buf[READ_CAP];
    double now = mono_now();
    double dt = c->have_prev ? now - c->prev_time : 0.0;

    memset(s, 0, sizeof *s);
    s->demo = 0;
    s->clock_s = (double)time(NULL);

    if (gethostname(s->host, sizeof s->host) != 0)
        safe_copy(s->host, sizeof s->host, "unknown");
    s->host[sizeof s->host - 1] = '\0';
    {
        char clean[BOT29_NAME_LEN];
        safe_copy(clean, sizeof clean, s->host);
        memcpy(s->host, clean, sizeof clean);
    }

    if (read_file("/proc/uptime", buf, sizeof buf) > 0) {
        const char *p = buf;
        parse_double(&p, &s->uptime_s);
    }
    if (read_file("/proc/loadavg", buf, sizeof buf) > 0) {
        const char *p = buf;
        int i;
        for (i = 0; i < 3; i++)
            if (!parse_double(&p, &s->load[i]))
                s->load[i] = 0.0;
    }
    if (read_file("/proc/stat", buf, sizeof buf) > 0)
        collect_cpu(c, s, buf);
    if (read_file("/proc/meminfo", buf, sizeof buf) > 0)
        collect_mem(s, buf);
    if (read_file("/proc/self/mounts", buf, sizeof buf) > 0)
        collect_disks(s, buf);
    if (read_file("/proc/net/dev", buf, sizeof buf) > 0)
        collect_net(c, s, buf, dt);
    collect_temps(s);

    c->prev_time = now;
    c->have_prev = 1;
}
