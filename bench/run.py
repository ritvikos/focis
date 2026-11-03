#!/usr/bin/env python3
"""Run both native benchmarks in fresh, CPU-pinned processes."""
import argparse
import csv
import io
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tempfile


def perf_find(perf, taskset, cpu, binary, n, key_bytes, payload, workload, target):
    with tempfile.TemporaryDirectory(prefix="focis-perf-") as directory:
        control, ack = (str(Path(directory) / name) for name in ("control", "ack"))
        os.mkfifo(control)
        os.mkfifo(ack)
        # Keep both ends open while perf and its child rendezvous.
        fds = [os.open(path, os.O_RDWR) for path in (control, ack)]
        try:
            env = dict(os.environ, TREE_PERF_CONTROL=control, TREE_PERF_ACK=ack)
            command = [perf, "stat", "-D", "-1", "--control",
                       f"fifo:{control},{ack}", "-e", "cache-misses,branch-misses",
                       "-x", ",", "-o", str(target), "--",
                       taskset, "-c", str(cpu), str(binary), str(n),
                       str(key_bytes), str(payload), "0", workload]
            result = subprocess.run(command, env=env, capture_output=True,
                                    text=True, timeout=180)
            if result.returncode:
                raise RuntimeError(f"perf failed: {result.stderr}")
        finally:
            for fd in fds:
                os.close(fd)

FIELDS = """impl n key_bytes payload workload operations elapsed_ns p50_ns p99_ns
p999_ns max_ns node_bytes total dead height height_bound average_live_depth
tombstone_share entry_request_bytes entry_usable_bytes rss_bytes peak_rss_bytes
arena_bytes mallinfo_allocated_bytes mallinfo_mapped_bytes rebuilds nodes_rebuilt
rebuild_ns rotations recolours inserts_rotated max_path path_reserved_bytes
path_used_bytes rebuild_histogram""".split()


