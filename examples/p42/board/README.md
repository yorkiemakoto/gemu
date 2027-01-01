# Measuring synchronous Pi 5 compute calls

[简体中文](README.zh-CN.md) · [P4.2 results](../../../docs/v3d-p42.md) · [P4.1 workload](../../p41/board/README.md) · [Host replay](../loop/README.md)

On 2027-01-01 an EwokOS Pi 5 2GB executed **23,868 checked native dispatches** through the installed G2D service. The client measured synchronous calls including IPC. A separate reader sampled device activity during one experiment. The running service exposed cumulative statistics and no supported isolated switch to a traced driver. Its CFG0 writes, individual sleeps and hardware completion times remain unknown. The internal driver recorder below was tested offline.

## Check the archive

Use Python 3.8+ from the repository root. These commands require only the standard library and the checked-in records.

```sh
p=examples/p42/board
python3 -B "$p/verify.py"
python3 -B "$p/entry/verify.py"
python3 -B "$p/check.py"
python3 -B "$p/summary.py"
```

[Provenance](../data/provenance.json) pins the SDK, compiler, five clients and archive SHA-256 digests. The [main](../data/capture.json) and [entry-only](../data/entry/capture.json) manifests contain filtered output, transfer MD5, reconstructed stream SHA-256 and per-process snapshots. Two setup failures preceded dispatch. Both are listed separately. The installed service and image digests stayed unchanged, both temporary directories were removed and their absence was checked. These consistency checks cannot authenticate a producer.

[verify.py](verify.py) exposes `verify()` by process including pilots, `records()` for S/I and `clock_records()` for C. [entry/verify.py](entry/verify.py) exposes its own `records()`. Identify rows by experiment, `run` (A/B/C), `mode`, `probe` and zero-based `seq`. Keep `id`, `round`, `warmup`, delay and call bounds. Unknown edges are `None`. [check.py](check.py) corrupts timing, statuses, counters, guard and fallback reports, uploads, attribution and readbacks. Ambiguous edges leave the measured call intact.

The 35 hashed files comprise 33 zlib streams and two capture manifests. The provenance file itself is separate. Reconstruct each raw file by appending the named deduplicated readback to the observation stream. All words are little-endian. Each process stores all windows first, then one `<8i2I>` tuple per attempt (round or block marker, case index, handle, five statuses, relative start and duration), then the first outputs in case-index order. CT1 and AV1 prepend 16 quiet windows. Each main `<178I>` window has three delay words, two six-word clock pairs, ten diagnostics and three channels. Each channel stores a count and space for ten levels with value, first read start/end and last read start/end. AT1/BT1 use the original 160-byte pilot windows. Entry-only uses just `<6I>` per attempt.

## Experiment and boundaries

[prepare.py](prepare.py) inserts hooks outside the two `kernel_tic_fine_cnt` reads around `__real_g2d_cl_dispatch` in the [original wrapper](../../p41/board/run.c). The same [75 cases](../../p41/data/plan.json) use native SHM KUDA, G2D 71, the same GPD3 programs, upload sizes and FNV-1a, handles, scalars, launch shapes and byte-checked bindings. Every call resets inputs, checks 64-byte SHM base alignment and preserves offsets including 4/8/12 for Q6_K 17×512. After stream and context synchronization the client checks unchanged bytes, guards and repeated outputs against the first readback. Offline checks compare those bytes with independent reference digests. The board client contains no CPU oracle. CL dispatch and compute counts rose by the exact number of calls. Program and free increments matched uploads. IRQ remained off with no new waits, misses or timeouts.

The [design](design.json) interleaves fresh processes serially, reversing probe order for B. Mode 0 omits extra per-call clocks, mapping and observer. In mode 1 the original S/I runs add clocks on both sides and a polling thread. C1 adds clocks only. The [independent replication](entry/design.json) reverses S pair order and compiles a [separate client](entry/build.py) with only the pre-read in mode 1. Neither replication mode has register readers or an observer. Use it solely for [frozen scoring](../replication.json).

| Population | All attempts | Schedule |
| --- | ---: | --- |
| S, each experiment | 10,350 | 75 cases × 3 runs × 2 modes × 23 permutations. First −1 and warm-up 0 precede rounds 1–21. Keep the P4.1 60/15 split. |
| I | 3,024 | Q6_K 17×512, chain_2048 and minimal_0 × 0/100/250/400/600/750/1000 µs × 3 shuffled rounds × 3 runs × 2 modes × (1 warm-up + 7). Busy wait before setup. |
| C | 3,024 | Same block order replacing those jobs with same-thread `usleep(500)`, spin 500 and `usleep(200)` respectively. Zero dispatches. |
| Pilots | 144 | AT1/BT1/CT1/AV1 contribute 24/24/40/56. CT1 and AV1 also run 16 quiet windows each alternating spin and sleep. |

