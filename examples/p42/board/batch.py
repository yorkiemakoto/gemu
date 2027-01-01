"""Emit serial EwokOS shell scripts and SFTP batches. Never connect or authenticate."""
import json
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent


def emit(dest, remote):
    if not re.fullmatch(r"/tmp/p42_[0-9a-f]{10}", remote):
        raise ValueError("not a fresh P4.2 path")
    runs = json.loads((HERE/"design.json").read_text())["sequence"]
    files = {"run": "final", "../AT1/run": "trial1", "../BT1/run": "trial2",
             "../AV1/run": "validator", "p41.v3d": "p41.v3d", "payload": "payload"}
    scripts = {"trial": ["AT1"], "trial2": ["BT1"], "ct": ["CT1"], "av": ["AV1"],
               "series": runs}
    binaries = {"AT1": "trial1", "BT1": "trial2", "AV1": "validator"}
    for name, keys in scripts.items():
        script = ["cd "+remote]
        fetch = ["cd "+remote]
        for key in keys:
            program = remote+"/"+binaries.get(key, "final")
            script.extend(["echo BEGIN_"+key, "devcmd /dev/cpu info", "devcmd /dev/g2d stat",
                           program+" "+key, "devcmd /dev/g2d stat", "devcmd /dev/cpu info",
                           "md5sum "+key, "echo END_"+key])
            fetch.append("get "+key)
        (dest / name).write_text("\n".join(script)+"\n")
        (dest / ("get-"+name)).write_text("\n".join(fetch)+"\n")
        files[name] = name+".sh"
    upload = ["mkdir "+remote, "cd "+remote]
    for local, name in files.items():
        upload.extend(["put "+local+" "+name, "get "+name+" "+name+".back"])
    (dest / "put-files").write_text("\n".join(upload)+"\n")
    names = list(files.values()) + [k for keys in scripts.values() for k in keys]
    (dest/"remove").write_text("".join("rm "+remote+"/"+s+"\n" for s in names)
                               +"rmdir "+remote+"\n")


if __name__ == "__main__":
    emit(Path(sys.argv[1]), sys.argv[2])
