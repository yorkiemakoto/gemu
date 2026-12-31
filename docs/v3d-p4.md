# V3D 7.1 cache, bandwidth and pipeline timing

[Documentation](README.md) · [简体中文](v3d-p4.zh-CN.md) · [Profiling](v3d-p25.md) · [MMIO](v3d-p3.md) · [QEMU](../ports/qemu/README.md)

The timing model estimates the cost of each dispatch in integer cycles. **The parameters are uncalibrated.** Use the model to study locality, contention and dependencies under explicit assumptions. The ordinary functional path stays enabled by default. In timed MMIO mode, virtual time controls when DMA writes can drain and when the device can signal completion.

For an estimate that includes IPC and waiting, see the [Pi 5 synchronous call calibration](v3d-p41.md). It leaves these cycle counts and device deadlines unchanged.

## Try a cold and a warm run

Use the [default build](../README.md#quickstart) from the repository root and new report paths. Only the short JSON reader below needs Python 3.

```sh
b=build-release
ctest --test-dir "$b" -R 'timing|packets' --output-on-failure
"$b/tests/mmio_c11" examples/v3d/lanes.bin --timing
"$b/gemu" diff examples/p2/pi.gemutrace --timing "$b/pair-p4.jsonl" \
  --timing-repeat 2 --timing-set keep_cache=1 --profile "$b/pair-p25.jsonl"
python3 -c 'import json,sys
for row in map(json.loads, open(sys.argv[1])):
    print(row["repetition"], row["cycles"], row["l1"]["misses"])' "$b/pair-p4.jsonl"
```

Look for `1 15656 189` and `2 3371 0`. Retaining tags eliminates cold misses for this input. The reported cycles change while the functional result stays the same. Try changing the workload next.

```sh
b=build-release
"$b/gemu" v3d run examples/v3d/kernels.v3d --entry matrix_bias --check gemm \
  --size 17 --timing "$b/matrix-p4.jsonl"
"$b/gemu" v3d run examples/v3d/lanes.bin --uniform 0x1004 --buffer 0x1004:16 \
  --timing-set dram_outstanding=1 --timing "$b/cross-p4.jsonl"
```

| Job | Functional check | Modeled cycles | Logical bytes | L1 transactions | DRAM read / write bytes |
| --- | --- | ---: | ---: | ---: | ---: |
| [pair_add](../examples/p2/pi.gemutrace), cold | 1,003 sums and 21 guards match Pi | 15,656 | 12,036 | 251 | 12,096 / 0 |
| Same inputs, warm | Same 2,099 issues | 3,371 | 12,036 | 251 | 0 / 0 |
| [matrix_bias](../examples/v3d/kernels.cu), 17×5, depth 7 | 85 FP32 outputs match CPU | 4,903 | 5,440 | 150 | 1,152 / 0 |
| [lanes](../examples/v3d/lanes.hex), shifted 4 B, one DRAM slot | 16 lane IDs | 198 | 64 | 2 | 128 / 0 |

The aligned C11 example finishes at cycle 114. A write-allocate miss reads the line. Dirty data still resident at job end causes zero modeled DRAM writes in these small jobs. Every actual output is written through the functional memory path.

### Read the JSONL

`v3d run`, `replay` and `diff` accept `--timing NEW_JSONL`. One row per successful execution includes model version, full config, schedule, entry, dispatch and repetition indices starting at one, waves and counters. `--timing-repeat N` runs each dispatch 1–1,000 times from identical input bytes. Only the last repetition feeds subsequent passes, text tracing, dumps and [profile](v3d-p25.md) outputs. Each repeat uses the same remaining instruction limit. With `keep_cache=1` tags and dirty bits persist even across passes using the same virtual addresses. A failed execution produces no completed row. A later output comparison can still fail.

- `cycles` equals `issue_cycles` plus the five disjoint `stall_*` counters. `bottleneck` names the largest component, with ties resolved in order of issue, dependency, pipeline, memory, barrier and drain. This attribution describes the current run. Change one setting and rerun to test a proposed improvement.
- `loads`, `stores` and `atomics` count aligned 4-byte words as in P2.5. `logical_bytes` counts a read-modify-write once. `shared_words` is a subset. `packets` counts TMUA/TMUAU requests and scalar UNIFA reads. `transactions` counts global L1 probes after coalescing. `transaction_bytes` multiplies probes by line size, a coverage measure that includes hits.
- Each cache reports hits, misses, merged requests, evictions and dirty writebacks. Hit rate is hits divided by all probes, zero without probes. A reference to an outstanding fill merges and waits for it. L2 reads are L1 fills and L2 writes are L1 writebacks. DRAM reads and writes count external fills and dirty L2 evictions. Observed model bandwidth divides their total bytes by job cycles.
- `dram_busy_cycles` counts occupied data beats. `dram_queue_cycles` sums all request delays before data transfer excluding intrinsic latency. Queues can overlap and their sum can exceed the job length. `dram_peak` is peak outstanding requests. `dual_issues` counts words with two active slots and `overlap_issues` counts words issued during another wave's pending memory operation. These are diagnostics. Adding any of them to the cycle breakdown would double count.

If the two runs have the same cold count, check `keep_cache=1` and run both repetitions in the same command. Set `line_bytes` for timing. `--line-size` affects only profiling.

## Assumptions and settings

Repeat `--timing-set KEY=N` with distinct keys and decimal unsigned integers. Unknown fields and invalid ranges fail. The [defaults](../src/v3d/timing.cpp) are a reproducible experiment. A 64-byte line fits 16 adjacent words and matches the [P2.5 profile](v3d-p25.md) default. The capacities distinguish small and large working sets. Increasing service times and four data beats per default line expose contention in short tests. The nominal 1 GHz makes each model cycle one nanosecond. These choices do not establish Pi clock, cache geometry or latency. P2.5 `--line-size` remains independent.

| Keys | Defaults | Meaning and bounds |
| --- | --- | --- |
| `clock_mhz`, `keep_cache` | 1000, 0 | 1–10,000 MHz for conversion only. 0 clears at each dispatch, 1 retains state |
| `line_bytes` | 64 | Power of two, 4–4,096 bytes, common to both levels |
| `l1_sets`, `l1_ways`, `l2_sets`, `l2_ways` | 64, 4, 512, 8 | 16 KiB and 256 KiB. Power-of-two set counts, 1–32 ways, at most 1,048,576 lines per level |
| `l1_latency`, `l2_latency`, `dram_latency` | 3, 12, 80 | Incremental lookup and external service cycles |
| `dram_bytes_per_cycle`, `dram_outstanding` | 16, 8 | Shared read/write bus, 1–4,096 bytes per cycle and 1–256 concurrent lines |
| `add_latency`, `mul_latency`, `sfu_latency` | 2, 3, 8 | Result availability for ADD, MUL and special functions |
| `add_interval`, `mul_interval`, `sfu_interval` | 1, 1, 4 | Minimum gap between uses of the same unit |
| `shared_latency`, `atomic_latency`, `barrier_latency` | 2, 4, 6 | Group-private packet, additional cost per atomic lane, release per rendezvous |

All latencies and intervals are 1–1,000,000 cycles. Times use a 64-bit job-relative clock. `modeled_us = cycles / clock_mhz`.

### Execution order

The [executor](../src/v3d/execute.cpp) passes decoded operands, pre-issue predicates and active masks to the [model](../src/v3d/timing.cpp). It uses the same instruction, TMU addresses, component widths and control flow for direct execution, BO replay and guest CSDs. The entry name never selects costs.

1. One workgroup is resident. A shared, in-order issue stream follows the existing forward quantum of eight words or reverse quantum of 64. One issue accepts one QPU word, including both slots, signals, branches, delay slots and NOPs. Independent instructions and later waves can overlap outstanding work. A stalled head instruction blocks younger issues. There is no ready-wave bypass.
2. Per-wave readiness tracks register lanes, flags conservatively as a pair, MULTOP/UMUL24 state, TMUD, UNIFA and the TMU response FIFO. Check read-after-write and overlapping write-after-write hazards, then unit availability, then memory readiness. Only the extra interval at each check contributes stalls. Special operations RECIP, RSQRT, LOG and EXP also occupy the SFU. Ordinary uniform signals are available next cycle. Scalar UNIFA blocks that wave until data arrives.
3. A TMU packet starts when the address result is ready. Visit components in order and enabled lanes from low to high. Ordinary accesses to a line coalesce once per packet, including repeated addresses and overlapping vector components. Every distinct line is reserved in first-touch order. Loads release all components at packet completion. Stores wait at the next drain point. TMUWT waits for earlier wave memory. Atomic lanes serialize without coalescing, with ordered functional RMWs at the packet boundary. The host-only private window bypasses both caches.
4. Both non-inclusive levels use GPU VA line number modulo set count, LRU replacement, write allocation and writeback. Each accepts one probe per cycle in reservation order. Replacing an outstanding line waits for its fill. A dirty victim is written before the demand fill. A full-line L1 writeback allocates in L2 without reading old data. The earliest free DRAM slot wins, with lowest index breaking ties. Each FIFO request holds a slot through latency and `ceil(line_bytes / dram_bytes_per_cycle)` bus cycles. One bus services both directions.
5. At a common barrier or group end, wait for outstanding memory and then remaining ALU completions. Charge only exposed ALU tail time to drain. Each common barrier adds one release latency. Cache tags carry no data. Reset or invalidation discards dirty metadata without extra modeled traffic.

The model omits instruction and ordinary uniform traffic, page walks, bank and row effects, real cache coherence, range-specific flush costs, multi-QPU placement, frequency scaling, firmware, host launch, IPC and IRQ delivery latency. The [P3 identity registers](v3d-p3.md) do not determine the scheduling model. Aliases through different VAs and relocated replay addresses can change modeled locality. The supported ISA and fault rules follow [P1](v3d-p1.md) and [P2.3](v3d-p23.md).

## Host and virtual-time APIs

The [C++20 session](../include/gemu/timing.hpp) accepts a bound program via `Timing::run` or a dispatch via `Timing::replay`. Invalid settings and execution faults throw. Failure clears timing state. Serialize calls and reset before reusing addresses for an unrelated workload.

```cpp
#include <array>
#include <gemu/timing.hpp>

auto measure(const gemu::v3d::Dispatch &job) {
    auto config = gemu_timing_default();
    config.keep_cache = 1;
    gemu::v3d::Timing timing(config);
    timing.replay(job);
    auto cold = timing.stats();
    timing.replay(job);
    auto warm = timing.stats();
    timing.reset();
    return std::array{cold.cycles, warm.cycles};
}
```

For [C11 MMIO](../include/gemu/timing.h), see the [runnable client](../examples/p3/lanes.c) and [QEMU adapter](../ports/qemu/README.md).

1. Copy `gemu_timing_default()`, edit fields, validate with `gemu_timing_validate` and call `gemu_mmio_set_timing` while idle. A null config restores functional stepping. Timed mode rejects `gemu_mmio_step`.
2. Save virtual start time and the submission token on successful CFG0. Call `gemu_mmio_advance(dev, token, elapsed_cycles, budget, &next)` starting at zero. Use a positive instruction budget and nondecreasing elapsed cycles from acceptance. Convert elapsed nanoseconds with floor division by 1,000 after multiplication by MHz. Use wide arithmetic.
3. Stop on an error or `UINT64_MAX`. For `next <= elapsed_cycles`, resume at the same virtual time. Otherwise schedule at start plus `ceil(next * 1000 / clock_mhz)` nanoseconds. Late callbacks can catch up. Reads and queries never advance work. A stale token has no effect. Cancel external timers on reset or destruction.
4. Fetches occur on demand. Loads read functional bytes at issue, with responses held until ready. Stores check access at issue and drain only when due. DMA order is preserved even across split instructions. Completion count, DONE and unmasked IRQ follow the last successful DMA and the final modeled boundary. A fault preserves earlier writes, discards pending work and posts no DONE. Reset also clears cache state and pending events but keeps timing settings. Idle page-table base writes, L2 clear and L2T flush/clean discard both tag arrays.
5. `gemu_mmio_timing` returns current or last counters. During execution the cursor may already describe the next deadline. Use `cycles` as the final duration only after `GEMU_MMIO_COMPLETE`.

## Independent checks and recorded samples

The [hand calculations](../tests/timing.cpp) start EIDX at cycle 0, shift at 2 and TMUA at 4. Its address is ready at 6. A cold line returns at 6 + 3 + 12 + 80 + 4 = 105. LDTMU and six termination words finish at **112**. A four-byte shift needs two lines and finishes at **116**, or **196** with one DRAM slot. The [CLI checks](../tests/timing.py) use independent per-set stacks over 300 requests. [Device tests](../tests/mmio.cpp) compare every DMA address and direction with functional execution, three budgets, the cycle before completion, faults, stale tokens and reset during pending atomic and store packets.

For recorded Q6_K results, first run the [P2.5 restore and batch commands](v3d-p25.md) with both pinned images and KUDA, using this checkout. Then run the [offline comparison](../examples/p4/compare.py).

```sh
python3 -B examples/p4/compare.py build-p25-full-rel/gemu build-p25-report build-p4-comparison
```

The comparison verifies trace hashes and compares all 16 timed replay outputs and profiles per archive against functional replay. The [A](../examples/p25/a/check.log) and [B](../examples/p25/b/check.log) Q6_K calls use the same 17×512 shape, one group of 128 and 32,428 modeled issues. The cold model gives 48,734 cycles. The second run retains 147 lines and gives 46,040 cycles. Each recorded sample contains one warm-up and 15 synchronous repeats at a 54 MHz timer frequency.

| Sample | Recorded Pi median (µs) | Modeled warm (µs at 1 GHz) | (model / median − 1) |
| --- | ---: | ---: | ---: |
| A | 96.556 | 46.040 | −52.32% |
| B | 171.222 | 46.040 | −73.11% |

The recorded interval includes G2D, IPC, waiting and timer overhead. GPU-only time, hardware cache state and operating frequency were unobserved. The model replays the same input bytes at relocated VAs. The percentages show the gap between two different measurement scopes. They cannot establish GPU cycle accuracy or imply a speedup.