Fitting excludes pilots, controls, first calls, warm-ups, I, the 15 held-out jobs and all replication records. Logging, input checks, copying, synchronization and observer acknowledgement lie outside the timer. The last L2 read may end after the call and delay the next start. At process boundaries the formal batches reported 39.478–42.226 °C, zero throttling flags and configured ARM/V3D rates of 2.40/1.15 GHz. Instantaneous rates were unavailable.

## Counter and register evidence

CNTVCT_EL0 runs at 54 MHz. Subtract the same initial uptime in µs from `kernel_tic` and its multiple of 54 from counts when `common` holds. Each pair reads uptime, count, interpolated ns, previous tick length in µs, count, uptime. Store ns relative to the first uptime, then reconstruct relative to the common origin. For age require equal uptimes, ordered counts, ns bracketed within 2 ns and a nonnegative difference. Use `(start − 54 × pre_u2) / 54` µs. Truncation can add under 1 µs. The final gap can cross a tick. Median `pre_cnt2` to start was 0.500 µs in S1 and 0.481 µs in the replication. Both retained two unstable pairs among 4,725 steady readings. All 192 calibration changes around C matched the published tick duration (median 978 µs). The stored bounds time the final read of the new value. They cannot locate publication. No fixed modulo or overhead subtraction is applied.

[observe.h](observe.h) uses an existing permitted `SYS_MEM_MAP` Device mapping. The board maps a whole **read/write 16 KiB page**. Access discipline is in the program. Six `const volatile` readers use one 32-bit load apiece at core offsets `0x900/050/030/968/96c/970`. No observer writes, W1C, interrupt control, submission or in-flight buffer reads occur. Each timed scan reads STATUS, INT_STS bit 6 and L2TCACTL masked by `0x107` in succession. A ticket bounds each window. Overflow, a lost scan or ambiguous assignment prevents attribution. `max_gap` measures successive scan ends including the first from observer startup. It excludes unsampled time before startup and after the final scan. `last_l2_after` retains the last read independent of classification.

AT1 never saw low-nibble busy. In BT1 the generic bits 11–4 failed the proposed +1 test. Its combined scans had only one timestamp each. Both pilots are excluded from phase analysis. [Strict criteria](criteria.json) preceded CT1. [Extended criteria](criteria2.json) preceded AV1 and all formal processes. The quiet windows showed no STATUS transition or INT pulse. Both checks saw the high nibble wrap. AV1 repeated identical programs, different lengths and group counts 4/8/16/64. The following patterns are empirical on this board.

- Idle X has low 28 bits `0x3000` or `0x3080`. Y advances the high nibble by one modulo 16 and toggles bit 7. Strict requires X, X XOR `0x480`, Y. Extended also accepts X, X XOR `0x4c0`, X XOR `0x480`, Y. The extra early STATUS bit 6 is separate from INT_STS bit 6.
- Require fewer than 16 extra total dispatches per process, no stale or residual latch, single matching transition in the call, and matching nonzero CURRENT_CFG5/6 sampled after seeing bit 10 and again after return. Only equality and a local token survive. Its strict majority for the uploaded entry must be unique among entries. Repeated addresses alone cannot identify a job. CFG4 is descriptive only.
- `idle_before` precedes the last low read, `busy_before/after` bracket the first high read, `last_before` precedes the last high read and `done_after` follows the first new low read. Conditional on one pulse, its width lies in `[max(0, last_before − busy_after), done_after − idle_before]`. The observed span uses `done_after − busy_after` and includes detection lag. A single high read allows a zero lower bound.
- Independently sample the latch 0→64→0, even if STATUS skips the high level. With a recognized assignment, require in-call edges. For CLEAN require a single observed 5 followed by 4 after observing the latch clear. Clear precedes POST in the reference driver. PRE can also touch L2. Read order cannot establish hardware order where brackets overlap. These windows overlap other durations.

| Post-warm-up probes | Calls | Strict / extended | Latch / CLEAN | Median extended span (µs) |
| --- | ---: | ---: | ---: | ---: |
| S1 | 4,725 | 1,708 / 4,440 | 4,146 / 3,889 | 178.019 |
| I1 Q6_K | 441 | 393 / 435 | 377 / 366 | 56.185 |
| I1 chain | 441 | 431 / 431 | 378 / 371 | 178.481 |
| I1 minimal | 441 | 271 / 271 | 429 / 0 | 0.444 |

