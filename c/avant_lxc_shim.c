/* SPDX-License-Identifier: MIT
 *
 * Thin ABI-safe C shim for liblxc (loaded via dlopen) and Linux container
 * primitives (online ext4 resize ioctl, atomic config writes).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "lxc_abi.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef EXT4_IOC_RESIZE_FS
#define EXT4_IOC_RESIZE_FS _IOW('f', 16, uint64_t)
#endif

#ifndef EXT4_SUPER_MAGIC
#define EXT4_SUPER_MAGIC 0xEF53
#endif

#define MAX_CGROUP_READ_LEN (16 * 1024 * 1024)

/* -------------------------------------------------------------------------
 * Thread-local error reporting
 * ------------------------------------------------------------------------- */

static _Thread_local char g_last_err[1024];

static void set_err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_err, sizeof(g_last_err), fmt, ap);
    va_end(ap);
}

static void clear_err(void) {
    g_last_err[0] = '\0';
}

const char *avant_lxc_last_err(void) {
    return g_last_err;
}

void avant_lxc_str_free(char *s) {
    free(s);
}

/* -------------------------------------------------------------------------
 * Dynamic loading of liblxc.so.1
 * ------------------------------------------------------------------------- */

typedef struct lxc_container *(*fn_lxc_container_new)(const char *name, const char *configpath);
typedef int (*fn_lxc_container_get)(struct lxc_container *c);
typedef int (*fn_lxc_container_put)(struct lxc_container *c);
typedef int (*fn_list_defined_containers)(const char *lxcpath, char ***names, struct lxc_container ***cret);
typedef const char *(*fn_lxc_get_version)(void);
typedef bool (*fn_lxc_has_api_extension)(const char *extension);
typedef bool (*fn_lxc_config_item_is_supported)(const char *key);

typedef struct {
    void *dl_handle;
    fn_lxc_container_new container_new;
    fn_lxc_container_get container_get;
    fn_lxc_container_put container_put;
    fn_list_defined_containers list_defined;
    fn_lxc_get_version get_version;
    fn_lxc_has_api_extension has_api_extension;
    fn_lxc_config_item_is_supported config_item_is_supported;
    bool loaded;
    char load_err[256];
} LxcApi;

static pthread_mutex_t g_api_mu = PTHREAD_MUTEX_INITIALIZER;
static LxcApi g_api;

static bool ensure_liblxc(void) {
    pthread_mutex_lock(&g_api_mu);
    if (g_api.loaded) {
        pthread_mutex_unlock(&g_api_mu);
        return true;
    }

    const char *candidates[] = { "liblxc.so.1", "liblxc.so", NULL };
    void *h = NULL;
    const char *last_dl = NULL;
    for (int i = 0; candidates[i] != NULL; i++) {
        dlerror();
        h = dlopen(candidates[i], RTLD_LAZY | RTLD_LOCAL);
        if (h) break;
        last_dl = dlerror();
    }
    if (!h) {
        snprintf(g_api.load_err, sizeof(g_api.load_err),
                 "failed to load liblxc.so.1: %s", last_dl ? last_dl : "unknown error");
        set_err("%s", g_api.load_err);
        pthread_mutex_unlock(&g_api_mu);
        return false;
    }

    g_api.container_new = (fn_lxc_container_new)dlsym(h, "lxc_container_new");
    g_api.container_get = (fn_lxc_container_get)dlsym(h, "lxc_container_get");
    g_api.container_put = (fn_lxc_container_put)dlsym(h, "lxc_container_put");
    g_api.list_defined = (fn_list_defined_containers)dlsym(h, "list_defined_containers");
    g_api.get_version = (fn_lxc_get_version)dlsym(h, "lxc_get_version");
    g_api.has_api_extension = (fn_lxc_has_api_extension)dlsym(h, "lxc_has_api_extension");
    g_api.config_item_is_supported = (fn_lxc_config_item_is_supported)dlsym(h, "lxc_config_item_is_supported");

    if (!g_api.container_new || !g_api.container_get || !g_api.container_put) {
        dlclose(h);
        snprintf(g_api.load_err, sizeof(g_api.load_err),
                 "liblxc missing required symbols (lxc_container_new / get / put)");
        set_err("%s", g_api.load_err);
        pthread_mutex_unlock(&g_api_mu);
        return false;
    }

    g_api.dl_handle = h;
    g_api.loaded = true;
    g_api.load_err[0] = '\0';
    pthread_mutex_unlock(&g_api_mu);
    return true;
}

