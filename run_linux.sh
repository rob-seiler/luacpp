#!/usr/bin/env bash
# Builds a luacpp checkout in several configurations and compares its bench/
# programs (bench_compare.py). Two modes:
#
#   run_linux.sh <luacpp-dir>          gcc, gcc+LTO, clang, clang+LTO
#   run_linux.sh <luacpp-dir> <ref>    <ref> (e.g. master) against the
#                                      working tree, same compiler
#
# Environment:
#   ROUNDS=5                 rounds per benchmark (best value counts)
#   BENCHES="hostcall dispatch script alloc"
#   BUILD_ROOT=<dir>         build trees (default: build/ next to this script); reused,
#                            so a second run only rebuilds what changed
#   CC=gcc CXX=g++ LTO=OFF   compiler and LTO for the <ref> mode
#   JOBS=$(nproc)
#
# Results go to stdout and to $BUILD_ROOT/results.md.
set -euo pipefail

tools=$(cd "$(dirname "$0")" && pwd)
src=$(cd "${1:?usage: run_linux.sh <luacpp-dir> [<ref>]}" && pwd)
ref=${2:-}
rounds=${ROUNDS:-5}
benches=${BENCHES:-hostcall dispatch script alloc}
root=$(mkdir -p "${BUILD_ROOT:-$tools/build}" && cd "${BUILD_ROOT:-$tools/build}" && pwd)
jobs=${JOBS:-$(nproc)}

governor=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
if [[ -r $governor && $(cat "$governor") != performance ]]; then
	echo "note: CPU governor is '$(cat "$governor")'; for steadier numbers:" >&2
	echo "      sudo cpupower frequency-set -g performance" >&2
fi

# build <name> <source-dir> <cc> <cxx> <lto>
build() {
	local dir=$root/$1
	echo "== building $1" >&2
	cmake -S "$2" -B "$dir" -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_C_COMPILER="$3" -DCMAKE_CXX_COMPILER="$4" -DLUACPP_ENABLE_LTO="$5" \
		-DLUACPP_BUILD_BENCHMARKS=ON -DLUACPP_BUILD_TESTS=OFF \
		-DBUILD_EXAMPLES=OFF -DLUACPP_INSTALL=OFF >"$dir.cfg.log" 2>&1 \
		|| { echo "configure failed, see $dir.cfg.log" >&2; return 1; }
	local bench
	for bench in $benches; do
		# an older <ref> may lack a benchmark; compare it without that one
		cmake --build "$dir" -j "$jobs" --target "luacpp_bench_$bench" >>"$dir.build.log" 2>&1 \
			|| echo "note: $1 has no luacpp_bench_$bench (see $dir.build.log)" >&2
	done
}

configs=()
if [[ -z $ref ]]; then
	build gcc "$src" gcc g++ OFF
	build gcc-lto "$src" gcc g++ ON
	build clang "$src" clang clang++ OFF
	build clang-lto "$src" clang clang++ ON
	configs=(--config "gcc=$root/gcc" --config "gcc-lto=$root/gcc-lto"
	         --config "clang=$root/clang" --config "clang-lto=$root/clang-lto")
else
	tag=$(echo "$ref" | tr -c 'A-Za-z0-9._-\n' '_')
	base=$root/src-$tag
	git -C "$src" worktree remove --force "$base" 2>/dev/null || rm -rf "$base"
	git -C "$src" worktree add --detach "$base" "$ref" >/dev/null
	trap 'git -C "$src" worktree remove --force "$base"' EXIT
	cc=${CC:-gcc} cxx=${CXX:-g++} lto=${LTO:-OFF}
	build "ref-$tag-$cc" "$base" "$cc" "$cxx" "$lto"
	build "head-$cc" "$src" "$cc" "$cxx" "$lto"
	configs=(--config "$ref=$root/ref-$tag-$cc" --config "working tree=$root/head-$cc")
fi

# shellcheck disable=SC2086 # benches is a word list
python3 "$tools/bench_compare.py" --rounds "$rounds" --bench $benches "${configs[@]}" \
	| tee "$root/results.md"
