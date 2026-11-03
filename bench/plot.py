#!/usr/bin/env python3
"""Plot benchmark summary CSV without pandas."""
import argparse
import csv
from pathlib import Path
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("csv", type=Path, nargs="?", default=Path("bench/results.csv"))
args = p.parse_args()
with args.csv.open() as f:
    rows = list(csv.DictReader(f))
out = args.csv.parent / "plots"
out.mkdir(exist_ok=True)
for key in ("8", "30"):
    for payload in ("0", "64"):
        subset = [r for r in rows if r["key_bytes"] == key and r["payload"] == payload]
        for metric, title in (
            ("ns_per_op_mean", "Time (ns/operation; drain per entry)"),
            ("rss_bytes", "RSS (bytes; includes keys, buffers and allocator retention)"),
            ("height", "Height (edges)"),
            ("p50_ns", "Sampled p50 latency (ns; drain is whole call)"),
            ("p99_ns", "Sampled p99 latency (ns; drain is whole call)"),
            ("p999_ns", "Sampled p99.9 latency (ns; drain is whole call)"),
            ("max_ns", "Separate-pass maximum latency (ns; drain is whole call)"),
        ):
            sg = [r for r in subset if r["impl"] == "scapegoat"]
            rb = [r for r in subset if r["impl"] == "rb"]
            if not sg or not rb:
                continue
            names = [r["workload"] for r in sg]
            fig, ax = plt.subplots(figsize=(13, 6))
            for shift, label, values in ((-.2, "scapegoat", sg), (.2, "RB", rb)):
                ax.bar([i + shift for i in range(len(names))],
                       [float(r[metric]) for r in values], width=.4, label=label)
            ax.set_xticks(range(len(names)), names, rotation=55, ha="right")
            ax.set_ylabel(title)
            ax.set_title(f"N={sg[0]['n']}, key={key} bytes, payload={payload} bytes")
            ax.legend()
            fig.tight_layout()
            fig.savefig(out / f"{metric}-key{key}-payload{payload}.png")
            plt.close(fig)
print(out)