int32_t avant_lxc_available(void) {
    clear_err();
    return ensure_liblxc() ? 1 : 0;
}

char *avant_lxc_version(void) {
    clear_err();
    if (!ensure_liblxc()) return NULL;
    if (!g_api.get_version) return strdup("unknown");
    const char *v = g_api.get_version();
    return strdup(v ? v : "unknown");
}

int32_t avant_lxc_has_api_extension(const char *ext) {
    clear_err();
    if (!ext || ext[0] == '\0') return 0;
    if (!ensure_liblxc()) return -1;
    if (!g_api.has_api_extension) return 0;
    return g_api.has_api_extension(ext) ? 1 : 0;
}

int32_t avant_lxc_config_item_supported(const char *key) {
    clear_err();
    if (!key || key[0] == '\0') return 0;
    if (!ensure_liblxc()) return -1;
    if (!g_api.config_item_is_supported) return 0;
    return g_api.config_item_is_supported(key) ? 1 : 0;
}

/* -------------------------------------------------------------------------
 * Input validation
 * ------------------------------------------------------------------------- */

static bool valid_container_name(const char *name) {
    if (!name) return false;
    size_t len = strlen(name);
    if (len == 0 || len > 128) return false;
    if (name[0] == '.' || name[0] == '-') return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        bool ok = (c >= 'a' && c <= 'z') ||
                  (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') ||
                  c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    if (strstr(name, "..") != NULL) return false;
    return true;
}

int32_t avant_lxc_validate_name(const char *name) {
    return valid_container_name(name) ? 1 : 0;
}

/* -------------------------------------------------------------------------
 * Generation-tagged, refcounted handle table (immune to concurrent close UAF)
 * ------------------------------------------------------------------------- */

#define MAX_HANDLES 1024

typedef struct {
    struct lxc_container *c;
    uint64_t gen;
    int refcount;
    bool closed;
} HandleSlot;

static pthread_mutex_t g_handles_mu = PTHREAD_MUTEX_INITIALIZER;
static HandleSlot g_handles[MAX_HANDLES];
static uint64_t g_next_gen = 1;

static int64_t handle_register(struct lxc_container *c) {
    pthread_mutex_lock(&g_handles_mu);
    for (int i = 1; i < MAX_HANDLES; i++) {
        if (!g_handles[i].c && g_handles[i].refcount == 0) {
            uint64_t gen = g_next_gen++;
            if (gen == 0 || gen > ((uint64_t)1 << 52)) {
                gen = 1;
                g_next_gen = 2;
            }
            g_handles[i].c = c;
            g_handles[i].gen = gen;
            g_handles[i].refcount = 1;
            g_handles[i].closed = false;
            pthread_mutex_unlock(&g_handles_mu);
            return (int64_t)((gen << 10) | (uint64_t)i);
        }
    }
    pthread_mutex_unlock(&g_handles_mu);
    return 0;
}

static struct lxc_container *handle_acquire(int64_t id, int *out_idx) {
    if (out_idx) *out_idx = 0;
    if (id <= 0) {
        set_err("invalid container handle");
        return NULL;
    }
    int idx = (int)((uint64_t)id & 0x3FFu);
    uint64_t gen = (uint64_t)id >> 10;
    if (idx <= 0 || idx >= MAX_HANDLES || gen == 0) {
        set_err("invalid container handle");
        return NULL;
    }

    pthread_mutex_lock(&g_handles_mu);
    HandleSlot *slot = &g_handles[idx];
    if (!slot->c || slot->closed || slot->gen != gen) {
        pthread_mutex_unlock(&g_handles_mu);
        set_err("container handle is closed");
        return NULL;
    }
    struct lxc_container *c = slot->c;
    if (!g_api.container_get(c)) {
        pthread_mutex_unlock(&g_handles_mu);
        set_err("failed to retain lxc_container reference");
        return NULL;
    }
    slot->refcount++;
    pthread_mutex_unlock(&g_handles_mu);
    if (out_idx) *out_idx = idx;
    return c;
}

static void handle_release(int idx, struct lxc_container *c) {
    if (c && g_api.container_put) {
        g_api.container_put(c);
    }
    if (idx <= 0 || idx >= MAX_HANDLES) return;

    struct lxc_container *to_put = NULL;
    pthread_mutex_lock(&g_handles_mu);
    HandleSlot *slot = &g_handles[idx];
    if (slot->refcount > 0) {
        slot->refcount--;
    }
    if (slot->refcount == 0 && slot->closed) {
        to_put = slot->c;
        slot->c = NULL;
        slot->gen = 0;
        slot->closed = false;
    }
    pthread_mutex_unlock(&g_handles_mu);

    if (to_put && g_api.container_put) {
        g_api.container_put(to_put);
    }
}

int64_t avant_lxc_open(const char *name, const char *lxcpath) {
    clear_err();
    if (!valid_container_name(name)) {
        set_err("invalid container name: '%s'", name ? name : "(null)");
        return 0;
    }
    if (!ensure_liblxc()) return 0;

    const char *path = (lxcpath && lxcpath[0] != '\0') ? lxcpath : NULL;
    struct lxc_container *c = g_api.container_new(name, path);
    if (!c) {
        set_err("lxc_container_new failed for '%s'", name);
        return 0;
    }

    int64_t id = handle_register(c);
    if (id == 0) {
        g_api.container_put(c);
        set_err("handle table full");
        return 0;
    }
    return id;
}

void avant_lxc_close(int64_t id) {
    if (id <= 0) return;
    int idx = (int)((uint64_t)id & 0x3FFu);
    uint64_t gen = (uint64_t)id >> 10;
    if (idx <= 0 || idx >= MAX_HANDLES || gen == 0) return;

    struct lxc_container *to_put = NULL;
    pthread_mutex_lock(&g_handles_mu);
    HandleSlot *slot = &g_handles[idx];
    if (slot->c && !slot->closed && slot->gen == gen) {
        slot->closed = true;
        if (slot->refcount > 0) {
            slot->refcount--;
        }
        if (slot->refcount == 0) {
            to_put = slot->c;
            slot->c = NULL;
            slot->gen = 0;
            slot->closed = false;
        }
    }
    pthread_mutex_unlock(&g_handles_mu);

    if (to_put && g_api.container_put) {
        g_api.container_put(to_put);
    }
}

/* -------------------------------------------------------------------------
 * Inspection & Lifecycle Operations
 * ------------------------------------------------------------------------- */

int32_t avant_lxc_is_defined(int64_t handle) {
    clear_err();
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;
    int32_t res = c->is_defined(c) ? 1 : 0;
    handle_release(idx, c);
    return res;
}

int32_t avant_lxc_is_running(int64_t handle) {
    clear_err();
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;
    int32_t res = c->is_running(c) ? 1 : 0;
    handle_release(idx, c);
    return res;
}

char *avant_lxc_state(int64_t handle) {
    clear_err();
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return NULL;
    const char *st = c->state(c);
    char *out = strdup(st ? st : "UNKNOWN");
    handle_release(idx, c);
    return out;
}

int64_t avant_lxc_init_pid(int64_t handle) {
    clear_err();
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;
    pid_t pid = c->init_pid(c);
    handle_release(idx, c);
    return (int64_t)pid;
}

int32_t avant_lxc_start(int64_t handle) {
    clear_err();
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;
    c->want_daemonize(c, true);
    c->want_close_all_fds(c, true);
    bool ok = c->start(c, 0, NULL);
    if (!ok) {
        set_err("lxc start failed for '%s': %s (err=%d)",
                c->name ? c->name : "?",
                c->error_string ? c->error_string : "unknown error",
                c->error_num);
    }
    handle_release(idx, c);
    return ok ? 0 : -1;
}

int32_t avant_lxc_stop(int64_t handle) {
    clear_err();
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;
    bool ok = c->stop(c);
    if (ok && c->wait) {
        (void)c->wait(c, "STOPPED", 30);
    }
    if (!ok) {
        set_err("lxc stop failed for '%s': %s (err=%d)",
                c->name ? c->name : "?",
                c->error_string ? c->error_string : "unknown error",
                c->error_num);
    }
    handle_release(idx, c);
    return ok ? 0 : -1;
}

int32_t avant_lxc_shutdown(int64_t handle, int32_t timeout_sec) {
    clear_err();
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;
    bool ok = c->shutdown(c, timeout_sec);
    if (!ok) {
        set_err("lxc shutdown failed for '%s' (timeout=%ds): %s",
                c->name ? c->name : "?",
                timeout_sec,
                c->error_string ? c->error_string : "timeout or error");
    }
    handle_release(idx, c);
    return ok ? 0 : -1;
}

int32_t avant_lxc_reboot(int64_t handle, int32_t timeout_sec) {
    clear_err();
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;
    bool ok = false;
    if (c->reboot2) {
        ok = c->reboot2(c, timeout_sec);
    } else if (c->reboot) {
        ok = c->reboot(c);
    }
    if (!ok) {
        set_err("lxc reboot failed for '%s': %s",
                c->name ? c->name : "?",
                c->error_string ? c->error_string : "unknown error");
    }
    handle_release(idx, c);
    return ok ? 0 : -1;
}

int32_t avant_lxc_destroy(int64_t handle, int32_t with_snapshots) {
    clear_err();
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;
    bool ok = false;
    if (with_snapshots && c->destroy_with_snapshots) {
        ok = c->destroy_with_snapshots(c);
        if (!ok) {
            /* Some LXC builds return false from snapshot_destroy_all when no
             * snapshots directory exists; fall back to plain destroy after a
             * brief pause for udev/LVM release. */
            usleep(100000);
            ok = c->destroy(c);
        }
    } else {
        ok = c->destroy(c);
    }
    if (!ok) {
        set_err("lxc destroy failed for '%s': %s (err=%d)",
                c->name ? c->name : "?",
                c->error_string ? c->error_string : "unknown error",
                c->error_num);
    }
    handle_release(idx, c);
    return ok ? 0 : -1;
}

int32_t avant_lxc_create_download(
    int64_t handle,
    const char *dist,
    const char *release,
    const char *arch,
    const char *bdevtype,
    const char *vg,
    const char *thinpool,
    const char *fstype,
    uint64_t fssize_bytes
) {
    clear_err();
    if (!dist || dist[0] == '\0' || !release || release[0] == '\0') {
        set_err("dist and release are required for download template");
        return -1;
    }
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;

    struct bdev_specs specs;
    memset(&specs, 0, sizeof(specs));
    if (bdevtype && strcmp(bdevtype, "lvm") == 0) {
        specs.fstype = (char *)(fstype && fstype[0] ? fstype : "ext4");
        specs.fssize = fssize_bytes;
        specs.lvm.vg = (char *)(vg && vg[0] ? vg : NULL);
        specs.lvm.thinpool = (char *)(thinpool && thinpool[0] ? thinpool : NULL);
    }

    const char *use_arch = (arch && arch[0]) ? arch : "amd64";
    char *argv[] = {
        "--dist", (char *)dist,
        "--release", (char *)release,
        "--arch", (char *)use_arch,
        NULL
    };

    bool ok = c->create(
        c,
        "download",
        (bdevtype && bdevtype[0]) ? bdevtype : "dir",
        (bdevtype && strcmp(bdevtype, "lvm") == 0) ? &specs : NULL,
        LXC_CREATE_QUIET,
        argv
    );
    if (!ok) {
        set_err("lxc create failed for '%s' (%s/%s/%s): %s (err=%d)",
                c->name ? c->name : "?",
                dist, release, use_arch,
                c->error_string ? c->error_string : "unknown error",
                c->error_num);
    }
    handle_release(idx, c);
    return ok ? 0 : -1;
}

int32_t avant_lxc_clone(
    int64_t handle,
    const char *newname,
    const char *lxcpath,
    const char *bdevtype,
    uint64_t newsize_bytes,
    int32_t snapshot
) {
    clear_err();
    if (!valid_container_name(newname)) {
        set_err("invalid destination container name: '%s'", newname ? newname : "(null)");
        return -1;
    }
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;

    int flags = snapshot ? LXC_CLONE_MAYBE_SNAPSHOT : 0;
    const char *path = (lxcpath && lxcpath[0]) ? lxcpath : NULL;
    const char *bdev = (bdevtype && bdevtype[0]) ? bdevtype : NULL;

    struct lxc_container *cloned = c->clone(c, newname, path, flags, bdev, NULL, newsize_bytes, NULL);
    if (!cloned) {
        set_err("lxc clone '%s' -> '%s' failed: %s (err=%d)",
                c->name ? c->name : "?",
                newname,
                c->error_string ? c->error_string : "unknown error",
                c->error_num);
        handle_release(idx, c);
        return -1;
    }
    g_api.container_put(cloned);
    handle_release(idx, c);
    return 0;
}

char *avant_lxc_get_cgroup_item(int64_t handle, const char *subsys) {
    clear_err();
    if (!subsys || subsys[0] == '\0') {
        set_err("empty cgroup subsystem key");
        return NULL;
    }
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return NULL;

    int len = c->get_cgroup_item(c, subsys, NULL, 0);
    if (len < 0 || len > MAX_CGROUP_READ_LEN) {
        set_err("get_cgroup_item('%s') failed or exceeded limit (len=%d)", subsys, len);
        handle_release(idx, c);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)len + 1);
    if (!buf) {
        set_err("out of memory");
        handle_release(idx, c);
        return NULL;
    }
    int got = c->get_cgroup_item(c, subsys, buf, len + 1);
    if (got < 0) {
        free(buf);
        set_err("get_cgroup_item('%s') read failed", subsys);
        handle_release(idx, c);
        return NULL;
    }
    buf[got < len ? got : len] = '\0';
    handle_release(idx, c);
    return buf;
}

