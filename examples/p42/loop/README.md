# When did the polling loop see DONE?

[简体中文](README.zh-CN.md) · [P4.2](../../../docs/v3d-p42.md) · [Virtual time](../../../docs/v3d-p4.md)

**Host simulation only.** GEMU can finish a dispatch while its caller is asleep. Measure from the accepted CFG0 write. Let D be the modeled DONE cycle, O the first successful driver read and R the return from `v3d_g2d_run_csd`. The disjoint durations are D, O − D and R − O. A sleep may span both sides of D. Adding that sleep again double counts it.

## Default check

Run from the repository root with a fresh build directory.

```sh
b=build-p42-loop-host
cmake -S . -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$b" --target mmio_unit
ctest --test-dir "$b" -R '^v3d\.mmio\.timing$' -V
```

[The MMIO test](../../../tests/mmio.cpp) runs the bundled `pair_add` dispatch. At cycle 15656 the default model posts DONE and asserts the unmasked IRQ after the final DMA. The test rejects completion one cycle early. Polling every 1, 1000 or 15657 cycles first sees DONE at 15656, 16000 or 15657 respectively. The last negative sample (or submission if none) and the first positive sample bound D. Adding the last polling period to D falls outside that interval.

## Optional replay of the pinned driver

Use Python 3.8+, a C++20 host compiler (`CXX`, default `c++`) and the Release library above. Set `EWOKOS` and `HARDWARES` to the two local Git repositories. With an existing board SDK, set `sdk` to its root and run only the last line. The smaller KUDA host export lacks the driver.

```sh
sdk="$b/sdk"
mkdir -p "$sdk/hardwares"
git -C "$EWOKOS" archive eaf3e9feac1b2521d320e4f9edb3dc04fc890a9b \
    system/gui/drivers/g2dd/g2dd.c | tar -xf - -C "$sdk"
dir=raspi5/system/libs/videocore/src
git -C "$HARDWARES" archive b8c3cae8c23c21749759ca6288a5639648493967 \
    "$dir/v3d_g2d.c" "$dir/v3d_g2d.h" | tar -xf - -C "$sdk/hardwares"
python3 -B examples/p42/loop/run.py "$sdk" "$b"
```

[run.py](run.py) uses [stage.py](../board/driver/stage.py) to check source digests and extract both function bodies under the build directory. The daemon source is checked but never executed. The adapter renames the functions, substitutes word-indexed MMIO proxies for register pointers and maps ARM barriers to virtual ticks. It keeps the driver branches, register offsets, cache maintenance, launch guard and MMU checks. [loop.cpp](loop.cpp) runs two 16-lane stores through the C11 MMIO API, checks all output and guard words, and advances the device at its own deadlines throughout each sleep. The driver polls with interrupts masked.

All values below are cycles relative to CFG0. Each register read takes two cycles and samples in the middle. A write, barrier, poll hint or driver clock read costs one cycle. The nominal model clock is 1 GHz. The three scenarios use spin polling, the driver's `usleep(500)` with exact virtual wakeup, or a 300-cycle pause before the first read. These CPU costs are experimental choices.

| Scenario | Last DMA | D | O | R | Completion evidence | `last_before` | `done_after` |
| --- | ---: | ---: | ---: | ---: | --- | ---: | ---: |
| Spin | 213 | 220 | 221 | 238 | Busy to idle | 212 | 222 |
| Yield | 213 | 220 | 500008 | 500025 | DONE latch | 2 | 500009 |
| Late | 213 | 220 | 303 | 320 | DONE latch, busy missed | absent | 304 |

The original (`plain`), disabled recorder (`off`) and zero-cost timestamps (`zero`) must agree on every driver MMIO operation, value and time. The last two columns come from `zero`. They bracket completion using the start of the previous unsuccessful attempt and a timestamp after success. If `last_before` is absent (printed as 0), fall back to the submission bracket. The successful read alone can miss D entirely. In the yield case it spans [500007, 500009]. The 500000-cycle sleep is already inside R. Even D plus that sleep would exceed R.

Charging two cycles per added timestamp (`cost2`) changes the spin path to a latch read at 223 and return at 246. D stays at 220. No guest, IPC, ISR, scheduler or board latency is measured. GEMU uses the low four CSD status bits for busy and clears CURRENT_CFG4 on completion. The board sampler's `0x400` and the driver's all-ones CFG4 retirement fallback have different semantics and are excluded here.
