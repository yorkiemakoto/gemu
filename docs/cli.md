# GEMU command line

[Documentation](README.md) · [简体中文](cli.zh-CN.md) · [API](api.md) · [Troubleshooting](debugging.md)

Use the [Release build](../README.md#quickstart) from the repository root. The CLI reads compiled instructions or a capture. Compile `.cu` sources first. The examples use [kudacc for V3D](v3d-p1.md#fixtures-and-reproduction) and [Clang for PTX and AMDGPU](compute.md#reproduce).

## Choose the command by input

| Input | Command after `gemu` | Success means |
| --- | --- | --- |
| [Compute program](compute.md) | `run FILE --backend NAME` and `--entry NAME` except for V1 | One dispatch completed. Add `--check MODE` for bitwise output and guard checks |
| [V1 text](isa.md) | `run FILE` | Output matches the CPU operation in the header |
| [Raw QPU words](v3d-p1.md#raw-instructions) | `v3d run FILE`, add `--hex` for text | Program finished. Inspect the mapped words |
| [KFAT or KVD7](v3d-p1.md#manual-image-binding) | `v3d run FILE --entry NAME` | Execution finished, or a CPU comparison passed if using `--check MODE` |
| QPU words or image | `v3d disasm FILE` with `--hex` or `--entry NAME` as needed | Selected words decoded without execution |
| [`.gemutrace`](v3d-p2.md) | `replay FILE` or `diff FILE` | Both relocate and execute. Only `diff` compares all writable buffers bit for bit |

```sh
./build-release/gemu --help
./build-release/gemu backends --json
./build-release/gemu run --help
./build-release/gemu v3d --help
./build-release/gemu v3d disasm examples/v3d/lanes.bin
./build-release/gemu v3d run examples/v3d/lanes.bin --uniform 0x1000 --buffer 0x1000:16
```

The last command maps 16 words at byte address `0x1000` and supplies that address as the first uniform. The program stores each lane's ID at its own index. Change the size to 15 to [diagnose the last lane](debugging.md#reproduce-an-out-of-bounds-write).

```text
buffer=0x1000 0x0 0x1 0x2 0x3 0x4 0x5 0x6 0x7 0x8 0x9 0xa 0xb 0xc 0xd 0xe 0xf
OK V3D 7.1 passes=1 groups=1 waves=1 steps=11
```

## Run with an explicit backend

Use `gemu backends` to list valid targets. Choose the [file and target together](compute.md#select-a-target). The entry selects code to run. The check selects inputs and a reference calculation.

```sh
./build-release/gemu run examples/compute/shared.ptx \
  --backend ptx --entry pair_add --local 128 \
  --size 33 --check fadd --json
```

Look for `"cpu_match":true` and `"stores":33`. One group of 128 threads creates four 32-lane warps. Only two execute a store, so `store_packets` is 2. [Inspect the masks](debugging.md#trace-the-last-store) with `--trace`.

| Option | Behavior of `run FILE --backend NAME` |
| --- | --- |
| `--entry` | Exact kernel name for V3D, PTX and AMDGPU. Omit for V1. |
| `--size` · `--local` | Requested invocations and threads per group. For manual launches, pass the kernel's length separately. |
| `--check` | Generate inputs and verify results and guards. Use `fadd` for FP32 addition and `add` for integer addition. |
| `--arg` · `--buffer` | [Bind your own inputs](compute.md#checked-and-manual-launches) in place of `--check`. Manual JSON has `"cpu_match":null`. |
| `--json` · `--trace` | Print a single JSON object on stdout and an instruction trace on stderr. Either flag works independently. |
| `--dump FILE` | Write checked output without guards, or all manual mappings in order. Choose a new path. |
| `--model` · `--cost KEY=N` | Enable [serial costs](compute.md#estimate-serial-costs) for PTX and AMDGPU. Each override requires `--model`. |

## Set the launch shape

The following options apply to `gemu run FILE` without `--backend` and to `gemu v3d run FILE`.

- **V1** accepts decimal `--size` from 1 to 4,194,304. **Image runs** accept 1 to 1,048,576. Both default to 1,003. For either `run` command, `--max-steps` limits all passes together and defaults to 10,000,000.
- **Checked images** use `--check` to supply inputs, parameters, buffers, geometry and a reference for a [known signature](v3d-p1.md#inputs-and-commands). `--size` counts inputs or rows. Omit `--arg`, `--buffer`, `--extent`, `--shared` and `--reverse`.
- **Manual images** take one `--arg` per parameter, in source order. Use `--size N` for a one-dimensional launch or `--extent X:Y:Z` for three axes. These counts specify invocations. Pass the kernel's own length separately.
- **Raw code** takes `--groups X:Y:Z` (default `1:1:1`), `--local N` (default 16, range 1–256) and repeated `--uniform U32` in consumption order. `--single` starts termination at the first THRSW.
- **Both manual paths** accept repeated `--buffer ADDR:WORDS[:FILL]` and one [group-private window](v3d-p23.md#host-only-boundaries) via `--shared ADDR:WORDS`. Addresses are GPU byte addresses. Lengths count 32-bit words. V3D launch values accept decimal or `0x` hexadecimal.

## Inspect execution

These options apply to `v3d run`, `replay` and `diff` unless noted. Pick a **new path for each output file**. An existing file causes an error.

| Option | What to inspect |
| --- | --- |
| `--trace` | [Instructions](debugging.md) on stderr. Replay and diff also show relocations and memory events |
| `--reverse` | Alternate group and wave order for manual runs, replay and diff. Check [atomic return permutations](v3d-p23.md) separately |
| `--dump FILE` | For the V3D commands in this table, replay and diff only. Concatenated writable buffer bytes, even on an output mismatch |
| `--profile FILE` · `--events FILE` | [Logical counters](v3d-p25.md) in JSONL and memory operations in CSV. `--line-size` requires `--profile` |
| `--timing FILE` | [Modeled cycles](v3d-p4.md) in JSONL. Add `--timing-set KEY=N` per setting or `--timing-repeat N` to repeat a dispatch |
| `--timing-sync FILE` | Add [Pi 5 synchronous call estimates](v3d-p41.md) to `--timing`. Requires forward scheduling and P4 defaults except `keep_cache` |
| `--timing-phase FILE` | [Pi 5 entry clock scenarios](v3d-p42.md#using-the-entry-clock). One dispatch, frozen `pi5.sync`, `keep_cache=1`, two repetitions. Only the second timing row adds `phase` |

Exit **0** means the requested operation succeeded. `OK` covers execution only. `PASS` includes the selected check. Exit **1** includes invalid inputs, execution faults and failed CPU checks. Exit **2** identifies a [bitwise difference](debugging.md#captured-dispatches) from `diff`.