int32_t avant_lxc_set_cgroup_item(int64_t handle, const char *subsys, const char *value) {
    clear_err();
    if (!subsys || !value) {
        set_err("null cgroup key or value");
        return -1;
    }
    int idx = 0;
    struct lxc_container *c = handle_acquire(handle, &idx);
    if (!c) return -1;
    bool ok = c->set_cgroup_item(c, subsys, value);
    if (!ok) {
        set_err("set_cgroup_item('%s', '%s') failed", subsys, value);
    }
    handle_release(idx, c);
    return ok ? 0 : -1;
}

/* Lists defined container names joined by '\n'. Returns empty string if none. */
char *avant_lxc_list_defined(const char *lxcpath) {
    clear_err();
    if (!ensure_liblxc()) return NULL;
    if (!g_api.list_defined) {
        set_err("liblxc missing list_defined_containers");
        return NULL;
    }

    const char *path = (lxcpath && lxcpath[0]) ? lxcpath : NULL;
    char **names = NULL;
    int count = g_api.list_defined(path, &names, NULL);
    if (count < 0) {
        set_err("list_defined_containers failed");
        return NULL;
    }
    if (count == 0 || !names) {
        free(names);
        return strdup("");
    }

    size_t total = 1;
    for (int i = 0; i < count; i++) {
        if (names[i]) total += strlen(names[i]) + 1;
    }
    char *out = (char *)malloc(total);
    if (!out) {
        for (int i = 0; i < count; i++) free(names[i]);
        free(names);
        set_err("out of memory");
        return NULL;
    }
    char *p = out;
    for (int i = 0; i < count; i++) {
        if (names[i]) {
            size_t n = strlen(names[i]);
            if (p != out) *p++ = '\n';
            memcpy(p, names[i], n);
            p += n;
            free(names[i]);
        }
    }
    *p = '\0';
    free(names);
    return out;
}

