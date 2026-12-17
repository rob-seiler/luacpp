# luacpp benchmark tools

Orphan branch: tools only, no luacpp sources. The benchmark programs live in
luacpp itself under `bench/`, so they change with the code.

## Setup

```sh
cd luacpp
git worktree add ../luacpp-bench bench-tools
```

## Linux (local)

```sh
../luacpp-bench/run_linux.sh .           # gcc, gcc+LTO, clang, clang+LTO
../luacpp-bench/run_linux.sh . master    # master against the working tree
```

- Needs gcc, clang, cmake and python3.
- `ROUNDS`, `BENCHES`, `BUILD_ROOT`, `CC`/`CXX`/`LTO` (ref mode) and `JOBS`
  are set through the environment, see the head of `run_linux.sh`.
- Build trees go to `build/` next to the script and are reused.
- For steady numbers set the CPU governor to `performance`
  (`sudo cpupower frequency-set -g performance`) and keep the machine idle.
- Profiling: `perf record -g build/gcc/luacpp_bench_hostcall`, then `perf report`.

## Windows (GitHub Actions)

`.github/workflows/benchmark.yml` builds MSVC, MSVC+LTO and clang-cl on one
runner. It runs on every push to this branch (measuring luacpp `master`) and
can be started manually with a ref. Results: the run's summary and the
`benchmarks-windows` artifact. Hosted runners vary between runs: compare
only within one run, and trust differences above ~5-10 %.

## bench_compare.py

Runs the benchmarks of several build trees in turn for several rounds,
keeps the best value per case and prints Markdown tables with the change
against the first configuration.
