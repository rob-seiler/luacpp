#!/bin/sh
# Runs every comparison binary of a build directory, pinned to one core,
# and writes Google Benchmark JSON next to it.
#   comparison/run.sh build-gcc [core]
set -eu
build=$1
core=${2:-3}
out="$build/results"
mkdir -p "$out"
for b in bench_luaembed bench_sol2_default bench_sol2_safe bench_luabridge3_default bench_luabridge3_strict bench_luabridge; do
	echo "== $b"
	taskset -c "$core" "$build/$b" \
		--benchmark_min_time=0.1s --benchmark_repetitions=5 --benchmark_report_aggregates_only=true \
		--benchmark_out="$out/$b.json" --benchmark_out_format=json >/dev/null
done