/* Executes a command inside a running container using attach_run_wait.
 * argv_nul is a NUL-delimited sequence of exactly argc strings consuming
 * all argv_nul_len bytes. Returns exit code (>= 0) or -1 on error. */
int32_t avant_lxc_attach_exec(
    int64_t handle,
    const char *program,
    const char *argv_nul,
    int32_t argv_nul_len,
    int32_t argc
) {
    clear_err();
    if (!program || program[0] == '\0' || argc <= 0 || argc > 256 || !argv_nul || argv_nul_len <= 0) {
        set_err("invalid attach_exec arguments");
        return -1;
    }
    int hidx = 0;
    struct lxc_container *c = handle_acquire(handle, &hidx);
    if (!c) return -1;

    char **argv = (char **)calloc((size_t)argc + 1, sizeof(char *));
    if (!argv) {
        handle_release(hidx, c);
        set_err("out of memory");
        return -1;
    }

    int idx = 0;
    int32_t pos = 0;
    while (idx < argc && pos < argv_nul_len) {
        const char *start = argv_nul + pos;
        const void *nul = memchr(start, '\0', (size_t)(argv_nul_len - pos));
        if (!nul) {
            free(argv);
            handle_release(hidx, c);
            set_err("malformed NUL-delimited argv");
            return -1;
        }
        argv[idx++] = (char *)start;
        pos = (int32_t)((const char *)nul - argv_nul) + 1;
    }
    if (idx != argc || pos != argv_nul_len) {
        free(argv);
        handle_release(hidx, c);
        set_err("argv count or length mismatch (embedded NUL detected)");
        return -1;
    }
    argv[argc] = NULL;

    lxc_attach_options_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.attach_flags = LXC_ATTACH_DEFAULT;
    opts.namespaces = -1;
    opts.personality = LXC_ATTACH_DETECT_PERSONALITY;
    opts.uid = (uid_t)-1;
    opts.gid = (gid_t)-1;
    opts.env_policy = LXC_ATTACH_CLEAR_ENV;
    opts.stdin_fd = 0;
    opts.stdout_fd = 1;
    opts.stderr_fd = 2;
    opts.log_fd = -EBADF;

    int status = c->attach_run_wait(c, &opts, program, (const char *const *)argv);
    free(argv);
    handle_release(hidx, c);

    if (status < 0) {
        set_err("attach_run_wait failed for '%s'", program);
        return -1;
    }
    if (WIFEXITED(status)) return (int32_t)WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + (int32_t)WTERMSIG(status);
    return status;
}

