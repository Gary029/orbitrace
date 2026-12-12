# NASA cFS on QNX 8.0 with Orbitrace hooks

Status: **runs on QNX 8.0 (QEMU x86_64) next to Orbitrace, 11 Dec 2026.** `core-cpu1 -R PO`
started cleanly (no errors or warnings in its log), 12 apps initialised (SCH_LAB, CI_LAB,
TO_LAB, SAMPLE_APP, LC, CF, HK, HS, SC, MD, CS, sample_lib), and Orbitrace registered the
`SCH_LAB` and `SAMPLE_APP` tasks (SCH_LAB p95 0.32 ms against its 100 ms deadline after
30 s) and the four cFE locks (`ES_DATA_MUTEX`, `CFE_EVS_DataMutex`, `CFE_SB_DataMutex`,
`TBL_REG_MUT`), with a schedule lane for each app. `libsocket.so.4` was not in the SDP's
`usr/lib` but cFS ran without it; the three `libunwind` libraries were copied from the SDP.

**Finding from the first run: priorities.** cFS's OSAL maps its tasks onto QNX priorities
183 to 253 (round robin), far above Orbitrace's own threads (58 to 60) and the demo flight
software (5 to 55). A monitor must outrank what it watches, so a flight integration has to
either run orbitraced's threads above the cFS range or configure OSAL's priority mapping
below them. Not done yet: no fault was injected into cFS, and its tasks were not pinned to
the flight CPU.

## What was built

- Source: `https://github.com/nasa/cFS` (Apache-2.0), cloned with submodules to `/root/cfs-work/cFS` in WSL.
  - bundle `91e78332e3ce88cbd08978deced0f5bb3a01a6bf` (10 Dec 2026)
  - cfe `a80ef819`, osal `0649c747`, psp `a10f8e5b`, sch_lab `78d5b1b2`, sample_app `549fe207`
    (all `v7.0.2-rc2-oss-*`)
- Target: QNX SDP 8.0, x86_64, `qcc -Vgcc_ntox86_64`, release build, EDS off, `sample_defs` mission.
- Output: `build/cfs-qnx/cpu1/` (copied from `build-qnx_x86_64/exe/cpu1`):
  `core-cpu1` (PIE, interpreter `/usr/lib/ldqnx-64.so.2`) and `cf/` with 16 app/lib `.so`
  modules (sch_lab, sample_app, ci_lab, to_lab, cf, cs, ds, fm, hk, hs, lc, md, sc, sample_lib,
  cfe_assert, cfe_testcase), their `.tbl` files and `cfe_es_startup.scr`.
  The build also produces `cpu2` (sample mission default); it is not copied.

## What was ported

Almost nothing had to be. This cFS version already ships QNX support:
`osal/src/os/qnx` (the posix OSAL plus QNX file system code), `osal/src/bsp/generic-qnx`,
`psp/fsw/generic-qnx` and `sample_defs/toolchain-x86_64-qnx-gnu.cmake` (which sets PSP
`generic-qnx`, OSAL `qnx`). The stock tree compiled and linked for QNX 8.0 with zero errors
and zero compiler warnings, so no `pc-linux` derived PSP and no `#ifdef __QNX__` fixes
were needed. The only build change is a make configuration:

- `target-configs.mk`: new config `qnx_x86_64` (`SIMULATION=x86_64-qnx-gnu`, `CFE_EDS_ENABLED=OFF`,
  `MISSIONCONFIG=sample`, release).

The remaining changes are the Orbitrace hooks (all inside `#ifdef ORBITRACE`):

- `sample_defs/arch_build_custom.cmake`: on QNX, if `ORBITRACE_DIR` is set at prep time,
  include `integrations/cfs/orbitrace_cfs.cmake`.
- `cfe/modules/es/fsw/src/cfe_es_perf.c`: `CFE_ES_PerfLogAdd()` calls `OT_CFS_PerfHook()` first.
- `osal/src/os/posix/src/os-impl-mutex.c`: create/delete/take/give call the `OT_CFS_Mutex*` hooks.

All of it is in `qnx-port.patch` (apply from the cFS bundle root with `patch -p1`).
The hook code itself lives here, not in the patch: `orbitrace_cfs.c/.h` and `orbitrace_cfs.cmake`.

## Rebuild

```sh
# in WSL (Ubuntu-22.04), as root
mkdir -p /root/cfs-work && cd /root/cfs-work
git clone --recurse-submodules https://github.com/nasa/cFS.git && cd cFS
git checkout 91e78332e3ce88cbd08978deced0f5bb3a01a6bf && git submodule update --init --recursive
patch -p1 < /mnt/c/Users/marve/orbitrace/integrations/cfs/qnx-port.patch

source /root/qnx800/qnxsdp-env.sh
export ORBITRACE_DIR=/mnt/c/Users/marve/orbitrace   # leave unset for a plain cFS build
make qnx_x86_64.distclean
make qnx_x86_64.prep          # look for "Orbitrace hooks enabled" in the output
make -j8 qnx_x86_64.install   # -> build-qnx_x86_64/exe/cpu1/{core-cpu1,cf/}
rm -rf /mnt/c/Users/marve/orbitrace/build/cfs-qnx && mkdir -p /mnt/c/Users/marve/orbitrace/build/cfs-qnx
cp -r build-qnx_x86_64/exe/cpu1 /mnt/c/Users/marve/orbitrace/build/cfs-qnx/
```

