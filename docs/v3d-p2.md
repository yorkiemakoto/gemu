# V3D device, Pi 5 capture and replay

[Documentation](README.md) · [简体中文](v3d-p2.zh-CN.md) · [QPU instructions](v3d-p1.md) · [Validation](validation.md)

The [included record](../examples/p2/pi.gemutrace) contains one real EwokOS compute submission. On 2026-12-31, the Raspberry Pi 5, GEMU on an arm64 Mac and an independent CPU check agreed bit for bit on **1,003 FP32 additions**. Both device outputs retained all 21 guard words. This checks one native entry, one launch shape and one input set.

## Replay without a board

Start in the repository root after the [quickstart](../README.md#quickstart). Only the last command needs Python 3.8+. The first two use the bundled capture and require no SDK or SSH access.

```sh
./build-release/gemu replay examples/p2/pi.gemutrace
./build-release/gemu diff examples/p2/pi.gemutrace --trace 2>build-release/dispatch.log
python3 examples/p2/verify.py ./build-release/gemu
```

```text
OK replay arch=71 entry=pair_add source=ewokos-g2d relocated=3 groups=8 waves=64 steps=2099 output_words=1024
PASS diff arch=71 entry=pair_add source=ewokos-g2d relocated=3 groups=8 waves=64 steps=2099 output_words=1024 bitwise=yes
```

`replay` executes the recorded code after mandatory relocation. `diff` also compares all writable BOs in file order, then words within each BO. Both accept `--dump NEW_FILE` for the concatenated writable bytes and `--trace` for the address map, reconstructed CSD words, expanded uniforms, instructions and memory operations on stderr. Exit codes are 0 for success, 1 for a bad file, failed capture or execution error, and 2 for a difference. Dump paths must be new.

[verify.py](../examples/p2/verify.py) checks the image digest, bindings, status, every input and initial guard. It adds the captured binary fractions in double precision and packs each sum once as FP32. It compares Pi and GEMU bytes to this reference, then flips one bit of expected word 997 **only in a temporary copy**. The original record and the second GEMU dump must remain unchanged. The observed negative case exited 2.

```text
mismatch bo=2 index=997 expected=0x41560001 actual=0x41560000
last GEMU writer thread=997 group=7 wave=6 lane=5 pc=25 word=0x3808318c3803f00c store address=0x40004f94 value=0x41560000
```

The verifier itself should exit 0 and end with `negative_exit=2 replay_unchanged=yes original_unchanged=yes`. For your own mismatch, [inspect the writer and mapping](debugging.md#captured-dispatches).

PC is a zero-based QPU instruction index. Thread numbers use the linear group index (X fastest) followed by the local index. The diagnostic reruns the same dispatch with a watch on the differing address to find its final GEMU store. An untouched word reports no store. All these events come from the interpreter. The board capture exposes no lane or PC samples.

## Device and queue (P2.1)

Use [device.h](../include/gemu/device.h) with the [C11 client](../tests/device.c). Link `gemu_lib` with the C++ linker. [device.cpp](../src/v3d/device.cpp) calls the same [QPU engine](../src/v3d/execute.cpp) as direct QPU execution.

A buffer object (BO) owns GPU-visible bytes. A compute shader dispatch (CSD) describes the job. Try the queue client before integrating it. A successful run returns 0.

```sh
./build-release/tests/device_c11 examples/v3d/lanes.bin
```

1. Pass `gemu_v3d_device()` to `gemu_v3d_create`. Each context has an independent 32-bit address space, 256 MiB BO budget and FIFO queue. Serialize calls per context.
2. `gemu_bo_alloc` takes a nonzero byte VA, size and GPU read/write/execute mask. Both address and size must be multiples of four. BOs start zeroed. Map for exclusive host access and unmap before freeing or submitting. The mapped pointer expires at unmap. Code needs execute access and uniforms need read access. TMU accesses check permissions and bounds.
3. `gemu_submit_csd` copies the description and pins all live mappings. Freeing an unmapped BO releases its handle immediately. Queued jobs retain its storage and budget charge even if a later allocation reuses its address. Shared BOs expose earlier queued stores to later jobs. Host maps fail while any job retains the BO.
4. `gemu_fence_query` returns pending, complete or failed without progressing the queue. `gemu_fence_wait` executes through the requested fence, returns its own status and can be repeated. Descriptor validation, instruction and memory errors are reported at wait. A failed job retains earlier stores. Later jobs can still run. Query preserves error text and completed steps/waves. `gemu_last_error()` lasts until the next status call on that thread.
5. Free signaled fences with `gemu_fence_free`. Context destruction cancels pending jobs and releases storage. An optional synchronous observer and its user data must live through wait and must not reenter the context.

### CSD interpretation

The eight `cfg` words use V3D 7.1 QUEUED_CFG encoding. Code and uniform **byte lengths**, step budget (default 10,000,000) and observer are GEMU metadata. Compare the [Linux register definitions](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/v3d/v3d_regs.h), [Mesa shifts](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/common/v3d_csd.h) and [EwokOS CSD writer](https://github.com/MisaZhu/ewokos.hardwares/blob/27a13c018caadb03ac4658a2bd33cbd76ed882cd/raspi5/system/libs/videocore/src/v3d_g2d.c#L1878-L1997).

| Words | Accepted CL subset | Reconstructed example |
| --- | --- | --- |
| 0–2 | Upper 16 bits count X/Y/Z groups. Lower 16 bits are zero offsets. Each count is 1–65,535. | `80000 10000 10000` hex |
| 3 | Bits 7:0 group size (0 means 256), 11:8 one group per supergroup, 19:12 batches minus one. Raw CSD uses rounded-up batches. G2D capture requires a multiple of 16. Bits 25:20 accept 0 or exact last supergroup ID. No overlap. | `7180` hex |
| 4 | Total SIMD16 batches, using the driver's revision ≥6 rule | `40` hex |
| 5 | 8-byte aligned code VA plus propagate-NaNs bit 2, single-segment bit 1, four-thread bit 0. Bit 2 required. Hardware thread scheduling is unmodeled. | `40006005` hex |
| 6–7 | Uniform byte VA, then zero | `40008000 0` hex |

The captured request enters [g2dd](https://github.com/MisaZhu/ewokos/blob/eaf3e9feac1b2521d320e4f9edb3dc04fc890a9b/system/gui/drivers/g2dd/g2dd.c#L2337-L2456). [vc_cl](https://github.com/MisaZhu/ewokos.hardwares/blob/27a13c018caadb03ac4658a2bd33cbd76ed882cd/raspi5/system/libs/videocore/src/vc_cl.c) resolves SSBOs. [v3d_3d_cl_dispatch](https://github.com/MisaZhu/ewokos.hardwares/blob/27a13c018caadb03ac4658a2bd33cbd76ed882cd/raspi5/system/libs/videocore/src/v3d_3d.c#L3111-L3179) expands uniforms and constructs a job. The [newer driver](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/videocore/src/v3d_g2d.c#L1983-L2018) can set MAX_SG_ID. Replay uses zero as in the pinned SDK. For CFG4 the revision-specific EwokOS writer takes precedence over the generic minus-one comment in the Linux header. The actual daemon revision, MMIO contents, hardware VAs, completion signal and timings are unobserved.

## GEMUTRCE version 1 (P2.2)

One little-endian dispatch per file, no padding, at most 64 MiB. All counts, offsets, flags and status fields are 32-bit. The [reader](../src/v3d/trace.cpp) rejects unknown versions and sources, invalid counts, overlaps, wraparound, truncation, missing outputs and trailing bytes.

| In file order | Contents |
| --- | --- |
| Header | Eight ASCII bytes `GEMUTRCE` then 12 unsigned words in order. Version 1, arch 71, source (1 EwokOS G2D client, 2 host fixture), X, Y, Z, local size, entry bytes, image bytes, scalar word count, BO count, binding count. The source is a producer declaration. |
| Program and request | Entry name (1–127 printable non-space ASCII bytes, no terminator), complete KVD7 or KFAT image including native QPU code, then 0–64 job uniform words. |
| BOs | 1–8 records. Each has logical base, byte size, GPU permissions (1 read, 2 write, 3 both), then exactly that many pre-submit bytes. Bases and sizes are nonzero and word-aligned. |
| Bindings | 1–8 pairs of logical pointer and remaining byte span in SSBO binding order. Span must reach the containing BO end. Interior pointers are word-aligned. Aliases reference the same record. |
| Status | Two signed return values for synchronous dispatch and finish. Nonzero means an incomplete capture, rejected before replay. |
| Output | For every writable BO in order, its entire post-completion contents, including guards. At least one required. |

[parse_trace](../include/gemu/trace.hpp) creates a `Dispatch` and a separate `expected` vector. `replay` only receives `Dispatch`. The allocator avoids every source range and inserts gaps. It maps each BO once and adds each binding offset to its new base. The [image binder](../src/v3d/image.cpp) expands GPD3 QUNIFORM types 0 (literal), 1 (job uniform index) and 19 (relocated SSBO binding). It uses the captured group counts directly. No pointer guessing inside scalar words or BO payloads is supported.

In the example, job uniforms are `1003, 128`. The first input starts at offset 4. Logical bases `0x10000, 0x20000, 0x30000` become `0x40000000, 0x40002000, 0x40004000`. The reconstructed stream in hex is `ffff 19 80 3eb c 40000004 40002000 40004000`. Logical addresses replace SHM IDs and physical addresses. Access masks come from the client.

## Capture on an authorized EwokOS Pi 5

The [sample](../examples/p2/capture.c) uploads the 1,012-byte GPD3 blob of [pair_add](../examples/v3d/kernels.cu) from [kernels.v3d](../examples/v3d/kernels.v3d). See [kudacc reproduction](v3d-p1.md#fixtures-and-reproduction). The reusable [trace_dispatch helper](../examples/p2/g2d_trace.h) accepts the uploaded image, entry, synchronous CL request, scalar view and unique SHM segments with logical bases and permissions. Supply the same data used for program upload and dispatch. It snapshots the full segments, so use only synthetic or shareable data. Upload and dispatch go directly through libg2dclient. No CPU kernel or KUDA simulator is linked. A nonzero reply fails the run. CL_DISPATCH is synchronous on this route. CL_FINISH is an extra check and may be a no-op.

### Prepare the board tools

On macOS install the AArch64 bare-metal GNU tools (`aarch64-elf-gcc` and binutils), make, OpenSSH and standard shell utilities. Set `EWOKOS` to an absolute local checkout containing commit `eaf3e9feac1b2521d320e4f9edb3dc04fc890a9b`. Its hardwares submodule or `HARDWARES` Git directory must contain `27a13c018caadb03ac4658a2bd33cbd76ed882cd`. The build uses private archives under the build directory. Use a compatible g2dd ABI. Set `PI_HOST` to the authorized board and `PI_ALIAS` to the existing trusted host-key alias. Optional `PI_USER` and `PI_SSH_CONFIG` select the login and OpenSSH config. Export these variables before running.

```sh
bash examples/p2/build-board.sh
bash examples/p2/capture.sh
```

The [script](../examples/p2/capture.sh) requires strict host-key checking, verifies the image and transfers, and removes only its temporary board files. It prints a new local run directory under `build-board`. Set `RUN` to that directory and run the comparison.

```sh
python3 examples/p2/verify.py ./build-release/gemu "$RUN/pi.gemutrace"
cmp examples/p2/pi.gemutrace "$RUN/pi.gemutrace"
```

An identical capture makes `cmp` exit 0 silently. If it differs, retain both files. Check the image digest, client return codes, geometry and initial guards before interpreting an output difference. The source tag alone cannot authenticate a capture.

### Measured evidence

The 7,508-byte image was also rebuilt from the repository source with kudacc. `verify_v3d` validated all four entries and `cmp` confirmed byte identity with the board input.

Two fresh captures on EwokOS raspberry-pi5-2g, AArch64 16 KiB, produced identical 24,032-byte files. The temporary directories were removed and the installed `/lib/kuda/ops.v3d` digest was unchanged. The client printed the following on both runs.

```text
g2d_version=71 CL_PROGRAM=success blob_bytes=1012
CL_DISPATCH=0 CL_FINISH=0 groups=8 local=128
PASS synchronous_dispatch=1 fallback=none
```

| Artifact | SHA-256 |
| --- | --- |
| kudacc image | `fe39a8d83c9af81efedf8ea607664246ef9e35a8d382c7c6570529cf5eb1f014` |
| 33 native 64-bit instructions | `626aaced20820ad1eac2e490824a1a2c5c879ab8ede8881548bd4e8770b0ecd9` |
| Captured file | `c023e4948da69a86a6c87e2aab5602d678bc6225c619cb83f9e6b55b9a4ec043` |
| All 1,024 output words | `b7d0b00a9325f3bb7ff54e4af3889478bb2a6fdbb92a4b7e2bc88580378a9622` |

The host executed 8 × 128 invocations as 64 waves, with 2,099 interpreter steps. The tail remained `0xdeadbeef`. The [queue](../tests/device.c) and [trace](../tests/trace.cpp) tests also cover failures, address reuse, aliases, 15/16/17 tails and changed machine code. See [workgroup checks](v3d-p23.md) for multidimensional grids, barriers, atomics and `--reverse` replay. Packed supergroups, G2D shared allocation, spills and arbitrary embedded pointers remain unsupported on this capture path. See the separate [host KUDA port](v3d-p24.md) for live applications. For optional replay timing see [the timing model](v3d-p4.md).