/* -------------------------------------------------------------------------
 * Native Linux Online ext4 Resize via EXT4_IOC_RESIZE_FS on /proc/<pid>/root
 * ------------------------------------------------------------------------- */

int32_t avant_lxc_ext4_online_resize(int64_t init_pid, const char *lv_path) {
    clear_err();
    if (init_pid <= 1) {
        set_err("invalid container init pid: %lld", (long long)init_pid);
        return -1;
    }
    if (!lv_path || lv_path[0] != '/') {
        set_err("invalid LV device path");
        return -1;
    }

    int dev_fd = open(lv_path, O_RDONLY | O_CLOEXEC);
    if (dev_fd < 0) {
        set_err("failed to open LV '%s': %s", lv_path, strerror(errno));
        return -1;
    }

    struct stat dev_st;
    if (fstat(dev_fd, &dev_st) < 0 || !S_ISBLK(dev_st.st_mode)) {
        int e = errno;
        close(dev_fd);
        set_err("'%s' is not a block device (%s)", lv_path, e ? strerror(e) : "wrong mode");
        return -1;
    }

    uint64_t size_bytes = 0;
    if (ioctl(dev_fd, BLKGETSIZE64, &size_bytes) < 0) {
        int e = errno;
        close(dev_fd);
        set_err("BLKGETSIZE64 failed on '%s': %s", lv_path, strerror(e));
        return -1;
    }
    close(dev_fd);

    char root_path[128];
    snprintf(root_path, sizeof(root_path), "/proc/%lld/root", (long long)init_pid);
    int root_fd = open(root_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (root_fd < 0) {
        set_err("failed to open '%s': %s", root_path, strerror(errno));
        return -1;
    }

    /* Verify that /proc/<pid>/root is actually backed by lv_path's block device. */
    struct stat root_st;
    if (fstat(root_fd, &root_st) < 0) {
        int e = errno;
        close(root_fd);
        set_err("fstat('%s') failed: %s", root_path, strerror(e));
        return -1;
    }
    if (root_st.st_dev != dev_st.st_rdev) {
        close(root_fd);
        set_err("device mismatch: '%s' is not mounted on '%s'", root_path, lv_path);
        return -1;
    }

    struct statfs sfs;
    if (fstatfs(root_fd, &sfs) < 0) {
        int e = errno;
        close(root_fd);
        set_err("fstatfs('%s') failed: %s", root_path, strerror(e));
        return -1;
    }
    if ((unsigned long)sfs.f_type != (unsigned long)EXT4_SUPER_MAGIC) {
        close(root_fd);
        set_err("filesystem at '%s' is not ext4 (magic=0x%lx)", root_path, (unsigned long)sfs.f_type);
        return -1;
    }
    if (sfs.f_bsize <= 0) {
        close(root_fd);
        set_err("invalid filesystem block size");
        return -1;
    }

    uint64_t new_blocks = size_bytes / (uint64_t)sfs.f_bsize;
    if (new_blocks == 0) {
        close(root_fd);
        set_err("computed block count is zero for '%s'", lv_path);
        return -1;
    }

    if (ioctl(root_fd, EXT4_IOC_RESIZE_FS, &new_blocks) < 0) {
        int e = errno;
        close(root_fd);
        set_err("EXT4_IOC_RESIZE_FS failed (blocks=%llu): %s",
                (unsigned long long)new_blocks, strerror(e));
        return -1;
    }
    close(root_fd);
    return 0;
}

/* -------------------------------------------------------------------------
 * Atomic file write (write-tmp -> fsync -> rename -> dir fsync) & Host probes
 * ------------------------------------------------------------------------- */

int32_t avant_lxc_atomic_write_file(const char *path, const char *data, int64_t len, int32_t mode) {
    clear_err();
    if (!path || path[0] == '\0' || (!data && len > 0) || len < 0) {
        set_err("invalid arguments to atomic_write_file");
        return -1;
    }

    size_t plen = strlen(path);
    char *tmp_path = (char *)malloc(plen + 32);
    if (!tmp_path) {
        set_err("out of memory");
        return -1;
    }
    snprintf(tmp_path, plen + 32, "%s.tmp.XXXXXX", path);

    int fd = mkstemp(tmp_path);
    if (fd < 0) {
        int e = errno;
        free(tmp_path);
        set_err("mkstemp failed for '%s': %s", path, strerror(e));
        return -1;
    }

    if (fchmod(fd, (mode_t)mode) < 0) {
        int e = errno;
        close(fd);
        unlink(tmp_path);
        free(tmp_path);
        set_err("fchmod failed for '%s': %s", path, strerror(e));
        return -1;
    }

    int64_t written = 0;
    while (written < len) {
        ssize_t n = write(fd, data + written, (size_t)(len - written));
        if (n < 0) {
            if (errno == EINTR) continue;
            int e = errno;
            close(fd);
            unlink(tmp_path);
            free(tmp_path);
            set_err("write failed for '%s': %s", path, strerror(e));
            return -1;
        }
        written += (int64_t)n;
    }

    if (fsync(fd) < 0) {
        int e = errno;
        close(fd);
        unlink(tmp_path);
        free(tmp_path);
        set_err("fsync failed for '%s': %s", path, strerror(e));
        return -1;
    }

    if (close(fd) < 0) {
        int e = errno;
        unlink(tmp_path);
        free(tmp_path);
        set_err("close failed for '%s': %s", path, strerror(e));
        return -1;
    }

    if (rename(tmp_path, path) < 0) {
        int e = errno;
        unlink(tmp_path);
        free(tmp_path);
        set_err("rename failed for '%s': %s", path, strerror(e));
        return -1;
    }
    free(tmp_path);

    /* Best-effort directory fsync for durability. */
    const char *slash = strrchr(path, '/');
    if (slash) {
        size_t dlen = (slash == path) ? 1 : (size_t)(slash - path);
        char *dir = (char *)malloc(dlen + 1);
        if (dir) {
            memcpy(dir, path, dlen);
            dir[dlen] = '\0';
            int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dfd >= 0) {
                (void)fsync(dfd);
                close(dfd);
            }
            free(dir);
        }
    }
    return 0;
}

int32_t avant_lxc_host_cpu_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return (n > 0) ? (int32_t)n : 1;
}

int64_t avant_lxc_host_mem_mb(void) {
    struct sysinfo si;
    if (sysinfo(&si) != 0) return 0;
    uint64_t bytes = (uint64_t)si.totalram * (uint64_t)si.mem_unit;
    return (int64_t)(bytes / (1024ULL * 1024ULL));
}
