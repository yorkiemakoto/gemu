# V3D 7.1 and kudacc image research

[Documentation](README.md) · [Current support](v3d-p1.md) · [Host validation](validation.md) · [简体中文](v3d.zh-CN.md)

Use these format notes to inspect a kudacc file or investigate a loader error. They describe the inspected compiler and driver revisions. The [current support matrix](v3d-p1.md#support-matrix) lists which fields and instructions GEMU executes. In particular the driver can describe spill storage and packed groups that the interpreter rejects. The [original comparison plan](#integration-and-hardware-comparison-proposed-during-p0) remains below.

## Inspect a bundled image

From the repository root after the [quickstart](../README.md), read the container signature, then disassemble the selected entry.

```sh
od -An -tx1 -N 8 examples/v3d/kernels.v3d
./build-release/gemu v3d disasm examples/v3d/kernels.v3d --entry pair_add
```

Expect `4b 56 44 37 01 00 00 00` (KVD7 v1) and 33 instructions, PC 0 through 32. For a KFAT file, locate the arch 71 payload first. If the header looks right but the record table fails, check both record sizes below before inspecting the QPU words.

## Evidence and scope

The [Mesa V3D documentation](https://docs.mesa3d.org/drivers/v3d.html) identifies Raspberry Pi 5 with V3D 7.1. The [Linux V3D documentation](https://docs.kernel.org/gpu/v3d.html) describes CSD compute dispatch. The field descriptions below come from public implementations and local source inspection. They cover only part of the hardware. The [EwokOS kudacc guide](https://github.com/MisaZhu/ewokos/blob/master/docs/wiki/31-kudacc.zh.md) explains compilation, but the SSBO limit varies by revision.

The original survey found an unpopulated hardware submodule at `b547b131e` and only nv/qc kudacc backends in `ewokos.projects` at `128b3330`. The tables below use the following matching snapshots.

| Project | Revision inspected | Key sources |
| --- | --- | --- |
| EwokOS | `9bd32e040` | [Program headers and dispatch structures in g2dclient.h](https://github.com/MisaZhu/ewokos/blob/9bd32e040022ccb0486e72a5c1f2197b23119d6f/system/gui/libs/g2dclient/include/g2dclient/g2dclient.h#L651-L872) |
| ewokos.projects | `450d81ee` | [driver.c](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kudacc/src/driver.c), [kudacc-v3d writer](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kudacc/backends/v3d/main.c), [verify_v3d.c](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kudacc/tests/verify_v3d.c) |
| ewokos.hardwares | `515ee781` | [v3d_kuda_image.h](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/kuda/include/v3d_kuda_image.h), [v3d_module_parse](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/kuda/src/image.c), [v3d_launch](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/kuda/src/backend.c#L708-L849) |

## From file to code

`--target raspi5` selects kudacc-v3d. The backend reads kmeta containing GLSL, generates a compute program with pglcompiler and v3dcompiler and packages it as KVD7. The driver may wrap that payload in KFAT. Determine the container from the magic bytes because the `.v3d` extension can describe either form. All fields below are little-endian. Offsets and lengths are in bytes unless marked as dwords (4 bytes).

1. **Optional KFAT v1** has a 12-byte header containing magic, u16 version, u16 entry_count and u32 total_bytes. Each record has six u32 fields in order, arch, kind, offset, size, flags and reserved. The V3D record uses arch 71 and kind 4. Its payload is 8-byte aligned from the start of the outer file. [kfatbin.h](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kuda/libs/kuda/src/kfatbin.h) defines the layout. [module.c](https://github.com/MisaZhu/ewokos.projects/blob/450d81eef9f4a0b3a2fde507f991bc8c2347a534/kuda/libs/kuda/src/module.c#L129-L174) selects the architecture and passes its payload to the backend.
2. **KVD7 v1** has a 32-byte header with eight u32 values, `0x3744564b`, 1, header_bytes, total_bytes, kernel_count and three reserved words. A contiguous record table follows. The loader accepts 1–128 kernels. Blob offsets are relative to the KVD7 start and aligned to 8 bytes. The writer sets total_bytes to the end of the last blob.
3. **GPD3 v6** blobs have a fixed program header and a compute payload. [v3d_blob.c](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/v3d_blob.c#L191-L200) writes QPU words, uniform types and uniform data in that order. VS, FS, coord and CS2 instruction counts and cs_is_geom must be zero. Workgroup shape, shared memory and spill size must agree with the enclosing record.

### Current KVD7 record (584 bytes)

The investigation checked structure offsets with Clang's `-fdump-record-layouts-complete` and read the samples field by field in little-endian order. The C writer emits the structure directly, including ABI padding.

| Record offset | Type | Meaning |
| --- | --- | --- |
| 0 | char[128] | Kernel name with a final zero byte |
| 128, 132 | u32 × 2 | blob_offset, blob_bytes |
| 136, 148, 152, 156 | u32[3], u32 × 3 | local_size, shared_size, spill_size, uniform_dwords |
| 160…176 | u16 × 9 | nparams, param_base, param_total, pointer_count, scalar_count, null_mask_dword, null_mask_present, rows_per_group, grid_stride |
| 178, 184 | Two u16[3] arrays | gdim_dwords, bdim_dwords, with 0xffff for unused entries |
| 190 | 32 × 8 bytes | Each entry has u16 ordinal, offset, size and flags. Offset is relative to the parameter window. Bit 0 of flags marks the row count. |
| 446 | u8[8] | Pointer parameter ordinal for each SSBO binding |
| 454 | 32 × 4 bytes | Each entry has a u16 ordinal and uniform_dword. Two padding bytes follow the table. |

The compiler supports 1–32 parameters and uses param_base 0x160. Four-byte scalars and eight-byte pointers use natural alignment and must fit inside param_total. Reflected scalars, the optional null-pointer mask and grid dimensions must fit inside uniform_dwords, a dispatch window of at most 64 dwords. The compiler subset accepts up to eight SSBOs and three nonzero local_size dimensions with a product of at most 256. It rejects shared memory and shuffle. The spill_size field measures spill storage in bytes per thread.

**Two layouts share a version.** [Hardware revision 5065e8e7](https://github.com/MisaZhu/ewokos.hardwares/commit/5065e8e7a8149fc9dd95bae369a67377e6fa01dc) raised the SSBO limit from four to eight without changing version 1. The older scalar table starts at 450 in a 580-byte record. Some documentation still lists four SSBOs. The [standalone loader](../src/v3d/image.cpp) checks both layouts and requires exactly one valid candidate. The [host KUDA port](v3d-p24.md) pins a four-binding BSP. Alignment of the first blob can hide the record-size difference in single-kernel files.

### GPD3 header and samples

The GPD3 header occupies 684 bytes. Offsets 0, 4 and 24 hold u32 magic `0x33445047`, version 6 and payload_bytes. Offsets 608 and 612 hold u32 `cs_qpu_words=W` and `cs_num_uniforms=U`. Three local_size values start at 616. Offsets 628 and 632 hold shared and spill sizes. The three bytes at 636…638 hold threads, single_seg and is_geom. Offset 644 holds cs2_qpu_words.

The compute payload must satisfy `blob_bytes = 684 + payload_bytes` and `payload_bytes = 4 × (W + 2U)` with U ≤ 16384. W counts 32-bit words. Check that it is nonzero and even before decoding W/2 instructions. The first instruction starts at blob+684, which is unaligned for a 64-bit load. Copy the bytes or decode them individually. Each uniform array contains U u32 values, independent of the per-dispatch scalar window length.

An independent read-only script extracted KFAT entries from two existing `ops.v3d` files and checked the GPD3 magic, version, bounds, size equations, instruction counts, local_size, shared memory and spill sizes for every record. Neither sample was recompiled or included in this repository.

| KFAT SHA-256 prefix | File bytes | KVD7 offset / size | Kernels × record size | First vec_add blob offset / size | W / U |
| --- | ---: | --- | --- | --- | --- |
| `cc20e0edacb9` | 218844 | 40 / 218804 | 55 × 584 | 32152 / 1668 | 204 / 21 |
| `00586f9d0213` | 165436 | 40 / 165396 | 39 × 580 | 22656 / 1684 | 208 / 21 |

The 55-kernel payload matched the adjacent raw `ops_all.v3d` byte for byte (SHA-256 prefix `5d8a22ca9424`). Its vec_add uses local_size 128×1×1. Three pointer parameters and one scalar occupy 28 bytes. The scalar is in uniform[0], grid X in [1] and block X in [2]. The program contains 102 instructions and 21 uniform descriptor pairs.

## V3D 7.1 instructions and dispatch

The local Mesa [qpu_pack.c](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/qpu/qpu_pack.c) and [qpu_instr.h](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/qpu/qpu_instr.h) number bits from the least significant bit, 0. A nonzero MUL field selects ALU decoding. A zero MUL field with `(sig & 24) == 16` selects a branch. Other top-level classes are rejected.

| ALU bit ranges | Purpose |
| --- | --- |
| 63…58, 57…53 | MUL opcode, signal table index |
| 52…46 | Conditions and flags, or a destination address and magic bit for certain signals |
| 45, 44, 43…38, 37…32 | MM, MA, MUL and ADD write addresses |
| 31…24 | ADD opcode |
| 23…18, 17…12, 11…6, 5…0 | Read addresses C and D for MUL, A and B for ADD |

Decoding on 7.1 combines the opcode, B or D and the signal. The signal table covers THRSW, LDUNIF, LDTMU and small-immediate selection for each input. [Mesa's fix for 7.1 rounding instructions](https://chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa/%2B/78425bb3d03e90842154a5dfd4d3ed234fe55840) agrees with the local `v3d71_qpu_add_unpack` implementation. The FROUND group takes input unpacking from B[3:2]. The first vec_add word, `0x38403186bb03f000`, has MUL=14, D=63, ADD=187 and B=0. Both slots are NOPs, but sig=2 still loads a uniform. Skipping this word changes execution.

Branches reinterpret the fields. Bits 34…32 hold the condition, 22…21 MSFIGN, 17…15 BDU, 14 UB, 13…12 BDI and 11…6 read address A. The offset is `(bits[31:24] << 24) | (bits[55:35] << 3)`. In [qpu_schedule.c](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/v3dcompiler/mesa/src/broadcom/compiler/qpu_schedule.c#L2926-L2978), a relative branch adds the byte displacement to PC+4 after three delay slots. The uniform stream can branch as well. The compiler schedules THRSW at program end, but an ordinary THRSW does not have V1 END semantics.

At runtime `v3d_module_parse` validates and retains the image. `v3d_launch` uploads it on demand and recomputes group counts using the compiled local_size. The rows_per_group and grid_stride fields can adjust the grid further. In this revision grid_stride caps X at 24 groups. The runtime binds pointers and scalars and calls [vc_cl_program / vc_cl_dispatch](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/videocore/src/vc_cl.c) through g2d CL. [expand_uniforms](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/videocore/src/v3d_3d.c#L1748-L1910) interprets types 0, 1, 19, 31 and 32 as constants, dispatch window indices, SSBO addresses, spill addresses and per-thread spill sizes respectively. [CSD submission](https://github.com/MisaZhu/ewokos.hardwares/blob/515ee781686b59284efb1446d0d04ea14485215a/raspi5/system/libs/videocore/src/v3d_g2d.c#L1864-L2018) batches 16 invocations and can combine workgroups. CFG0…2 encode the three group counts, CFG3 controls grouping, CFG4 contains a batch-related count and CFG5/6 hold code and uniform addresses. The cs_threads field configures hardware threads independently of SIMD width.

## Integration and hardware comparison proposed during P0

1. Implement an independent read-only fixed-width little-endian parser. Check actual file lengths, table size multiplication, offsets, overlap, parameter ordinals and scalar bounds. Compare raw images and KFAT against matching verify_v3d and runtime loader revisions. Cover truncation, wrong architectures, older records and ambiguous layouts.
2. Pin a Mesa revision and compare native words against its disassembly. Construct minimal programs for dual issue, flags, branch delay slots and uniform consumption. Verify slot read/write order, THRSW termination, TMU request and response order, predicates and floating-point special cases. Diagnostics for unsupported fields should include kernel name, PC and raw word.
3. Match launch arguments and address translation. Check 64-bit KUDA pointer mapping to device IOVAs, supergroups, thread indices, grid_stride, null pointers and spills. Start with integer loads, stores and vector operations, then add multi-group reductions. Execute the instructions directly without substituting host operators for unsupported behavior.
4. Once hardware testing is authorized, compare Pi 5, the emulator and an independent reference with the same image digest, entry, input bytes, arguments and grid. Include sizes 1, 15, 16, 17, 127, 128, 129 and multi-group tails. Record firmware, hardware revision, compiler commit and actual launch geometry. Require bitwise agreement for integers and guard words. Define tolerances and NaN and subnormal rules before floating-point comparisons. Repeat runs and preserve the first mismatching index, expected and observed values and emulator PC. [P2.2](v3d-p2.md) completed the same-image comparison at 1,003 elements. Other shapes still need hardware testing.