def summarize(impl, n, key_bytes, payload, workload, runs, latency):
    ns = [float(r["elapsed_ns"]) / max(1, int(r["operations"])) for r in runs]
    mean = statistics.mean(ns)
    rates = [1e9 / value if value else 0 for value in ns]
    row = {
        "impl": impl, "n": n, "key_bytes": key_bytes, "payload": payload,
        "workload": workload, "runs": len(runs),
        "ns_per_op_mean": mean, "ns_per_op_median": statistics.median(ns),
        "ns_per_op_stddev": statistics.stdev(ns),
        "ops_per_sec": 1e9 / mean if mean else 0,
        "ops_per_sec_mean": statistics.mean(rates),
        "ops_per_sec_median": statistics.median(rates),
        "ops_per_sec_stddev": statistics.stdev(rates),
        "latency_unit": "whole_drain_call" if workload == "drain" else "operation",
    }
    for field in FIELDS[7:]:
        if field == "rebuild_histogram":
            row[field] = runs[-1][field]
        elif field == "max_ns":
            row[field] = latency[field]
        else:
            row[field] = statistics.mean(float(r[field]) for r in runs)
    physical = float(row["total"]) or n
    row["entry_usable_bytes_per_node"] = float(row["entry_usable_bytes"]) / physical
    return row


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--scapegoat", required=True, type=Path)
    p.add_argument("--rb", required=True, type=Path)
    p.add_argument("--output", type=Path, default=Path("bench/results.csv"))
    p.add_argument("--n", type=int, default=1_000_000)
    p.add_argument("--runs", type=int, default=6,
                   help="total throughput runs; first discarded, minimum 6")
    p.add_argument("--cpu", type=int)
    args = p.parse_args()
    if args.runs < 6:
        p.error("at least 6 runs required (first discarded)")
    allowed = sorted(os.sched_getaffinity(0))
    cpu = allowed[0] if args.cpu is None else args.cpu
    if cpu not in allowed:
        p.error(f"CPU {cpu} not in allowed affinity {allowed}")
    taskset = shutil.which("taskset")
    if not taskset:
        p.error("taskset is required for CPU-pinned measurements")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    metadata = {
        "cpu": cpu, "allowed_cpus": allowed, "platform": list(os.uname()),
        "n": args.n, "runs_including_warmup": args.runs,
        "clock": "CLOCK_MONOTONIC", "latency_sample_stride": 64,
        "latency_max": "separate fresh-process pass, every operation timed",
        "compiler_flags": "-O2 -DNDEBUG -DTREE_STATS",
    }
    governor = Path(f"/sys/devices/system/cpu/cpu{cpu}/cpufreq/scaling_governor")
    metadata["governor"] = governor.read_text().strip() if governor.exists() else "unavailable"
    perf = shutil.which("perf")
    if perf:
        probe = subprocess.run([perf, "stat", "-e", "cache-misses,branch-misses",
                                "true"], capture_output=True, text=True)
        metadata["perf_probe"] = probe.stderr
        metadata["perf_available"] = probe.returncode == 0
    else:
        metadata["perf_available"] = False
        metadata["perf_probe"] = "perf not installed"
    print(f"CPU {cpu}; governor={metadata['governor']}; "
          f"perf events={'available' if metadata['perf_available'] else 'unavailable'}",
          flush=True)
    rows = []
    stack_frames = {}
    for impl in ("scapegoat", "rb"):
        binary = getattr(args, impl).resolve()
        stack_frames[impl] = {
            str(path.name): path.read_text()
            for path in binary.parent.glob(binary.name + ".p/*.su")
        }
    metadata["compiler_stack_usage"] = stack_frames
    args.output.with_suffix(".environment.json").write_text(json.dumps(metadata, indent=2))
    raw_path = args.output.with_suffix(".raw.csv")
    with raw_path.open("w", newline="") as raw_file:
        writer = csv.DictWriter(raw_file, FIELDS + ["run", "latency_pass"])
        writer.writeheader()
        for key_bytes in (8, 30):
            for payload in (0, 64):
                by_impl = {}
                for impl in ("scapegoat", "rb"):
                    binary = getattr(args, impl).resolve()
                    grouped = {}
                    latency = {}
                    for run in range(args.runs + 1):
                        latency_pass = run == args.runs
                        command = [taskset, "-c", str(cpu), str(binary),
                                   str(args.n), str(key_bytes), str(payload),
                                   str(int(latency_pass))]
                        print(f"{impl}: key={key_bytes} payload={payload} "
                              f"pass={run + 1}/{args.runs + 1}", flush=True)
                        result = subprocess.run(command, capture_output=True, text=True)
                        if result.returncode:
                            sys.stderr.write(result.stderr)
                            raise SystemExit(f"benchmark exited {result.returncode}")
                        for row in csv.DictReader(io.StringIO(result.stdout),
                                                  fieldnames=FIELDS):
                            if None in row or any(v is None for v in row.values()):
                                raise SystemExit(f"malformed benchmark CSV: {row}")
                            writer.writerow(dict(row, run=run,
                                                 latency_pass=int(latency_pass)))
                            raw_file.flush()
                            if latency_pass:
                                latency[row["workload"]] = row
                            elif run:
                                grouped.setdefault(row["workload"], []).append(row)
                    by_impl[impl] = {}
                    if metadata["perf_available"]:
                        for workload in ("find_hits", "find_misses"):
                            target = args.output.with_name(
                                f"{args.output.stem}.perf-{impl}-{key_bytes}-{payload}-{workload}.csv")
                            perf_find(perf, taskset, cpu, binary, args.n, key_bytes,
                                      payload, workload, target)
                    for workload, runs in grouped.items():
                        row = summarize(impl, args.n, key_bytes, payload,
                                        workload, runs, latency[workload])
                        rows.append(row)
                        by_impl[impl][workload] = row
                print(f"\nN={args.n:,}; key={key_bytes}; payload={payload}")
                print(f"{'workload':26} {'SG ns/op':>12} {'RB ns/op':>12} {'SG/RB':>8}")
                for work, sg in by_impl["scapegoat"].items():
                    rb = by_impl["rb"][work]
                    a, b = sg["ns_per_op_mean"], rb["ns_per_op_mean"]
                    print(f"{work:26} {a:12.2f} {b:12.2f} {a/b if b else 0:8.2f}")
                print(flush=True)
                # Persist completed variants even if a later run is interrupted.
                with args.output.open("w", newline="") as f:
                    summary = csv.DictWriter(f, list(rows[0]))
                    summary.writeheader()
                    summary.writerows(rows)
    args.output.with_suffix(".environment.json").write_text(json.dumps(metadata, indent=2))
    print(f"Wrote {args.output} and {raw_path}")


if __name__ == "__main__":
    main()
