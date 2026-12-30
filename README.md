# Sail Containers

Single-node LXC system container engine written in [Avant](https://github.com/avant-lang/avant), backed directly by `liblxc` and designed for predictable bare-metal performance.

## Features

- **Native `liblxc` binding via thin C shim (`c/avant_lxc_shim.c`):** Dynamically loads `liblxc.so.1` at runtime (no build-time `liblxc-dev` required for unit tests or host setup), uses refcounted handles, thread-local error reporting, and `fun blocking` for slow lifecycle operations.
- **LXCFS preflight & health guard:** Verifies active `fuse.lxcfs` mount at `/var/lib/lxcfs`, readable `/var/lib/lxcfs/proc/meminfo`, and installed LXC mount hooks (`00-lxcfs.conf` + `lxc.mount.hook`) before starting containers when `LxcfsPolicy.required` is active.
- **Strict resource tracking with Exclusive & Shared CPU pools:** Tracks RAM (never over-provisioned), host headroom (`reserved_cores`, `reserved_ram_mb`), dedicated physical cores (`cpuset.cpus` + `cpu.max = max`) for exclusive workloads, and an isolated Shared Pool with fractional cgroup v2 quotas (`cpu.max`, e.g., `0.25` of 1 CPU or `2 × 0.25 = 500m`) for budget plans.
- **Atomic Hybrid Config Editor:** Updates managed directives (`lxc.uts.name`, `lxc.start.auto`, `lxc.cgroup2.*`, `lxc.net.*`) via `write-tmp -> fsync -> rename` while strictly preserving custom/unmanaged directives and multi-valued keys (`lxc.include`, `lxc.mount.entry`, `lxc.hook.*`).
- **Dual networking & storage backends:** Supports `IPVLAN L3S + l2proxy` (production default) and `veth-routed` (local default), plus `dir` and `lvm_thin` storage (with `lvs --reportformat json` thin-pool monitoring, native `EXT4_IOC_RESIZE_FS` live online ext4 expansion via `/proc/<pid>/root`, XFS online grow, and offline ext4 shrink protection).
- **Filesystem as single source of truth:** Bootstraps existing CPU and RAM allocations directly from `/var/lib/lxc/*/config` on startup (no secondary database, no split-brain).

## Quick Example

```avant
import sail_containers {
  Client,
  ClientConfig,
  ContainerSpec,
  CpuSpec,
  LxcfsPolicy,
  Network,
  NetworkMode,
  StorageMode
}

fn main {
  cfg = ClientConfig {
    storage_mode: StorageMode.lvm_thin,
    lvm_vg: "vg",
    lvm_thinpool: "airsailer",
    lxcfs_policy: LxcfsPolicy.required,
    reserved_cores: 1,
    shared_pool_cores: 2,
    reserved_ram_mb: 2048
  }
  client = Client.create(cfg)

  spec = ContainerSpec {
    name: "web-01",
    template: "debian",
    distro_release: "trixie",
    cpu: CpuSpec.exclusive(2),
    ram_mb: 2048,
    disk_gb: 20,
    networks: [
      Network {
        mode: NetworkMode.ipvlan_l3s,
        link: "enp1s0",
        ip: "10.0.0.10/23",
        l2proxy: true
      }
    ],
    autostart: true
  }

  _ = client.create(spec)
}
```

## Testing

```bash
# Run Avant unit tests (no root or liblxc required)
avant test tests/test_sail_containers.av

# Run C shim tests under ASan + UBSan and TSan
gcc -Wall -Wextra -Werror -fsanitize=address,undefined -g c/avant_lxc_shim.c tests/c_shim_test.c -ldl -lpthread -o /tmp/sail_shim_asan && /tmp/sail_shim_asan
gcc -Wall -Wextra -Werror -fsanitize=thread -g c/avant_lxc_shim.c tests/c_shim_test.c -ldl -lpthread -o /tmp/sail_shim_tsan && /tmp/sail_shim_tsan
```

## License

MIT — see [LICENSE](LICENSE).
