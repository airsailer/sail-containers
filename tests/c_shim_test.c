/* SPDX-License-Identifier: MIT
 *
 * Standalone C unit test for c/avant_lxc_shim.c (run under ASan, UBSan, TSan).
 */

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../c/lxc_abi.h"

extern const char *avant_lxc_last_err(void);
extern void avant_lxc_str_free(char *s);
extern int32_t avant_lxc_validate_name(const char *name);
extern int64_t avant_lxc_open(const char *name, const char *lxcpath);
extern void avant_lxc_close(int64_t handle);
extern int32_t avant_lxc_is_defined(int64_t handle);
extern const char *avant_lxc_state(int64_t handle);
extern int32_t avant_lxc_is_running(int64_t handle);
extern int64_t avant_lxc_init_pid(int64_t handle);
extern int32_t avant_lxc_start(int64_t handle);
extern int32_t avant_lxc_stop(int64_t handle);
extern int32_t avant_lxc_shutdown(int64_t handle, int32_t timeout_sec);
extern int32_t avant_lxc_reboot(int64_t handle, int32_t timeout_sec);
extern int32_t avant_lxc_destroy(int64_t handle, int32_t with_snapshots);
extern char *avant_lxc_get_cgroup_item(int64_t handle, const char *subsys);
extern int32_t avant_lxc_set_cgroup_item(int64_t handle, const char *subsys, const char *value);
extern int32_t avant_lxc_create_download(int64_t handle, const char *dist, const char *release, const char *arch, const char *bdevtype, const char *vg, const char *thinpool, const char *fstype, uint64_t fssize_bytes);
extern int32_t avant_lxc_clone(int64_t handle, const char *newname, const char *lxcpath, const char *bdevtype, uint64_t newsize_bytes, int32_t snapshot);
extern int32_t avant_lxc_attach_exec(int64_t handle, const char *program, const char *argv_nul, int32_t argv_nul_len, int32_t argc);
extern int32_t avant_lxc_ext4_online_resize(int64_t init_pid, const char *lv_path);
extern int32_t avant_lxc_atomic_write_file(const char *path, const char *data, int64_t len, int32_t mode);
extern int32_t avant_lxc_host_cpu_count(void);
extern int64_t avant_lxc_host_mem_mb(void);

static void *thread_worker(void *arg) {
    (void)arg;
    for (int i = 0; i < 200; i++) {
        assert(avant_lxc_is_defined(0) == -1);
        assert(strstr(avant_lxc_last_err(), "invalid") != NULL);
        assert(avant_lxc_validate_name("../evil") == 0);
        assert(avant_lxc_validate_name("web-01.prod") == 1);
    }
    return NULL;
}

