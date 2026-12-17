#!/usr/bin/env python3
"""A/B comparison of the bench/ programs across build configurations.

Runs every benchmark of every configuration in turn, for several rounds, so
all configurations see the same machine state; keeps the best (lowest) value
per case and prints Markdown tables with the change against the first
configuration. Used by run_linux.sh and .github/workflows/benchmark.yml.

    bench_compare.py --rounds 5 --bench hostcall dispatch \
        --config gcc=build-gcc --config gcc-lto=build-gcc-lto
"""

import argparse
import glob
import os
import re
import subprocess
import sys

# "label   12.3 ns/op" (hostcall, dispatch) or "label   45.67 ms  (8.9 ns/op)" (script)
SINGLE = re.compile(r"^(?P<label>.*?\S)\s{2,}(?P<value>[\d.]+) (?P<unit>ns/op|ms)\b")
# "label   578.4   162.9   -72%" (alloc: default and pool allocator)
PAIR = re.compile(r"^(?P<label>.*?\S)\s{2,}(?P<a>[\d.]+)\s+(?P<b>[\d.]+)\s+[+-]?\d+%$")


def find_exe(build_dir, bench):
    name = "luacpp_bench_" + bench
    for pattern in (name, name + ".exe"):
        hits = glob.glob(os.path.join(build_dir, "**", pattern), recursive=True)
        if hits:
            return hits[0]
    return None


def parse(output):
    """Yields (case, unit, value) for each result line."""
    for line in output.splitlines():
        line = line.rstrip()
        pair = PAIR.match(line)
        if pair:
            yield pair["label"] + " [default]", "ms", float(pair["a"])
            yield pair["label"] + " [pool]", "ms", float(pair["b"])
            continue
        single = SINGLE.match(line)
        if single:
            yield single["label"], single["unit"], float(single["value"])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--bench", nargs="+", required=True)
    parser.add_argument("--config", action="append", required=True,
                        help="name=build-dir; the first one is the baseline")
    args = parser.parse_args()

    configs = []
    for spec in args.config:
        name, _, build_dir = spec.partition("=")
        configs.append((name, build_dir))

    # best[bench][case][config] = value; order keeps the first-seen case order
    best, units, order = {}, {}, {}
    for round_no in range(1, args.rounds + 1):
        print(f"round {round_no}/{args.rounds}", file=sys.stderr)
        for bench in args.bench:
            for name, build_dir in configs:
                exe = find_exe(build_dir, bench)
                if exe is None:
                    continue
                result = subprocess.run([exe], capture_output=True, text=True, check=False)
                if result.returncode != 0:
                    print(f"{name}/{bench} exited with {result.returncode}", file=sys.stderr)
                    continue
                for case, unit, value in parse(result.stdout):
                    cases = best.setdefault(bench, {})
                    order.setdefault(bench, [])
                    if case not in cases:
                        cases[case] = {}
                        order[bench].append(case)
                    units[(bench, case)] = unit
                    old = cases[case].get(name)
                    cases[case][name] = value if old is None else min(old, value)

    names = [name for name, _ in configs]
    baseline = names[0]
    print(f"Best of {args.rounds} rounds per case; lower is better; "
          f"change against `{baseline}`.\n")
    for bench in args.bench:
        if bench not in best:
            continue
        print(f"### {bench}\n")
        print("| case | unit | " + " | ".join(names) + " |")
        print("|---|---|" + "---:|" * len(names))
        for case in order[bench]:
            values = best[bench][case]
            base = values.get(baseline)
            cells = []
            for name in names:
                value = values.get(name)
                if value is None:
                    cells.append("n/a")
                elif name == baseline or not base:
                    cells.append(f"{value:g}")
                else:
                    cells.append(f"{value:g} ({(value - base) / base * 100:+.0f} %)")
            print(f"| {case} | {units[(bench, case)]} | " + " | ".join(cells) + " |")
        print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
