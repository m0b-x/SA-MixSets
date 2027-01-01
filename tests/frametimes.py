# Summarizes the "measure" lines of one or more result.txt: python frametimes.py FILE... [--all]
# The same name can be there several times: it shows the median of them, and how far apart they are
import re
import statistics
import sys

BUSY = 2.5  # Cores that other programs used in that time, then the measurement doesn't count

runs = {}
for path in sys.argv[1:]:
    if path.startswith("--"):
        continue
    for line in open(path, encoding="utf-8", errors="replace"):
        if not line.startswith("measure "):
            continue
        values = dict(re.findall(r"(\w+)=(\S+)", line))
        runs.setdefault(values.pop("name"), []).append({key: float(value) for key, value in values.items()})

columns = ["median", "p99", "cpu", "wait", "gpu"] + (["process", "scan", "prerender", "scene", "nonroads", "fading", "grass"] if "--all" in sys.argv else []) + ["objects"]
print(f"{'':22}{'FPS':>6}" + "".join(f"{column:>10}" for column in columns) + "   runs")
for name, measurements in runs.items():
    quiet = [m for m in measurements if m["others"] <= BUSY]
    skipped = f", {len(measurements) - len(quiet)} skipped, the PC was busy" if len(quiet) < len(measurements) else ""
    if not quiet:
        print(f"{name:22} only measured while the PC was busy")
        continue
    middle = {column: statistics.median(m[column] for m in quiet) for column in columns}
    times = [m["median"] for m in quiet]
    print(f"{name:22}{1000 / middle['median']:6.0f}" + "".join(f"{middle[column]:10.0f}" if column == "objects" else f"{middle[column]:10.2f}" for column in columns)
          + f"   {len(quiet)} ({min(times):.2f}-{max(times):.2f}){skipped}")
