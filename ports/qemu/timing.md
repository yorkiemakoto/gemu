# P4 virtual time on QEMU 11.1.4

[简体中文](timing.zh-CN.md) · [Build, board and guest setup](README.md) · [Timing API](../../include/gemu/timing.h)

Use `-machine virt-11.1,accel=tcg,gic-version=3,gemu-v3d=on` and add `-global gemu-v3d.timing=on` to the [guest command](README.md#rebuild-and-run-the-guest). Omitting the global option retains functional stepping. The machine switch still controls device presence. Both modes use the same MMIO window, MMU, RAM-only DMA and CORE0/HUB lines.

Use [QTest](#reproduce-from-the-repository-root) to check exact virtual deadlines. Use [EwokOS](#ewokos-v5-checks) to check delivery to a blocked guest. The [25 native boots](#fixed-cold-boots-and-wake-evidence) had **21 strict passes and 4 rejections**. The separate [10 instrumented boots](#optional-wake-v5-lock-trace) had **8 strict passes and 2 failures**.

## Options and clock contract

Set each property with `-global gemu-v3d.NAME=VALUE` before realization. The [device](gemu-v3d.c) takes model defaults and validation from the linked core. No new guest registers are required.

| Property | Default | Meaning in timed mode |
| --- | ---: | --- |
| `timing` | off | Enable the core's timing model |
| `clock-mhz` | 1000 | Model cycles per microsecond, 1–10000 |
| `budget` | 128 | Positive instruction limit per call |
| `dram-bytes-per-cycle` | 16 | Shared DRAM transfer capacity |
| `mul-interval` | 1 | Minimum cycles between multiply pipe issues |
| `keep-cache` | 0 | Set to 1 to retain timing tags between jobs. Data still comes from guest DMA |

An accepted CFG0 establishes a token and a `QEMU_CLOCK_VIRTUAL` origin. The first `gemu_mmio_advance` runs at cycle zero. Each later sample supplies `floor((now_ns − origin_ns) × MHz / 1000)` elapsed cycles. The core selects the next event. A future cycle C schedules a timer at `origin_ns + ceil(C × 1000 / MHz)`. Both conversions use integer quotient and remainder. A deadline beyond signed 64-bit virtual time is logged and left unscheduled. It cannot wrap or complete early.

`UINT64_MAX` ends scheduling. When the next cycle is already due, the timer goes back on the queue at the sampled time, behind peers at that instant. The next slice uses that same sample. No slice advances the clock itself. The QEMU big lock serializes MMIO, callbacks and reset. For QTest, all events due through a clock step run before the next command. Reset cancels the timer and any continuation, drops both IRQ levels and preserves timing settings. Already committed RAM writes survive.

## Reproduce from the repository root

Follow the [build prerequisites](README.md#build-and-run-qtest-from-the-repository-root). If you already built this revision, reuse that directory and skip the build command. The [builder](build.sh) records SHA-256 hashes of the PIC library, system executable, timing header, device and patch in `logs/link.sha256`.

```sh
Q=build-p4-qemu
./ports/qemu/build.sh "$Q"
(cd "$Q" && shasum -a 256 -c logs/link.sha256)
ctest --test-dir "$Q/gemu" --output-on-failure
python3 -B ports/qemu/qtest.py "$Q/obj/qemu-system-aarch64" --logs "$Q/logs"
python3 -B ports/qemu/qtest_timing.py --build "$Q"
```

[Timed QTest](qtest_timing.py) runs the same build's C11 lanes and C++ MMIO pair tests to obtain reference cycles. It checks each virtual deadline independently, including the nanosecond immediately before completion, a one-instruction budget, several events per nanosecond and the signed clock limit. It also checks reset during DMA, replacing a job 1 ns before retirement, masked DONE, pending delivery on unmask, W1C while masked and a HUB-only fault after 512 stores.

| Measured case | Model cycles | Virtual ns to DONE |
| --- | ---: | ---: |
| 16 lanes at 1000 / 333 / 2500 MHz | 114 | 114 / 343 / 46 |
| 16 atomic increments at 1000 MHz | 218 | 218 |
| Store in the last delay slot at 1000 MHz | 108 | 108 |
| Cold pair_add, 1000 MHz | 15656 | 15656 |
| Same with 1 DRAM byte/cycle | 26996 | 26996 |
| Same with multiply interval 8 | 16603 | 16603 |
| Second pair_add with retained tags and changed B | 3371 | 3371 |

The [packet cases](../../tests/mmio.cpp) target one word. All 16 writes become visible at 211 ns for atomic increments and 108 ns for the last store. QTest replays each boundary, checks all writes in order and cancels another run 1 ns before visibility. No cancelled packet writes RAM or signals completion. The cold pair has 189 L1 misses. The retained run has zero and still reads the changed input. These are uncalibrated model results.

## EwokOS v5 checks

Use the existing v5 directories or follow the [guest build instructions](README.md#rebuild-and-run-the-guest). Set `G` to their parent. The scripts run private snapshots, compare kernel and disk hashes before and after, and put logs under `$Q/logs`. Keep traces private.

Run both modes individually. The function stops at the first failed profile within each mode. For full counts including failures, use the fixed series below.

```sh
G="$Q/ewokos"
python3 -B ports/qemu/guest/check.py "$G"
check_v5() {
    python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test all "$@" &&
    python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test pair "$@" &&
    python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test kuda "$@" &&
    python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test bounds "$@" &&
    python3 -B ports/qemu/accept.py "$G/masked-v5" --build "$Q" --test masked "$@" &&
    python3 -B ports/qemu/accept.py "$G/masked-v5" --build "$Q" --test kuda-masked "$@" &&
    python3 -B ports/qemu/accept.py "$G/second-v5" --build "$Q" --test kuda-second "$@"
}
check_v5
check_v5 --timing
python3 -B ports/qemu/accept.py "$G/native-v5" --build "$Q" --test pair --timing --clock-mhz 333 --budget 1
```

To verify an existing timed pair or KUDA directory, pass the same timing arguments to [verify.py](verify.py) and [reject.py](reject.py). The latter first verifies the original, then checks damaged copies with missing or premature events, incorrect cycle conversion, wrong cache counts and the [P3 negative cases](README.md#evidence-and-limits).

```sh
RUN=$(python3 -B ports/qemu/boot.py "$G/native-v5" --build "$Q" --test kuda --timing)
python3 -B ports/qemu/verify.py "$RUN" --gemu "$Q/gemu/gemu" --test kuda --timing
python3 -B ports/qemu/reject.py "$RUN" --gemu "$Q/gemu/gemu" --test kuda --timing
```

In successful combined runs, both modes produced 5,087 DMA stores, 5,153 readback words including guards, five GIC IAR1/EOIR1 pairs for INTID 281, five ISR sequence increments, five W1C acknowledgements and five blocked waiters released. The two G2D results and three KUDA results matched byte for byte between modes. Only the first G2D vector matches the historical Pi capture. All timings, MMIO, DMA and IRQ observations here are simulated.

The [verifier](timing.py) compares each timed job with standalone `gemu diff --timing` for the matching fixture, checking cycles, memory and pipeline stalls, DRAM busy cycles and L1 misses. This comparison assumes the pinned layouts, cold timing state and default model settings other than clock frequency. The five observed cycle counts in order were 15656, 15656, 16856, 16743 and 4619. Masking the first G2D or KUDA job or the second KUDA job still allowed the correct stores. Each masked completion lacked IRQ delivery and a wake. The guest rejected it and quarantined the device.

**Clock and evidence limits.** `earliest_ns` comes from modeled cycles, `sample_ns` is the virtual clock sample used by the final advance and `retire_ns` is read just after that advance. QTest requires equality. Under TCG, callbacks can run late and tracing consumes time. The verifier requires `earliest_ns ≤ sample_ns ≤ retire_ns`. Host wall time only bounds the serial session. Use QTest for exact timing.

## Fixed cold boots and wake evidence

[stability.py](stability.py) writes a plan with image and executable hashes before booting. It runs five rounds in the order below, each with a new two-vCPU TCG snapshot, the same native-v5 image, two G2D jobs and three KUDA jobs. Omit `--p3-build` if an independent P3 build from `1b99dce7` is unavailable. Omit `--compare-serial` to skip the last two groups. The tool keeps all captures and exits nonzero on any rejection. Use the series directory printed at startup even on failure.

```sh
python3 -B ports/qemu/stability.py "$G/native-v5" --build "$Q" --compare-serial --p3-build build-p4-qemu-p3
```

Set `S` to the printed series directory, then audit the complete plan even after a nonzero exit.

```sh
python3 -B ports/qemu/audit.py --series "$S" --build "$Q" > "$S/audit.jsonl"
```

| Group | Strict passes / boots | No block observed | Mixed serial | Other rejections |
| --- | ---: | --- | ---: | ---: |
| P3 control | 5/5 | 0 | 0 | 0 |
| P4 functional | 5/5 | 0 | 0 | 0 |
| P4 timed, 1000 MHz, budget 128 | 2/5 | 3 (rounds 1, 3, 4) | 0 | 0 |
| P4 functional, deferred stdout | 5/5 | 0 | 0 | 0 |
| P4 timed, deferred stdout | 4/5 | 1 (round 1) | 0 | 0 |

The deferred groups use [boot.py](boot.py) with `--defer-pair`. The guest runs `p35pair > p35pair.out`, then `cat p35pair.out` after exit. This separates that client's stdout from live driver logging within a disposable snapshot. KUDA and interrupt handling are unchanged. Two earlier captures had the pass-0 dispatch line interleaved with the next SSBO report. Both remain rejected even though the result words survived. No lines are spliced. Five boots per group cannot establish a rate or a fix.

[audit.py](audit.py) checks the complete plan independently of the strict verdicts in `results.jsonl`. For older native-v5 pair or combined runs, pass individual directories instead of `--series`. It checks whole readback rows, ordered device and GIC events, ISR tickets, waiter IDs and kernel reports. It compares output hashes across boots and model cycles across timed boots. For timed jobs it loads the **read** words including page tables into a cold QTest board, replays the actual CFG at 1000 MHz and budget 1, and checks DONE and the line at C−1 and C. The ordered DMA addresses and values must match. Every guest write must belong to an advance whose relative virtual sample reaches the replayed store cycle converted at the guest frequency. Each sample is a lower bound on callback time. The trace lacks individual write and ISR timestamps and an absolute CFG0 timestamp.

All 25 boots had identical outputs per job, 125 matching ISR sequences and 121 observed blocked releases. The 50 timed jobs reproduced the five cycle counts above. All 50,870 timed stores passed the per-write check. Each rejection was on token 1. Relative to CFG0 the first and last stores were due at cycles 1203 and 15643, with DONE at 15656. The advance that raised IRQ sampled 32,000–34,000 virtual ns on the four rejected boots. A separate 333 MHz, budget-1 rejection sampled 48,000 ns against a 47,016 ns deadline. In each case all 1,003 writes preceded IRQ. No premature completion, lost ticket or wrong wake target was observed.

The [v5 driver](guest/guest.patch) publishes its waiter before CFG0 and calls `proc_block_timeout` afterwards. Its submit and ISR reports are printed after the wait returns. `parks=1` counts one return. The kernel samples the matching BLOCK state before calling `proc_wakeup_by`, outside its lock. In the pinned EwokOS `kernel/kernel/src/proc.c`, a wake before blocking can latch a token that `proc_block_by_timeout` consumes immediately. This is consistent with `blocked=0 released=0`. The image does not record lock ordering, pending-token consumption or the exact block transition. A matching PID and sequence cannot prove which path ran. A zero sample, damaged record or missing evidence still fails strict acceptance.

## Optional wake-v5 lock trace

Use the generated native-v5 tree **including** `src` from [guest/build.sh](guest/build.sh). Set `G` to its parent. [wake.sh](guest/wake.sh) needs a fresh destination. It copies the export, applies [wake.patch](guest/wake.patch) to that copy and checks the two clients and GPU payloads against the originals. The regular build and native-v5 disk are unchanged.

```sh
Q=build-p4-qemu
G="$Q/ewokos"
./ports/qemu/guest/wake.sh "$G/native-v5" "$Q/wake"
python3 -B ports/qemu/wake_test.py -v
python3 -B ports/qemu/stability.py "$Q/wake/wake-v5" --build "$Q" --wake-probe
```

Set `S` to the printed series directory, then audit the complete plan even after a nonzero exit.

```sh
python3 -B ports/qemu/audit.py --series "$S" --build "$Q" > "$S/audit.jsonl"
```

Run the audit even if a boot fails. The series exits nonzero on any v5 rejection. The audit exits nonzero for missing or inconsistent evidence and writes one JSON record per planned boot. Keep both verdicts. A strict diagnostic pass requires a strict v5 result and five confirmed blocked releases.

- A private test syscall marks registration before unmask and CFG0, then the worker's return after masking. No extra call separates CFG0 and the wait. Under the existing process lock, a 96-entry buffer records the ticket, PID, event, state, block token, pending bit and wake token. It also retains the original pre-lock sample. The test adds no printing in lock scope. After the shell returns, QMP saves the 3,860-byte buffer to `wake.bin` using the kernel symbol. The [decoder](wake.py) checks the token against the test driver's `_csd_irq_seq` symbol. These records cover the pinned guest's 32-bit token range.
- `AEBWRT` records registration, entry to the locked wait, BLOCK on that token, ISR wake observing BLOCK, release to READY and user return. A zero pre-lock sample with this path is reported separately and fails strict acceptance.
- `AWLECT` records registration, ISR wake before BLOCK, latching the specific token, entry to the wait with that token, one compatible consumption and user return. It can explain a valid completion without a blocked release. The strict check rejects it. Expiry, competing wakes, stale tokens, missing events, extra consumption, overflow and truncation cannot establish either path. [Decoder tests](wake_test.py) use offline records only.

| Five combined cold boots per group | Strict boots | Blocked releases | Pre-block consumptions | Incomplete boots |
| --- | ---: | ---: | ---: | ---: |
| Functional | 5/5 | 25 | 0 | 0 |
| Timed defaults | 3/5 | 19 | 1 | 1 |

Timed round 3 timed out waiting for the shell after `whoami`, before any CFG0. Timed round 4 recorded `AWLECT` on ticket 1. PID 47 was READY with a generic pending wake. The ISR wake upgraded it to `0xa49e50`. The wait observed the same token and cleared it once. There was no BLOCK transition. All 1,003 stores preceded IRQ, sampled at 33,000 virtual ns against a 15,656 ns deadline. Outputs matched across the nine complete boots. All 20 timed jobs matched the cold QTest replay, including 20,348 ordered stores. No pre-lock sampling discrepancy was observed. Extra code, memory writes and marker calls can affect scheduling. These results apply only to the instrumented boots. The four earlier uninstrumented rejections remain unresolved.
