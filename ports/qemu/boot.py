#!/usr/bin/env python3
"""Boot a supplied EwokOS image in a private snapshot and capture serial + GIC."""
import argparse
import os
from pathlib import Path
import selectors
import shlex
import signal
import subprocess
import tempfile
import time

from timing import add_options, selected

TESTS = {"pair": "p35pair", "kuda": "p35kuda", "cpu": "kuda_vec_add",
         "force-cpu": "p35kuda force-cpu", "smoke": "dltest",
         "bounds": "p35kuda bounds", "masked": "p35pair", "pair-v2": "p35pair",
         "kuda-masked": "p35kuda", "kuda-second": "p35kuda", "all": "p35kuda"}


def boot(build, image, test, mode, timeout, timing=None, *, defer_pair=False, run=None,
         wake_probe=False):
    if defer_pair and test not in ("all", "pair"):
        raise ValueError("deferred pair output requires pair or all")
    logs = build / "logs"
    logs.mkdir(exist_ok=True, parents=True)
    if run is None:
        run = Path(tempfile.mkdtemp(prefix=f"{test}-{mode}-", dir=logs))
    else:
        run.mkdir()
    print(run, flush=True)
    trace = run / "events"
    trace.write_text("gemu_v3d_*\ngicv3_dist_set_irq\ngicv3_icc_iar1_read\ngicv3_icc_eoir_write\n")
    machine = "virt-11.1,highmem=on,gic-version=3,accel=tcg"
    if mode != "default":
        machine += ",gemu-v3d=" + mode
    args = [str(build / "obj/qemu-system-aarch64"), "-L", str(build / "qemu-11.1.4/pc-bios"),
            "-machine", machine, "-cpu", "max", "-smp", "2", "-m", "2048", "-nodefaults",
            "-display", "none", "-nic", "none", "-monitor", "none", "-serial", "stdio",
            "-snapshot", "-kernel", str(image / "kernel/kernel8.img"), "-drive",
            f"file={image}/system/root_aarch64.img,format=raw,id=blk0,if=none",
            "-device", "virtio-blk-device,drive=blk0", "-device", "ramfb",
            "-device", "virtio-tablet-device", "-device", "virtio-keyboard-device",
            "-audiodev", "none,id=none0", "-device", "virtio-sound-device,audiodev=none0",
            "-trace", f"events={trace}", "-D", str(run / "trace.log")]
    if timing and mode == "on":
        args.extend(timing.options())
    if wake_probe:
        args.extend(["-qmp", "unix:wm,server=on,wait=off"])
    (run / "command.txt").write_text(shlex.join(args) + "\n")
    deadline = time.monotonic() + timeout
    pending = b""

    def expect(marker):
        nonlocal pending
        while marker not in pending:
            left = deadline - time.monotonic()
            if left <= 0 or not selector.select(left):
                raise TimeoutError(marker)
            data = os.read(vm.stdout.fileno(), 65536)
            if not data:
                raise RuntimeError(f"QEMU exited before {marker!r}, see {run}")
            serial.write(data)
            pending += data
        result, pending = pending.split(marker, 1)
        return result

    def command(text):
        vm.stdin.write(text.encode() + b"\r")
        vm.stdin.flush()
        return expect(b"guest$").replace(b"\r", b"")

    with (run / "serial.log").open("wb", buffering=0) as serial, \
            (run / "qemu.log").open("wb") as error, selectors.DefaultSelector() as selector:
        vm = subprocess.Popen(args, cwd=run, env=dict(os.environ, TMPDIR=str(run)),
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=error)
        try:
            selector.register(vm.stdout, selectors.EVENT_READ)
            banner = expect(b"[/dev/tty0] login: ")
            for marker in (b"aarch64-16k", b"SMP bring-up done", b"ext3_init ret=0", b"mount published"):
                if marker not in banner:
                    raise RuntimeError(f"missing boot marker {marker!r}")
            command("guest")
            if b"\nguest\n" not in command("whoami"):
                raise RuntimeError("login failed")
            if defer_pair:
                # Keep the original v5 program and dispatch sequence. Only
                # stdout goes to a private file on this boot's guest snapshot.
                live = command("p35pair > p35pair.out")
                saved = command("cat p35pair.out")
                if b"P35 pair probe=" in live or b"P35 pair probe=" not in saved:
                    raise RuntimeError("guest did not capture p35pair stdout")
            elif test == "all":
                command("p35pair")
            if not (defer_pair and test == "pair"):
                command(TESTS[test])
            command("cat /dev/log")
            command("devcmd /dev/g2d stat")
            if b"\nGEMU_END" not in command("echo GEMU_END"):
                raise RuntimeError("guest did not return to shell")
            if wake_probe:
                from wake import capture
                capture(image, run)
        finally:
            if vm.poll() is None:
                vm.terminate()
            try:
                vm.wait(5)
            except subprocess.TimeoutExpired:
                vm.kill()
                vm.wait()
    if vm.returncode:
        raise RuntimeError(f"QEMU exited with {vm.returncode}")
    if (test.startswith("kuda") or test == "all") and mode == "on":
        from kuda import module
        (run / "ops.v3d").write_bytes(module(image / "system/root_aarch64.img"))
    return run


def stop(signum, frame):
    raise SystemExit(128 + signum)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="directory containing kernel/ and system/")
    parser.add_argument("--build", type=Path, default=Path("build-p4-qemu"))
    parser.add_argument("--test", choices=TESTS, default="pair")
    parser.add_argument("--mode", choices=["on", "off", "default"], default="on")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--defer-pair", action="store_true",
                        help="print p35pair stdout from a guest file after exit (all or pair)")
    add_options(parser)
    args = parser.parse_args()
    signal.signal(signal.SIGTERM, stop)
    boot(args.build.resolve(), args.image.resolve(), args.test, args.mode, args.timeout,
         selected(parser, args), defer_pair=args.defer_pair)
