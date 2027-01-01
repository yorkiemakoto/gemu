"""Discard private CPU fields before saving board output."""
import json
import re
import subprocess
import sys
from pathlib import Path

CPU = Path(__file__).resolve().parents[2] / "p41/board/environment.py"


def emit(lines):
    while "{" in lines:
        start = lines.index("{")
        try:
            _, n = json.JSONDecoder().raw_decode(lines[start:])
        except ValueError:
            break
        result = subprocess.check_output([sys.executable, "-B", str(CPU)],
                                         input=lines[start:start+n], text=True)
        emit(lines[:start])
        print("cpu "+result.strip(), flush=True)
        lines = lines[start+n:]
    for line in lines.splitlines():
        if line.startswith(("BEGIN_", "END_")):
            print(line.split("_")[0]+"_"+line.split("_")[1][:3], flush=True)
        elif re.match(r"^(events |cl_|v3d dispatch |run=|upload |capture=|timer |tick |"
                    r"clock=|PASS |FAIL |[0-9a-f]{32}  [A-C][STICV][01]$)", line):
            print(line, flush=True)


if __name__ == "__main__":
    buffer = ""
    for line in sys.stdin:
        buffer += line
        if line.startswith("END_"):
            emit(buffer)
            buffer = ""
    emit(buffer)