There were 14 unscanned S1 calls and 10 unscanned minimal calls. Maximum S1 scan gap was 600.833 µs. The 0.444 µs minimal span is smaller than its median bracket width uncertainty of 0.907 µs. Empty timer pairs took 0.352 µs median. Across 75 jobs the median shift of call medians was −0.037 µs (range −110.907 to +151.056) for S1 versus S0 and 0.000 µs (−82.296 to +134.259) for entry-only versus control. These shifts include scheduling effects.

## Rebuild offline

Use fresh paths and the [P2.5 board kit and staged runtime](../../../docs/v3d-p25.md) at the revisions in provenance. Run from the repository root with Bash, patch, make, the matching cross tools and a C11 compiler with ASan/UBSan.

```sh
p=examples/p42/board
export BOARD="$PWD/build-p25-board" RUNTIME="$PWD/build-p25-sdk"
bash "$p/build.sh" build-p42-clients
bash "$p/driver/build.sh" build-p42-driver
python3 -B "$p/driver/decode.py" --expect 33 build-p42-driver/fixture.log > build-p42-driver/fixture.jsonl
```

[build.sh](build.sh) reconstructs the main client, three pilot variants via diffs and the entry-only client. [linked.py](linked.py) checks linked SHA-256 and reader instructions. The scripts only create local files.

[stage.py](driver/stage.py) copies and instruments the pinned `g2dd.c` (EwokOS eaf3e9fe) and `v3d_g2d.c` (hardwares b8c3cae8), checking the driver header too. The [driver build](driver/build.sh) compiles both AArch64 objects and partially links `p42.o`. It never installs or launches a service. [fixture.c](driver/fixture.c) compares the two actual `v3d_g2d_run_csd` bodies with scripted external calls, simulated registers and counted barriers. Across 15/16/17 lanes and 11 scenarios it checks returns, state and statistics, including waits, retirement, timeout, invalid input, prep failure, MMU fault and clock failure. The 18 complete and 15 incomplete synthetic rows provide no board timings or IRQ proof.

[handler.h](driver/handler.h) assigns atomic request IDs from 1 per daemon lifetime and associates a record with the synchronous handler thread. [p42.h](driver/p42.h) records ticks relative to handler entry after lock acquisition, PRE, on each side of CFG0 and its barrier, before the last unsuccessful attempt, after the first accepted completion condition, around POST L2 and after reply preparation. Zero marks missing boundaries. The deadline recheck is outside the counted loop. Reasons identify the driver branch. Wait ticks for yields or parks are nested in polling. The final `slog` to `/dev/log` occurs after the exit stamp but can still affect the caller. `done_after` reflects driver detection. Exact hardware completion remains unknown.

[decode.py](driver/decode.py) reads isolated `P42 ` lines and emits JSONL. Keep failed rows. Use `--expect N --first ID` with the external count and first expected ID to check a contiguous set including errors, allowing reordered returns. Without it a valid row cannot establish completeness. The fixture tests invalid mode, cause, stages, waits, missing IDs and duplicates. See [the independent GEMU replay](../loop/README.md) for modeled deadlines.

## New collection on an authorized matching board

1. Keep the two experiments separate. Verify the target, trusted host key, permissions, machine, installed file digests and `devcmd /dev/g2d stat` first. Use the already authorized connection, strict host-key checking and no forwarding. Stop on denial or mismatch. No reset, daemon replacement, concurrent submissions or credential storage is needed.
2. The build generates distinct fresh temporary path proposals. Check absence first. Run SFTP batches from `build-p42-clients/main` (`put-files`) and later `build-p42-clients/entry` (`upload`). Compare every `.back` with the corresponding local file before execution. [batch.py](batch.py) defines the names.
3. On the first session run `/bin/shell` on the absolute paths of `trial.sh`, `trial2.sh`, `ct.sh`, `av.sh` and `series.sh` one at a time. Each changes to its own directory. Pipe each stdout directly through `python3 -B examples/p42/board/sanitize.py` locally and save as `trial.log` through `series.log` under `build-p42-capture`. Fetch via `get-trial` through `get-series`. Check results before advancing. In the second session run only `series`, save `entry/series.log` and use `fetch`. Copy the local entry folder including downloads to `build-p42-capture/entry/jobs`.
4. Compare transfer checksums. Use each `remove` batch only for its own files, confirm absence, and recheck original digests and counters. Keep sanitized snapshots and rejected attempts separately. For fresh inputs use the following local packing commands. Preserve the historical archive and record new provenance and SHA-256 separately.

```sh
p=examples/p42/board
d=build-p42-capture
python3 -B "$p/archive.py" "$d" build-p42-clients/main "$d/archive"
python3 -B "$p/verify.py" "$d/archive"
python3 -B "$p/entry/verify.py" "$d/entry" "$d/entry/archive"
```
