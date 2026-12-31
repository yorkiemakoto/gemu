# QEMU virt compute device and EwokOS checks

[简体中文](README.zh-CN.md) · [Documentation](../../docs/README.md) · [Registers and MMU](../../docs/v3d-p3.md) · [P4 timing](timing.md)

The optional [SysBus device](gemu-v3d.c) runs the GEMU library inside `qemu-system-aarch64`. The [machine patch](qemu-11.1.4.patch) adds `gemu-v3d=on` to Arm virt. The default and explicit `off` leave the window unmapped, omit the DT node and create no device. The normal GEMU build has no QEMU dependency.

With the device present, functional stepping remains the default. Add `-global gemu-v3d.timing=on` for the [P4 model, virtual clock checks and EwokOS comparisons](timing.md). The scripts now default to `build-p4-qemu` so the new trace patch and logs stay separate from P3 builds. Existing v5 images can be used unchanged.

## Choose the test level

| Goal | Required inputs | Evidence |
| --- | --- | --- |
| [Exercise MMIO without QEMU](../../docs/v3d-p3.md) | Default GEMU build | DMA, page faults and IRQ callbacks |
| [Test the virtual board](#build-and-run-qtest-from-the-repository-root) | Patched QEMU 11.1.4 | Device tree, GIC lines and virtual deadlines without a guest OS |
| [Check guest completion](#rebuild-and-run-the-guest) | QEMU and v5 disks | Guest readback, interrupt acknowledgement and waiter release |

Read the [known cold-boot failures](timing.md#fixed-cold-boots-and-wake-evidence) before evaluating a guest run. Correct stores alone do not prove that the guest awakened.

## Build and run QTest from the repository root

Tested on Darwin arm64 with Apple Clang 21, CMake 4.5.1, Ninja 1.13.2, Python 3.9.6, Meson 1.11.1 from the QEMU archive, GLib 2.90.2, pixman 0.46.4 and dtc 1.8.1. Provide pkg-config, zlib, libfdt headers and library, `fdtget`, Python venv, pip, setuptools, wheel, Bash, curl, shasum, tar with xz support and patch. Set `DTC_PREFIX` for a nonstandard libfdt prefix. Use a build path without spaces. Linux has not been tested.

```sh
./ports/qemu/build.sh
Q=build-p4-qemu
"$Q/obj/qemu-system-aarch64" --version
ctest --test-dir "$Q/gemu" --output-on-failure
python3 -B ports/qemu/qtest.py "$Q/obj/qemu-system-aarch64" --logs "$Q/logs"
python3 -B ports/qemu/qtest_timing.py --build "$Q"
```

Both scripts should exit 0. Look for `bitwise=1003 guards=21` and `lanes=114 cycles, stores=16 before IRQ, no early DONE`. If a Unix socket path is too long, use a shorter build path and pass it consistently through `--logs` and `--build`. Run Python without `-O` so assertions stay enabled.

[build.sh](build.sh) verifies `qemu-11.1.4.tar.xz` against SHA-256 `2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458` from the matching Homebrew formula. It tries download.qemu.org and then the MacPorts distfiles mirror. For an offline archive, put the file in the build directory first. On older Python without tomli, pip installs tomli 2.2.1 under that directory. The script builds a PIC Release library, generates private pkg-config metadata, patches a fresh export, copies the device source and builds the AArch64 system binary with TCG. It performs no system installation. Use a fresh directory argument when changing the patch. `JOBS` defaults to 8.

[QTest](qtest.py) talks to the binary through the QTest and QMP protocols. It builds an external GPU page table in RAM at `0x41000000` and splits code, uniforms and output across nonadjacent physical frames. It derives inputs from the [pinned G2D capture](../../examples/p2/pi.gemutrace) with an [independent decoder](pair_add.py). Only pre-dispatch bytes reach guest RAM. Explicit virtual clock advances drive execution. The test reads the connected GIC distributor's ISPENDR8 and checks the DMA store counts at IRQ assertion. It also checks widths, unaligned, read-only and unsupported accesses, busy rejection, changed data with identical CFG0–7, masked pending delivery, W1C, invalid and read-only PTEs after 512 stores, self-MMIO and unmapped DMA rejection, in-flight SMS and system reset, fresh resubmission and simultaneous independent CORE0/HUB levels. QTest has no guest ISR.

## Board contract

```sh
"$Q/obj/qemu-system-aarch64" -cpu max -nodefaults -display none -nic none \
  -machine "virt-11.1,accel=tcg,gic-version=3,gemu-v3d=on,dumpdtb=$Q/logs/virt.dtb"
fdtget -tx "$Q/logs/virt.dtb" /v3d@b000000 reg
fdtget -tx "$Q/logs/virt.dtb" /v3d@b000000 interrupts
```

```text
0 b000000 0 40000
0 f9 4 0 fa 4
```

- Use `virt-11.1`, GICv3 and TCG with `-cpu max`, or the QTest accelerator. The device is at QOM path `/machine/v3d`. DT reports `gemu,v3d-7.1`, `dma-coherent`, interrupt names `core0`, `hub` and level-high SPI 249 and 250, corresponding to INTID 281 and 282. The 256 SPI inputs cover both. The platform bus uses SPIs 112–175. In `info mtree`, virtio ends at `0x0a003fff`, GEMU occupies `0x0b000000–0x0b03ffff` and the platform bus begins at `0x0c000000`.
- Aligned little-endian 32-bit register transactions use relative offsets. QEMU checks 8-byte requests intact before splitting. Unsupported operations return bus errors. The [MMU](../../src/v3d/mmu.cpp) translates each aligned word separately across GPU pages. DMA checks the whole range against the machine RAM link under RCU and uses memory-only AddressSpace transactions, propagating failure. Device MMIO cannot be entered recursively through a guest PTE.
- The QEMU big lock serializes MMIO and virtual timer work. In functional mode, each accepted CFG0 schedules up to 128 SIMD instructions per callback at a positive interval of 10,000 virtual ns for yielding. Timed mode uses the core's next event instead. Query checks the submission token and active state before and after stepping. Reads never execute work. Reset cancels the timer and clears both lines. Unrealize frees the timer before destroying the core. Calibrated hardware timing, migration, rendering and Pi power management are outside scope.

## Rebuild and run the guest

The [guest builder](guest/build.sh) exports three pinned Git commits, checks the submodule pointers and builds a stock GUI, a CPU control with the original KUDA clients and three v5 test images. Choose an unused output directory. By default the script fetches each pinned object from GitHub into that directory. Alternatively set `EWOKOS_DIR`, `HARDWARES_DIR` and `PROJECTS_DIR` to absolute paths of existing Git repositories, including bare repositories. The tested build used local Git objects. The script leaves the input repositories unchanged and installs no tools.

| Repository | Pinned commit |
| --- | --- |
| [EwokOS](https://github.com/MisaZhu/ewokos) | `178b1911af6651810a220025f62b33b7297523a8` |
| [hardwares](https://github.com/MisaZhu/ewokos.hardwares) | `1229431940b49153f078760d7c0d7958a06dd439` |
| [projects](https://github.com/MisaZhu/ewokos.projects) | `b3adf51aa4e58af81725299dcc07ff1f01dd1637` |

The tested Darwin arm64 setup also used Git, GNU Make 3.81, Homebrew `aarch64-elf-gcc` 16.2.0, GNU ld 2.47.20260726, Apple Clang and e2fsprogs 1.47.4 including `debugfs`. Other versions may change binary hashes. Cross-toolchain aliases and header links stay inside the build. Set `JOBS` to adjust parallelism from six. The AArch64 guest uses 16 KiB CPU pages and 4 KiB GPU pages.

The [P3.5 guest patch](guest/guest.patch) targets only the pinned private exports. Two tab-indented files use zero-context diffs. The script applies it with `patch -p1`. The guest uses the native Pi compute driver, skipping Pi power, clock and mailbox operations. The BSP preserves the DT at x0 and checks the node, window, IRQs and coherency before mapping MMIO. g2dd checks shared memory and DMA ownership and bounds, maps the current job's code, uniforms and buffers, and quarantines the device on timeout. The guest registers only CORE0. QTest covers HUB delivery. This configuration uses private kernel calls for trusted tests with one synchronous job at a time. General graphics, arbitrary shaders and driver recovery are out of scope.

The [build rules](guest/guest.mk) compile the [G2D client](guest/p35pair.c) and [KUDA client](guest/p35kuda.c). Only the 1,012-byte GPD3 program from the historical capture goes into the image. The KUDA module is built from the pinned sources. A compile flag masks DONE and a [second patch](guest/mask-second.patch) limits masking to job two. The [payload check](guest/check.py) verifies the kernel, ELF, g2dd, two clients, two compute files, capabilities and startup files per image. All 27 matched on rebuild. Alternatively point the variables to existing image copies with `kernel/kernel8.img` and `system/root_aarch64.img`.

```sh
G="$Q/ewokos"
./ports/qemu/guest/build.sh "$G"
python3 -B ports/qemu/guest/check.py "$G"
GUI="$G/gui"
CONTROL="$G/control"
NATIVE="$G/native-v5"
MASKED="$G/masked-v5"
SECOND="$G/second-v5"
```

### Run acceptance checks

Run each command independently. The `all` profile combines two applications. The other profiles include separate negative controls. Successful checks end with `PASS unchanged kernel and disk`. Retain each failed run directory for diagnosis.

```sh
python3 -B ports/qemu/accept.py "$NATIVE" --build "$Q" --test all
python3 -B ports/qemu/accept.py "$NATIVE" --build "$Q" --test pair
python3 -B ports/qemu/accept.py "$NATIVE" --build "$Q" --test kuda
python3 -B ports/qemu/accept.py "$NATIVE" --build "$Q" --test bounds
python3 -B ports/qemu/accept.py "$MASKED" --build "$Q" --test masked
python3 -B ports/qemu/accept.py "$MASKED" --build "$Q" --test kuda-masked
python3 -B ports/qemu/accept.py "$SECOND" --build "$Q" --test kuda-second
python3 -B ports/qemu/accept.py "$GUI" --build "$Q" --test smoke
python3 -B ports/qemu/accept.py "$CONTROL" --build "$Q" --test cpu
```

All three tested images used kernel SHA-256 `0089a822c452cba4db1ee54e61be1f625917bbeb9c73603d9cf7ee7472f224b8`. The table lists the original root disks. The ext3 UUID and timestamps change whole-disk hashes on rebuild.

| Directory | Root disk SHA-256 | IRQ policy |
| --- | --- | --- |
| `native-v5` | `d727d4fc6417ba904356d1ca75be785163ebd89a70a0025a0648b2f5982b6269` | Unmask DONE before each submission |
| `masked-v5` | `fecbfc8f6557d65cdf8a476f626d450b7239e82b40794d2c797800f2e75e7139` | Mask DONE from the first job |
| `second-v5` | `f12d0c3486502668b85a678c4ec1c219018498a2b8eee20341e4b32bf0af042d` | Mask DONE on the second job only |

[accept.py](accept.py) checks image hashes before and after the run and records separate [boot](boot.py) directories under `$Q/logs`. The `all` profile runs `p35pair` followed by `p35kuda` in a single boot, repeating with the device off and with the option omitted. The separate `kuda` test also forces CPU with the device present. Each uses a private snapshot, no networking, two vCPUs, 2 GiB RAM and a bounded serial session. Inspect `command.txt`, `SHA256SUMS`, `serial.log`, `qemu.log` and `trace.log`. The latter includes guest data. Keep it private. For an interactive session, log in as `guest`, then run `p35pair`, `cat /dev/log` and `devcmd /dev/g2d stat`. Terminate only that QEMU process when done.

### Start an interactive guest

```sh
TMPDIR="$PWD/$Q/tmp" "$Q/obj/qemu-system-aarch64" -L "$Q/qemu-11.1.4/pc-bios" \
  -machine virt-11.1,highmem=on,gic-version=3,accel=tcg,gemu-v3d=on \
  -cpu max -smp 2 -m 2048 -nodefaults -display none -nic none -monitor none \
  -serial stdio -snapshot -kernel "$NATIVE/kernel/kernel8.img" \
  -drive "file=$NATIVE/system/root_aarch64.img,format=raw,id=blk0,if=none" \
  -device virtio-blk-device,drive=blk0 -device ramfb -device virtio-tablet-device \
  -device virtio-keyboard-device -audiodev none,id=none0 \
  -device virtio-sound-device,audiodev=none0
```

A single launch records evidence. [verify.py](verify.py) checks it and [reject.py](reject.py) tests damaged copies with stale ISR tickets and sequences, absent wake or IAR, missing DMA, CPU fallback and inserted latch, busy or CURRENT_CFG reads.

```sh
RUN=$(python3 -B ports/qemu/boot.py "$NATIVE" --build "$Q" --mode on)
python3 -B ports/qemu/verify.py "$RUN"
python3 -B ports/qemu/reject.py "$RUN"
RUN=$(python3 -B ports/qemu/boot.py "$NATIVE" --build "$Q" --test kuda)
python3 -B ports/qemu/reject.py "$RUN" --test kuda
```

### Evidence and limits

- `p35pair` uses shared buffers through libg2dclient, g2dd and the native V3D driver. The BSP examines the boot DT before mapping. The two jobs have identical CFG0–7. Each reads the original 66 code words, issues 2,099 steps in 64 waves and writes 1,003 results. The verifier walks logged PTEs, checks live inputs and each store by address, compares all 1,024 words printed by the application including 21 guards, then runs standalone `gemu diff`. PL011 readback rows must be intact. Interleaved or incomplete rows fail validation.
- Only pass 0 matches the historical Pi 5 G2D inputs and program. The 4,096-byte output SHA-256 is `b7d0b00a9325f3bb7ff54e4af3889478bb2a6fdbb92a4b7e2bc88580378a9622`. Pass 1 changes both inputs and yields `79a16affb7fdbcbd9c9b66ed6033bc6702b653671c1997e9e9420b4a61edfa7e`. Its comparison uses a CPU reference and a synthetic host fixture. The Pi capture has no MMIO, addresses of physical pages or IRQ trace. All new IRQ observations come from emulated GICv3 and the running guest. No new hardware runs were made.
- Each submission must have a new token, a completed DMA stream before CORE0 assertion, a GIC distributor transition, IAR1 and EOIR1 for 281, DONE, W1C and clear readback. The driver must report a matching ISR ticket, exactly one sequence increment, and a matching waiter and wake. The test rejects completion polling between CFG0 and acknowledgement. Pre-submit queue checks and post-ISR maintenance are separate. Device IRQ tracing occurs inside the core callback, so raising precedes the host retirement trace and lowering precedes the W1C write trace.
- [KUDA checks](kuda.py) run the guest runtime with `VideoCore VII (V3D 7.1)`. They verify `vec_add` at byte offsets 0 and 4 and in-place `scale_f32`, checking the live inputs and 1,027 stores through the page tables for each job. The client saves 1,035 words before freeing the buffers and prints them after dispatching all jobs. The verifier checks each word against the CPU reference including eight guards, return codes, pinned physical ranges, SSBO access roles, unpins and kernel release of the blocked waiter. A v4 run had interleaved serial output. The v5 parser requires 115 consecutive rows of nine words per result and rejects missing or interleaved rows. The guest module SHA-256 is `917fe6ee6a0fe3b98da3ff3505e70b7c635820d36768af2ec2abc129bff1d6cc`. The trace contains 108 of 204 code words on the executed vector path and all 76 for scale. Standalone comparisons use the full guest module and CPU-derived fixtures. These cases have no matched historical Pi results.
- Explicit off and omitted-option runs must boot normally, report DT absence, respond with `V3D unavailable` and reject native work. The older `pair-v1` caused a g2dd data abort with the device absent and fails this check. KUDA must also reject a forced CPU backend when the device exists. The original no-device control prints `EwokOS KUDA sim (CPU)` and passes both 1,027-value vector checks. Its full suite still fails at `q8_0_row K=256 tok=0 i=64` with NaN in place of 82. The CPU control only tests fallback. It cannot establish native execution.

### Combined run and IRQ timeouts

- A strict `native-v5` pass requires five CFG0 submissions, 5,087 device stores, 5,153 guest readback words, five GIC acknowledgements and five kernel wakes. ISR sequence numbers advance from 0 to 5. A separate KUDA boot advances from 0 to 3. Allocations can differ across launches. The checks use submission records and page tables. The `bounds` profile requires nine invalid DMA or shared memory requests to fail and one valid program request to succeed without a CSD submission. See [fixed cold boots and wake evidence](timing.md#fixed-cold-boots-and-wake-evidence).
- On `masked-v5`, the G2D job produces 1,003 correct stores and the guest reports `dispatch=-3 finish=-1`. In a separate KUDA boot, the first `vec_add` produces 1,027 correct stores and returns `719` without any successful operation or readback.
- On `second-v5`, the first `vec_add` must return all 1,035 words and be the only successful `op`. The second uses identical CFG with changed inputs, produces 1,027 correct stores and returns `719` without a readback. The third job must never submit.
- Each masked job must lack a CORE0 assertion, GIC acknowledgement, ISR increment and kernel wake. The driver quarantines the device on timeout. Diagnostic reads after timeout show DONE `0x40`, zero low four bits of STATUS and mask `0xffffffff`. Completed DMA alone cannot establish guest completion.
- For the earlier G2D image, `--test pair-v2` checks on, off and default. That version reports the waiter awakened by the ISR but lacks the separate kernel block/release record required by the v5 checks.
