# Pi 5 synchronous dispatch measurements

[简体中文](README.zh-CN.md) · [P4.1 estimates](../../../docs/v3d-p41.md) · [P2.5](../../../docs/v3d-p25.md)

On 2027-01-01 an EwokOS Pi 5 2GB ran 5,439 checked CL calls and a separate 1,512-call diagnostic. **The same Q6_K 17×512 call took a median 910.39 or 160.37 µs depending on the time between submissions.** Treat a calibration against these samples as a prediction of synchronous call time under the measured conditions.

## Verify offline

Use Python 3.8+, a [Release build](../../../README.md#quickstart) and fresh output paths from the repository root.

```sh
p=examples/p41/board
b=build-release
python3 -B "$p/archive.py"
python3 -B "$p/check.py" "$b/gemu" "$b/p41-check"
python3 -B "$p/summary.py"
python3 -B "$p/interval.py" --report "$b/p41-interval.csv"
```

[check.py](check.py) reconstructs all 75 traces, runs GEMU with and without timing and profiling, checks issue and memory counts and injects bad observations. The [manifest](../data/plan.json) pins GPD3 and QPU digests, uniforms, groups, local size, buffer lengths and offsets, inputs, results and trace hashes. [prepare.py](prepare.py) independently computes the CPU outputs. Integers, FP32 dyadic fixtures, unchanged inputs and 0xdeadbeef guards must match bit for bit. Q6_K 17×512 reuses the three bound P2.5 buffers at offsets 4/8/12. Other offsets are 64 bytes. SHM physical bases were 64-byte aligned. GEMU relocates the buffers preserving offsets. Internal GPU addresses were unavailable.

## Collection and clock

[run.c](run.c) checks the native VideoCore VII device, G2D 71, program size and FNV, handle, geometry, every scalar and SHM binding and every input byte. The [selector](../../../ports/kuda/select.c) exposes zero simulator devices. Two `kernel_tic_fine_cnt` reads bracket **only** `__real_g2d_cl_dispatch`, including IPC, waiting, return and timer overhead. Upload, KUDA setup, copies, checks, logging and subsequent stream and context synchronization are outside. The AArch64 SDK reads CNTVCT_EL0 after ISB. The reported 54 MHz gives 18.52 ns per tick. The median of 192 empty pairs was 20.5 ticks (0.38 µs). No subtraction.

Each call resets buffers. After both synchronizations the client checks every unchanged byte and compares each output to the first readback, later checked against the independent oracle. Each of three fresh processes ran the [fixed permutation](plan.py) of 60 training and 15 held-out jobs per round. [First and warm-up](../data/startup.csv) are −1 and 0. [Rounds 1–21](../data/samples.csv) give 63 steady samples per case. [Consecutive blocks](../data/bursts.csv) follow, one primer (22) then 21 repeats (23–43). Neither condition ensures cache residency. No speed filter was applied.

[Logs](../data/capture.json) show 1,813 extra CL calls and compute completions per process, zero new timeouts, IRQ off, no reported throttling and 39.48–41.68 °C at the boundaries. Configured ARM/V3D rates were 2.40/1.15 GHz. No instantaneous rates or per-job device counters were exposed. The driver snapshot contains cumulative integer means, including the completion wait. The compressed observations hold 10 little-endian words per attempt in [wire order](verify.py), including relative start and elapsed ticks. All three readbacks were identical and [stored once](../data/readback.zlib). [Rejected attempts](../data/rejected.json) include a preflight wrapper rejecting a transient upload and an interrupted transfer before the interval experiment. Neither reached dispatch. Temporary directories were removed and the installed image digest stayed unchanged.

## Measured differences

In µs. Differences use unrounded medians, first pooled over 63 samples, then within each process (21 each). [summary.py](summary.py) also reports each range, median absolute deviation and the median paired difference by round.

| Training contrast | Medians | Δ | A / B / C Δ |
| --- | ---: | ---: | ---: |
| minimal, 0 → 16 stores | 14.59 → 14.78 | +0.19 | +0.11 / −0.09 / +0.22 |
| chain, 64 → 512 | 22.63 → 61.43 | +38.80 | +38.83 / +38.56 / +38.69 |
| four, 64 → 512 | 21.26 → 50.89 | +29.63 | +29.87 / +29.83 / +29.61 |
| chain → four, 512 | 61.43 → 50.89 | −10.54 | −10.46 / −10.24 / −10.61 |
| chase, 4 → 64 KiB | 31.15 → 45.43 | +14.28 | +13.89 / +14.31 / +14.80 |
| chase, 64 → 512 KiB | 45.43 → 615.02 | +569.59 | +610.31 / +569.98 / +534.26 |
| gather, 4 → 512 KiB | 736.46 → 921.43 | +184.96 | +221.76 / −122.76 / +538.57 |
| gather, stride 1 → 17 | 921.43 → 906.74 | −14.69 | +0.04 / +60.70 / −159.54 |
| stream, 4 → 512 KiB | 511.87 → 916.72 | +404.85 | +499.70 / −16.02 / +482.39 |
| stream, 1 → 8 groups | 777.13 → 916.72 | +139.59 | −105.02 / −172.39 / +400.72 |
| stream, 8 → 128 groups | 916.72 → 846.28 | −70.44 | +51.04 / +589.19 / −596.24 |

- **ALU.** One 16-lane wave, four multiply/add/mask recurrences per trip. The compiled chain issues 25 additional words per trip, four independent accumulators 19. The 448-trip increments cost 86.60 and 66.14 ns/trip, or 3.46 and 3.48 ns per additional dynamic GEMU issue. Compiler scheduling changes the instruction count. The difference cannot isolate hardware dependency latency.
- **Dependent reads.** One wave follows 128 links per lane. The table sizes above are address ranges. Including output, GEMU actually touches 65/827/1,468 distinct 64-byte lines for the same 2,198 issues and 2,048 reads. The corresponding zero-trip controls cost 17.43/17.44/17.31 µs. The jump mixes changed locality with waiting. No per-level miss counters or controlled cache state establish a cache capacity.
- **Streaming.** Eight groups × 128 threads × 128 trips read 131,072 words. Gather writes one sum per thread. Stride 17 permutes the entire 512 KiB range. Stream also writes each word, wrapping within each buffer for reuse. At fixed 1 MiB total logical traffic, 1/8/128 groups use 1,024/128/8 trips and deliver 1.35/1.14/1.24 decimal GB/s (logical bytes divided by full call median). Signs change across processes. No stable saturation point or physical DRAM traffic was observed.

Held out from fitting, `pair_add` and `chunk_sum` on 1,003 elements took 20.56 and 20.02 µs. Q6_K 64×256, 17×512 and 129×1024 took 57.30, 353.48 and 801.70 µs. Consecutive medians for pair_add, stream_n128, gather_w1024 and Q6_K 17×512 were 19.37, 893.57, 1,074.35 and 910.80 µs. The last case had 50/63 adjacent return periods between 970 and 982 µs. The earlier [P2.5 runs](../../../docs/v3d-p25.md) repeated the raw request without these per-call resets. Their results remain separate.

## Independent interval diagnostic

After freezing the main data, [the diagnostic](interval/run.c) reused the same image, buffers and checks. Three more processes ran three rounds each, permuting the 21 combinations by SHA-256. Each block has one transition warm-up and seven measured calls. A bounded CNTVCT busy wait before setup adds CPU load outside the timer. All logs were buffered. [Snapshots](../data/interval/capture.json) confirm 504 CL calls and completions per process, zero added timeouts and unchanged IRQ mode. No diagnostic sample enters the fit.

Times in µs. Gap runs from previous return to next start and includes setup. Period runs from return to return. Each count is out of 63 periods within ±10 µs of 1–4 times 978 µs. All hits were at 1× except the last row at 2×. Minimal had zero hits in all 441 trials. [interval.py](interval.py) reports all inclusive quartiles, medians by process and counts by multiple. The exported CSV includes first, change and warm-up flags. The first gap and period in each process are undefined.

| Added | Q6 gap | Q6 call Q1 / median / Q3 | Q6 period | Q6 hits | chain_2048 median / hits | minimal_0 median |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 67.81 | 909.27 / 910.39 / 911.73 | 978.11 | 48 | 955.54 / 50 | 13.07 |
| 100 | 167.69 | 809.31 / 810.57 / 811.41 | 978.13 | 52 | 855.54 / 51 | 13.13 |
| 250 | 317.83 | 659.44 / 660.44 / 661.42 | 978.17 | 51 | 705.48 / 51 | 13.17 |
| 400 | 467.81 | 509.36 / 510.26 / 510.96 | 978.09 | 51 | 555.57 / 46 | 13.26 |
| 600 | 668.00 | 309.57 / 310.46 / 312.03 | 978.28 | 54 | 355.76 / 48 | 13.37 |
| 750 | 817.74 | 159.78 / 160.37 / 162.21 | 978.07 | 55 | 205.80 / 48 | 13.41 |
| 1000 | 1068.07 | 782.24 / 888.41 / 889.57 | 1956.48 | 47 | 933.46 / 44 | 13.39 |

Q6_K tracked the period window in 358/441 trials, the chain in 338/441. The shift also occurs in the ALU probe. This supports a return cadence effect, with exceptions. It does not identify its exact source. In the reference BSP, `v3d_3d.c` requests POLL_YIELD. The non-IRQ path in `v3d_g2d.c` may call `usleep(500)` when unfinished with that flag **or** after 50 µs. The installed revision is unknown. KUDA events read the CPU clock and this BSP lacks deferred batching. SHM_NOCACHE alone gives no pre-completion visibility guarantee. GPU L2 writeback follows the wait, so we did not poll in-flight outputs.

## Reproduce on an authorized board

[Provenance](../data/provenance.json) lists producer, SDK revisions and SHA-256 digests. To regenerate the nine-entry image, export absolute `KUDACC_BIN` and `OPS39` paths as in [P2.5](../../../docs/v3d-p25.md). Repack only the six [compiled probes](probe.cu), two bundled kernels and the original Q6_K entry. The resulting SHA-256 is `bd3f002f14a0cafb4894ba713c37b4ff2ee0a495fa9ba161934ca8c82ebbcc06`.

```sh
src="$PWD/examples/p41/board"
mkdir build-p41-code
(cd build-p41-code && \
  "$KUDACC_BIN/kudacc" -keep --target raspi5 -o probe.kfatbin "$src/probe.cu" && \
  "$KUDACC_BIN/verify_v3d" probe.v3d probe.v3d.kmeta && \
  python3 -B "$src/pack.py" probe.v3d "$OPS39" p41.v3d)
cmp build-p41-code/p41.v3d examples/p41/data/p41.v3d
```

Follow [P2.5 board setup](../../../docs/v3d-p25.md#collect-new-samples-on-an-authorized-pi). Export `BOARD` and `RUNTIME` as absolute paths to the built kuda_batch directory and staged SHM SDK respectively. Use the authorized `PI_HOST`, existing trusted `PI_ALIAS` and existing OpenSSH authentication. [collect.sh](collect.sh) checks the host key strictly, verifies transfers with macOS md5 and reads driver statistics without resetting them. Use new directories. This creates new measurements, separate from the archive.

```sh
p=examples/p41/board
python3 -B "$p/prepare.py" build-p41-jobs
bash "$p/build.sh" build-p41-jobs
bash "$p/collect.sh" build-p41-jobs build-p41-live
python3 -B "$p/archive.py" --save build-p41-live build-p41-jobs build-p41-record

python3 -B "$p/interval.py" --prepare build-p41-gaps
bash "$p/build.sh" build-p41-gaps --interval
bash "$p/collect.sh" build-p41-gaps build-p41-observed --interval
python3 -B "$p/interval.py" --save build-p41-observed build-p41-gaps build-p41-diagnostic
```