`ORBITRACE_DIR` is cached in the arch build at prep; to switch hooks on/off, `distclean` and prep again.
Check the hooks are linked: `ntox86_64-nm core-cpu1 | grep OT_CFS_`.

## What the Orbitrace hook does

liborbitrace (`lib/liborbitrace/orbitrace.c`) and `orbitrace_cfs.c` are compiled with the
same qcc toolchain into a static library `orbitrace_cfs`, linked into OSAL and so into
`core-cpu1`. Apps are unchanged; the `.so` modules need nothing extra.

**Jobs from perf markers.** cFE apps already wrap each unit of work in
`CFE_ES_PerfLogEntry(id)` / `CFE_ES_PerfLogExit(id)`. For perf IDs in `ot_cfs_tasks[]`, Entry
calls `ot_job_begin()` and Exit calls `ot_job_end()`:

| perf ID | Orbitrace task | period | deadline | critical | release model |
|---|---|---|---|---|---|
| 36 `SCH_LAB_MAIN_TASK_PERF_ID` | `SCH_LAB` | 100 ms | 100 ms | yes | periodic |
| 91 `SAMPLE_APP_PERF_ID` | `SAMPLE_APP` | 5.4 s | 100 ms | no | sporadic |

- The task is registered from the app's own thread on its first marker, so pid/tid are right.
- The first Entry..Exit pair (app init, before the run loop) is skipped.
- Periodic release: anchored at the first job; each job is given the oldest unserved
  ideal release (sch_lab queues timer ticks in a counting semaphore and serves one per job).
  If a wake-up comes earlier than predicted, the anchor moves; if the backlog exceeds 4 periods
  (ticks lost rather than queued), it resyncs to the latest ideal release.
- Sporadic release (sample_app, which waits on the software bus): release = Entry time,
  so Orbitrace sees response time, not queueing delay.
- It runs whether or not the cFE perf log is enabled (the hook sits before the idle check).
- To add apps, add rows with their perf ID (`apps/<app>/config/default_<app>_perfids.h`).
  OT_MAX_TASKS is 16 for all processes together.

**Locks from OSAL mutexes.** For mutexes named in `ot_cfs_default_locks[]`
(`ES_DATA_MUTEX`, `CFE_SB_DataMutex`, `CFE_EVS_DataMutex`, `TBL_REG_MUT`), or in
`$ORBITRACE_CFS_LOCKS` (comma-separated, replaces the default list), `OS_MutSemTake` does
a trylock; on EBUSY it calls `ot_lock_wait`, blocks, then `ot_lock_acquired`. `OS_MutSemGive`
calls `ot_lock_released`. OSAL mutexes are recursive, so only the outermost take/give is
reported. OT_MAX_LOCKS is 8 for all processes together, so keep the list short.

**Never blocks cFS.** On the first hook call the code probes `/orbitrace` with `shm_open`; if
orbitraced has not created it yet, all hooks stay off for the life of the process (no
5 s `ot_attach` wait). Start orbitraced before cFS.

## Running on the target (not done)

1. Copy `build/cfs-qnx/cpu1` to the target, e.g. `/data/cfs/cpu1`.
2. Start orbitraced (so `/dev/shmem/orbitrace` exists).
3. `cd /data/cfs/cpu1 && ./core-cpu1 -R PO` (the PSP maps `/cf` to `./cf`; `-h` lists options).
4. Expect `SCH_LAB` and `SAMPLE_APP` tasks and the four cFE locks in Orbitrace.

## Untested / known gaps

- **Everything at run time.** Not started on QNX: startup, module loading, queues, timers,
  priorities, and whether the hooks report sensible numbers.
- **Target libraries:** `core-cpu1` needs `libsocket.so.4`, `libunwind.so.8`, `libunwind-nto.so.0`,
  `libunwind-x86_64.so.8` (PSP backtrace module). They are in the SDP
  (`$QNX_TARGET/x86_64/usr/lib`) but may not be in the default `mkqnximage` image; copy them or
  set `LD_LIBRARY_PATH`.
- **POSIX message queues:** OSAL queues use `mq_open`; check that the image provides them.
- **Priorities:** cFE sets app priorities and real-time scheduling; running as non-root may fail or
  fall back.
- **Startup script** loads all 13 sample-mission apps; trim `cf/cfe_es_startup.scr` if some
  fail (e.g. CF/SBN networking) or to keep Orbitrace's 16 task slots for other work.
- **Release model:** sch_lab's release estimate assumes the OSAL timer and CLOCK_MONOTONIC
  don't drift apart. sample_app's deadline (100 ms) is an arbitrary choice for illustration.
- **Lock waiters:** if `pthread_mutex_lock` fails after `ot_lock_wait`, the waiter entry stays
  (liborbitrace has no public "stop waiting" call). Only happens on a mutex error.
- Unit tests were not built (`ENABLE_UNIT_TESTS` off for this config).
