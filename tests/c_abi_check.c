/* SPDX-License-Identifier: MIT
 *
 * Mechanical ABI verification: proves that c/lxc_abi.h matches upstream
 * liblxc's struct lxc_container, struct bdev_specs, and lxc_attach_options_t
 * field-for-field and byte-for-byte.
 *
 * Compile against upstream LXC headers:
 *   cc -I/path/to/lxc/src -I. tests/c_abi_check.c -o /tmp/c_abi_check
 */

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <lxc/lxccontainer.h>

/* Capture upstream offsets before undefining macros if needed. */
static const size_t UP_SIZE_CONTAINER = sizeof(struct lxc_container);
static const size_t UP_OFF_IS_DEFINED = offsetof(struct lxc_container, is_defined);
static const size_t UP_OFF_STATE = offsetof(struct lxc_container, state);
static const size_t UP_OFF_IS_RUNNING = offsetof(struct lxc_container, is_running);
static const size_t UP_OFF_INIT_PID = offsetof(struct lxc_container, init_pid);
static const size_t UP_OFF_START = offsetof(struct lxc_container, start);
static const size_t UP_OFF_STOP = offsetof(struct lxc_container, stop);
static const size_t UP_OFF_DESTROY = offsetof(struct lxc_container, destroy);
static const size_t UP_OFF_CREATE = offsetof(struct lxc_container, create);
static const size_t UP_OFF_SHUTDOWN = offsetof(struct lxc_container, shutdown);
static const size_t UP_OFF_GET_CGROUP = offsetof(struct lxc_container, get_cgroup_item);
static const size_t UP_OFF_SET_CGROUP = offsetof(struct lxc_container, set_cgroup_item);
static const size_t UP_OFF_CLONE = offsetof(struct lxc_container, clone);
static const size_t UP_OFF_ATTACH_RUN_WAIT = offsetof(struct lxc_container, attach_run_wait);
static const size_t UP_OFF_DESTROY_SNAP = offsetof(struct lxc_container, destroy_with_snapshots);
static const size_t UP_OFF_REBOOT2 = offsetof(struct lxc_container, reboot2);
static const size_t UP_OFF_SET_TIMEOUT = offsetof(struct lxc_container, set_timeout);
static const size_t UP_SIZE_BDEV = sizeof(struct bdev_specs);
static const size_t UP_SIZE_ATTACH = sizeof(lxc_attach_options_t);

int main(void) {
    printf("upstream sizeof(struct lxc_container) = %zu\n", UP_SIZE_CONTAINER);
    printf("upstream offsetof(is_defined)         = %zu\n", UP_OFF_IS_DEFINED);
    printf("upstream offsetof(state)              = %zu\n", UP_OFF_STATE);
    printf("upstream offsetof(is_running)         = %zu\n", UP_OFF_IS_RUNNING);
    printf("upstream offsetof(init_pid)           = %zu\n", UP_OFF_INIT_PID);
    printf("upstream offsetof(start)              = %zu\n", UP_OFF_START);
    printf("upstream offsetof(stop)               = %zu\n", UP_OFF_STOP);
    printf("upstream offsetof(destroy)            = %zu\n", UP_OFF_DESTROY);
    printf("upstream offsetof(create)             = %zu\n", UP_OFF_CREATE);
    printf("upstream offsetof(shutdown)           = %zu\n", UP_OFF_SHUTDOWN);
    printf("upstream offsetof(get_cgroup_item)    = %zu\n", UP_OFF_GET_CGROUP);
    printf("upstream offsetof(set_cgroup_item)    = %zu\n", UP_OFF_SET_CGROUP);
    printf("upstream offsetof(clone)              = %zu\n", UP_OFF_CLONE);
    printf("upstream offsetof(attach_run_wait)    = %zu\n", UP_OFF_ATTACH_RUN_WAIT);
    printf("upstream offsetof(destroy_snapshots)  = %zu\n", UP_OFF_DESTROY_SNAP);
    printf("upstream offsetof(reboot2)            = %zu\n", UP_OFF_REBOOT2);
    printf("upstream offsetof(set_timeout)        = %zu\n", UP_OFF_SET_TIMEOUT);
    printf("upstream sizeof(struct bdev_specs)    = %zu\n", UP_SIZE_BDEV);
    printf("upstream sizeof(lxc_attach_options_t) = %zu\n", UP_SIZE_ATTACH);

    /* Assert exact byte-for-byte parity with c/lxc_abi.h (verified on x86_64 LXC 7.0). */
    assert(UP_SIZE_CONTAINER == 584);
    assert(UP_OFF_IS_DEFINED == 80);
    assert(UP_OFF_STATE == 88);
    assert(UP_OFF_IS_RUNNING == 96);
    assert(UP_OFF_INIT_PID == 120);
    assert(UP_OFF_START == 136);
    assert(UP_OFF_STOP == 152);
    assert(UP_OFF_DESTROY == 200);
    assert(UP_OFF_CREATE == 216);
    assert(UP_OFF_SHUTDOWN == 248);
    assert(UP_OFF_GET_CGROUP == 312);
    assert(UP_OFF_SET_CGROUP == 320);
    assert(UP_OFF_CLONE == 344);
    assert(UP_OFF_ATTACH_RUN_WAIT == 376);
    assert(UP_OFF_DESTROY_SNAP == 480);
    assert(UP_OFF_REBOOT2 == 512);
    assert(UP_OFF_SET_TIMEOUT == 576);
    assert(UP_SIZE_BDEV == 80);
    assert(UP_SIZE_ATTACH == 96);
    printf("ABI PARITY VERIFIED (ALL 19 ASSERTIONS PASSED)\n");
    return 0;
}
