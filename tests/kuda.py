"""Prepare a private SHM-format test module from in-tree QPU samples."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "examples/p24"))
from prepare import SAMPLES, KERNELS, checked, convert, entries, prepare, repackage
from verify import host, inputs, verify

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    client = Path(sys.argv[1])
    if len(sys.argv) == 2:
        samples = {name: (record, blob) for name, record, blob
                   in entries(checked(SAMPLES, KERNELS), 584)}
        record, _ = samples["pair_add"]
        convert(SAMPLES, root / "sample.v3d", ["pair_add"])
        (root / "changed.v3d").write_bytes(repackage([(record, samples["pair_mul"][1])]))
        result = subprocess.run([client, "sample.v3d"], cwd=root, stderr=subprocess.PIPE,
                                env=dict(os.environ, KUDA_DEVICE="gemu", KUDA_V3D_POOL="0"))
        sys.stderr.buffer.write(result.stderr)
        result.check_returncode()
        if b"pc=" not in result.stderr or b"lane=2" not in result.stderr:
            raise ValueError("missing GEMU fault diagnostic")
    else:
        data = root / "case"
        prepare(data, *map(Path, sys.argv[2:]))
        run = host(data, client.parent)
        expected = inputs(data)
        verify(run, "GEMU", *expected)
        # A single changed guard in the last readback must fail comparison.
        output = run / "output.bin"
        corrupted = bytearray(output.read_bytes())
        corrupted[-1] ^= 1
        output.write_bytes(corrupted)
        try:
            verify(run, "GEMU", *expected)
        except ValueError as error:
            if "BO=3 word=2111" not in str(error):
                raise
        else:
            raise ValueError("missed damaged guard")
