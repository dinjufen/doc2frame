"""Check the frozen 65-case playback matrix after handling filename-only media.
Pass directories containing the previous and current per-case JSON files.
This does not modify the historical data or tolerance for elapsed time.
"""
import json
from pathlib import Path
import sys


def load(path):
    return {f.stem: json.loads(f.read_text(encoding="utf-8")) for f in path.glob("*.json")}


old, new = (load(Path(p)) for p in sys.argv[1:3])
assert old.keys() == new.keys() and len(old) == 65
fixed = {"bnc591147_1", "bnc591147_2"}
assert fixed <= old.keys()
for name, record in new.items():
    previous = old[name]["steps"]
    current = record["steps"]
    assert "error" not in record and len(previous) == len(current) > 0, name
    for a, b in zip(previous, current):
        assert a.keys() == b.keys(), name
        expected = a.copy()
        if name in fixed:
            assert len(current) == 1 and a["op"] == 0 and a["rc"] == -4 and a["phase"] == 5
            assert b["samples"] == 0 and b["audible"] == 0 and b["total"] == 1
            expected.update(rc=0, step=1, media=0, starts=1, frames=3, lastV=1, phase=1)
        for key, value in expected.items():
            if key == "elapsed":
                assert abs(value - b[key]) < 30000, (name, value, b[key])
            else:
                assert value == b[key], (name, key, value, b[key])
print("63 unchanged cases and 2 verified recoveries. No unexpected change.")