int main(void) {
    /* 1. Name validation */
    assert(avant_lxc_validate_name("web-01") == 1);
    assert(avant_lxc_validate_name("api_v2.prod") == 1);
    assert(avant_lxc_validate_name("") == 0);
    assert(avant_lxc_validate_name(NULL) == 0);
    assert(avant_lxc_validate_name(".hidden") == 0);
    assert(avant_lxc_validate_name("-dash") == 0);
    assert(avant_lxc_validate_name("a..b") == 0);
    assert(avant_lxc_validate_name("a/b") == 0);
    assert(avant_lxc_validate_name("a b") == 0);

    /* 2. Invalid/closed handle safety across all handle-taking entrypoints */
    assert(avant_lxc_is_defined(0) == -1);
    assert(avant_lxc_is_defined(-1) == -1);
    assert(avant_lxc_is_defined(12345) == -1);
    assert(avant_lxc_state(0) == NULL);
    assert(avant_lxc_is_running(0) == -1);
    assert(avant_lxc_init_pid(0) == -1);
    assert(avant_lxc_start(0) == -1);
    assert(avant_lxc_stop(0) == -1);
    assert(avant_lxc_shutdown(0, 5) == -1);
    assert(avant_lxc_reboot(0, 5) == -1);
    assert(avant_lxc_destroy(0, 1) == -1);
    assert(avant_lxc_get_cgroup_item(0, "memory.current") == NULL);
    assert(avant_lxc_set_cgroup_item(0, "memory.max", "512M") == -1);
    assert(avant_lxc_create_download(0, "debian", "trixie", "amd64", "dir", "", "", "ext4", 0) == -1);
    assert(avant_lxc_clone(0, "dest", "/var/lib/lxc", "dir", 0, 0) == -1);
    assert(avant_lxc_clone(0, "../evil", "/var/lib/lxc", "dir", 0, 0) == -1);
    assert(avant_lxc_attach_exec(0, "/bin/true", "/bin/true\0", 10, 1) == -1);
    assert(avant_lxc_attach_exec(0, NULL, NULL, 0, 0) == -1);
    assert(strlen(avant_lxc_last_err()) > 0);
    avant_lxc_str_free(NULL);
    avant_lxc_close(0);
    avant_lxc_close(12345);

    /* 3. Invalid open name rejected before dlopen */
    assert(avant_lxc_open("../etc/passwd", "/var/lib/lxc") == 0);
    assert(strstr(avant_lxc_last_err(), "invalid container name") != NULL);

    /* 4. Online resize validation */
    assert(avant_lxc_ext4_online_resize(0, "/dev/vg/test") == -1);
    assert(avant_lxc_ext4_online_resize(1, "/dev/vg/test") == -1);
    assert(avant_lxc_ext4_online_resize(999999, NULL) == -1);
    assert(avant_lxc_ext4_online_resize(999999, "relative/path") == -1);
    assert(avant_lxc_ext4_online_resize(999999, "/dev/vg/does-not-exist-999") == -1);

    /* 5. Atomic file write (happy path + error paths) */
    assert(avant_lxc_atomic_write_file(NULL, "x", 1, 0644) == -1);
    assert(avant_lxc_atomic_write_file("/tmp/x", NULL, 1, 0644) == -1);
    assert(avant_lxc_atomic_write_file("/tmp/x", "x", -1, 0644) == -1);
    assert(avant_lxc_atomic_write_file("/no-such-dir-99999/config", "x", 1, 0644) == -1);
    char dir_tmpl[] = "/tmp/sail-shim-test-XXXXXX";
    char *dir = mkdtemp(dir_tmpl);
    assert(dir != NULL);
    char fpath[256];
    snprintf(fpath, sizeof(fpath), "%s/config", dir);
    const char *body = "lxc.uts.name = test-ct\n";
    assert(avant_lxc_atomic_write_file(fpath, body, (int64_t)strlen(body), 0644) == 0);

    FILE *fp = fopen(fpath, "rb");
    assert(fp != NULL);
    char buf[128];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';
    assert(strcmp(buf, body) == 0);

    unlink(fpath);
    rmdir(dir);

    /* 6. Host probes */
    assert(avant_lxc_host_cpu_count() >= 1);
    assert(avant_lxc_host_mem_mb() > 0);

    /* 7. Multi-threaded error-buffer isolation (TSan) */
    pthread_t t[4];
    for (int i = 0; i < 4; i++) assert(pthread_create(&t[i], NULL, thread_worker, NULL) == 0);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);

    /* 8. Print ABI offsets for comparison with c_abi_check.c */
    printf("shim     sizeof(struct lxc_container) = %zu\n", sizeof(struct lxc_container));
    printf("shim     offsetof(is_defined)         = %zu\n", offsetof(struct lxc_container, is_defined));
    printf("shim     offsetof(state)              = %zu\n", offsetof(struct lxc_container, state));
    printf("shim     offsetof(is_running)         = %zu\n", offsetof(struct lxc_container, is_running));
    printf("shim     offsetof(init_pid)           = %zu\n", offsetof(struct lxc_container, init_pid));
    printf("shim     offsetof(start)              = %zu\n", offsetof(struct lxc_container, start));
    printf("shim     offsetof(stop)               = %zu\n", offsetof(struct lxc_container, stop));
    printf("shim     offsetof(destroy)            = %zu\n", offsetof(struct lxc_container, destroy));
    printf("shim     offsetof(create)             = %zu\n", offsetof(struct lxc_container, create));
    printf("shim     offsetof(shutdown)           = %zu\n", offsetof(struct lxc_container, shutdown));
    printf("shim     offsetof(get_cgroup_item)    = %zu\n", offsetof(struct lxc_container, get_cgroup_item));
    printf("shim     offsetof(set_cgroup_item)    = %zu\n", offsetof(struct lxc_container, set_cgroup_item));
    printf("shim     offsetof(clone)              = %zu\n", offsetof(struct lxc_container, clone));
    printf("shim     offsetof(attach_run_wait)    = %zu\n", offsetof(struct lxc_container, attach_run_wait));
    printf("shim     offsetof(destroy_snapshots)  = %zu\n", offsetof(struct lxc_container, destroy_with_snapshots));
    printf("shim     offsetof(reboot2)            = %zu\n", offsetof(struct lxc_container, reboot2));
    printf("shim     offsetof(set_timeout)        = %zu\n", offsetof(struct lxc_container, set_timeout));
    printf("shim     sizeof(struct bdev_specs)    = %zu\n", sizeof(struct bdev_specs));
    printf("shim     sizeof(lxc_attach_options_t) = %zu\n", sizeof(lxc_attach_options_t));
    printf("ALL C SHIM TESTS PASSED\n");
    return 0;
}
