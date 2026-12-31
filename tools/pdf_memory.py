"""Check two complete pdf_cycles.exe CSV runs. Use --heap on both for RC acceptance."""
import csv
from pathlib import Path
from statistics import median
import sys


def verify(filename):
    with Path(filename).open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    assert [int(r["iteration"]) for r in rows] == list(range(1, 2001))
    assert {int(r["pages"]) for r in rows} == {6}
    handles = {int(r["handles"]) for r in rows}
    assert len(handles) == 1, handles
    values = [int(r["private_bytes"]) / 1048576 for r in rows]
    delta = median(values[-100:]) - median(values[:100])
    heap = [r for r in rows if r.get("heap_blocks")]
    print(filename, len(rows), "private delta MiB", delta, "handles", handles)
    assert delta <= 5, filename
    assert [int(r["iteration"]) for r in heap] == [1, *range(50, 2001, 50)]
    for key in ("heap_blocks", "heap_live"):
        samples = [int(r[key]) for r in heap]
        print(key, samples[0], samples[-1])
        assert samples[-1] <= samples[0], key


if __name__ == "__main__":
    if len(sys.argv) != 3 or Path(sys.argv[1]).samefile(sys.argv[2]):
        raise SystemExit("Pass two separate 2000-cycle --heap CSV files")
    for arg in sys.argv[1:]:
        verify(arg)
