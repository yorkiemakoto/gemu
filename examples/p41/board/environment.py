"""Keep only public timing fields from the CPU daemon, omitting device IDs."""
import json
import sys

text = sys.stdin.read()
try:
    info = json.loads(text[text.index("{"):text.rindex("}")+1])
except ValueError:
    print("{}")
else:
    keys = ("current_hz", "measured_hz", "measured_available", "max_hz")
    clocks = {c["name"]: {k: c[k] for k in keys if k in c}
              for c in info["clocks"] if c["name"] in ("arm", "core", "v3d")}
    print(json.dumps(dict(temperature_mc=info["temperature"].get("current_millic"),
                          throttled_flags=info["throttled"].get("flags"),
                          clocks=clocks), sort_keys=True))
