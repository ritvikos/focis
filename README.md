# focis

Filesystem walking, hashing and an in-memory file index backed by a generic
ordered tree.

## Dependencies

Linux, a C11 compiler, Meson, Ninja, zlib and OpenSSL. Tests require Criterion;
benchmarks require Python 3 and `taskset`.

Ubuntu/Debian:

```sh
sudo apt-get install build-essential meson ninja-build pkg-config cmake \
  zlib1g-dev libssl-dev libcriterion-dev python3 python3-venv util-linux
```

Run the following commands from the repository root.

## Build and test

Scapegoat (default):

```sh
meson setup build-scapegoat -Dtests=true -Dtree_impl=scapegoat
meson compile -C build-scapegoat
meson test -C build-scapegoat --print-errorlogs
```

Red-black:

```sh
meson setup build-rb -Dtests=true -Dtree_impl=rb
meson compile -C build-rb
meson test -C build-rb --print-errorlogs
```

Setup is required only once. To change options in an existing Meson build:

```sh
meson setup --reconfigure build-rb -Dtests=true -Dtree_impl=rb
```

Both trees are single-threaded and use tombstone deletion, without compaction.
Nodes contain two links (16 bytes on 64-bit systems). Entries must be
8-byte aligned for scapegoat or **16-byte aligned for red-black**, which stores
colour in link bit 3. Use `tree_ptr_strip()` before dereferencing tagged links.
All consumers must use the same `TREE_RB` setting; Meson propagates it.

## Sanitizer tests

```sh
meson setup build-scapegoat-asan -Dtests=true -Dtree_impl=scapegoat \
  -Db_sanitize=address,undefined -Db_lundef=false
meson test -C build-scapegoat-asan --print-errorlogs

meson setup build-rb-asan -Dtests=true -Dtree_impl=rb \
  -Db_sanitize=address,undefined -Db_lundef=false
meson test -C build-rb-asan --print-errorlogs
```

`meson test` builds the test executables automatically.

## Benchmarks

Run both implementations with 1 million entries:

```sh
meson setup build-bench -Dtests=false
meson compile -C build-bench bench
```

The benchmark uses `-O2 -DNDEBUG -DTREE_STATS`, short and path-like keys,
and entries with or without a 64-byte payload. It runs six throughput passes
(first discarded) and a separate latency pass, pinned to one allowed CPU.

For a quick comparison, build the binaries without running the full benchmark:

```sh
meson compile -C build-bench tree-bench-scapegoat tree-bench-rb
python3 bench/run.py \
  --scapegoat build-bench/bench/tree-bench-scapegoat \
  --rb build-bench/bench/tree-bench-rb \
  --n 10000 --runs 6 --output /tmp/tree-smoke.csv
```

Use `--cpu N` to select an allowed CPU (`taskset -pc $$` lists them).
Use a stable CPU governor, preferably `performance`, where available.
The runner records the environment and uses hardware perf counters when
permitted; it does not change system settings.

Results:

- `bench/results.csv`: timing, latency, height, counters and memory summaries.
- `bench/results.raw.csv`: individual passes.
- `bench/results.environment.json`: environment and compiler stack reports.

Latency percentiles sample every 64th operation; maximum latency comes from
the separate fully timed pass. Drain latency is for the whole call.
RSS includes benchmark buffers and allocator retention, not just entries.
Tombstones retain memory until replacement or drain.

## Plots

```sh
python3 -m venv /tmp/focis-bench-venv
/tmp/focis-bench-venv/bin/python -m pip install -r bench/requirements.txt
/tmp/focis-bench-venv/bin/python bench/plot.py bench/results.csv
```

Plots are saved in `plots/` beside the input CSV.
