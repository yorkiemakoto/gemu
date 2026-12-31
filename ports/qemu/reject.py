#!/usr/bin/env python3
"""Test the acceptance checks on damaged copies of a real, passing run."""
import argparse
from contextlib import redirect_stdout
import io
from pathlib import Path
import re
import sys
import tempfile

from verify import check, verify
from timing import add_options, selected


def main():
    if not __debug__:
        sys.exit("run without Python -O")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--test", choices=("pair", "kuda"), default="pair")
    parser.add_argument("--gemu", type=Path, default=Path("build-p4-qemu/gemu/gemu"))
    add_options(parser)
    args = parser.parse_args()
    timing = selected(parser, args)
    verify(args.run, args.test, args.gemu, timing)
    trace = (args.run / "trace.log").read_text()
    serial = (args.run / "serial.log").read_text()
    with tempfile.TemporaryDirectory(dir=args.run.parent) as scratch:
        work = Path(scratch)
        if args.test == "kuda":
            (work / "ops.v3d").write_bytes((args.run / "ops.v3d").read_bytes())

        def reject(reason, device=trace, guest=serial):
            check(device != trace or guest != serial, f"missing mutation: {reason}")
            (work / "serial.log").write_text(guest)
            (work / "trace.log").write_text(device)
            try:
                with redirect_stdout(io.StringIO()):
                    verify(work, args.test, args.gemu, timing)
            except (ValueError, AssertionError):
                print(f"PASS rejected {reason}")
                return
            raise RuntimeError(f"accepted {reason}")

        reject("old ticket", guest=serial.replace("isr=2 irq=281", "isr=1 irq=281", 1))
        reject("stale sequence", guest=serial.replace("seq=1->2", "seq=1->1", 1))
        reject("missing wake", guest=re.sub(r" waiter=(\d+) wake=\d+", r" waiter=\1 wake=-1", serial, 1))
        reject("missing kernel release", guest=serial.replace("blocked=1 released=1", "blocked=1 released=0", 1))
        reject("ISR without a blocked waiter",
               guest=serial.replace("blocked=1 released=1", "blocked=0 released=0", 1))
        reject("wrong kernel wake PID", guest=re.sub(r"P35 kernel wake=\d+",
                                                     "P35 kernel wake=0", serial, count=1))
        if args.test == "pair":
            reject("torn pair dispatch", guest=serial.replace("pass=0 dispatch=0",
                                                               "pass=0 dispatchP3=0", 1))
            reject("driver message inside readback",
                   guest=serial.replace("words 0 0000 ", "words 0 0000 P35 MMU pt=40000000 "
                                        "ctl=060d0c01 debug=00000660\n", 1))
        reject("CPU fallback", guest=serial + "\ndevice: EwokOS KUDA sim (CPU)\n")
        reject("missing GIC IAR", re.sub(r"gicv3_icc_iar1_read .*value 0x119\n", "", trace, count=1))
        reject("lost DMA store", re.sub(r"gemu_v3d_dma token=2 write=1 .*\n", "", trace, count=1))
        if timing:
            reject("IRQ outside terminal advance",
                   re.sub(r"(gemu_v3d_irq token=1 core=1 level=1 .*\n"
                          r"gicv3_dist_set_irq .*\n)(gemu_v3d_advance token=1 .*\n)",
                          r"\2\1", trace, count=1))
            reject("missing timed completion", re.sub(r"gemu_v3d_timing .*\n", "", trace, count=1))
            reject("missing initial slice", re.sub(r"gemu_v3d_advance .*\n", "", trace, count=1))
            reject("early completion", re.sub(r"(gemu_v3d_timing token=1 cycles=)\d+",
                                               r"\g<1>999999999999999", trace, count=1))
            reject("wrong cycle conversion", trace.replace(" ns=0 elapsed=0 ", " ns=0 elapsed=1 ", 1))
            reject("wrong cache counters", re.sub(r" l1_misses=\d+", " l1_misses=999999", trace, count=1))
        for name, addr in (("latch", "8050"), ("busy", "8900"), ("CURRENT_CFG5", "896c")):
            submit = "gemu_v3d_submit token=2\n"
            read = f"gemu_v3d_mmio write=0 offset=0x{addr} data=0x00000000 status=0\n"
            reject(f"{name} completion check", trace.replace(submit, submit + read, 1))
        if args.test == "kuda":
            reject("mixed serial", guest=serial.replace("op=vec_add", "op=vecP35 pin\n_add", 1))
            reject("incorrect result code", guest=serial.replace("line=0 rc=0", "line=49 rc=719", 1))
            reject("lost data row", guest=re.sub(r"P35 readback 2 0009 .*\n", "", serial, count=1))
            reject("stale guard", guest=re.sub(r"(P35 readback 1 0000 )\w{8}", r"\g<1>00000000", serial, 1))
            reject("wrong readback", guest=re.sub(r"(P35 readback 0 0000 )\w{8}", r"\g<1>00000000", serial, 1))
            reject("incorrect pin size", guest=serial.replace("bytes=4136", "bytes=4140", 1))
            reject("failed unpin", guest=serial.replace("ok=1", "ok=0", 1))


if __name__ == "__main__":
    main()
