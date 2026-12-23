#!/usr/bin/env python3
"""Markdown table of the median times of a run.sh result directory.

    python3 comparison/table.py build-gcc/results [--relative]

--relative divides every column by luaembed's time (below 1: faster than luaembed).
"""
import json
import pathlib
import sys

COLUMNS = [
    ("bench_luaembed", "LuaEmbed"),
    ("bench_sol2_default", "sol2"),
    ("bench_sol2_safe", "sol2 safe"),
    ("bench_luabridge3_default", "LuaBridge3"),
    ("bench_luabridge3_strict", "LuaBridge3 strict"),
    ("bench_luabridge", "LuaBridge"),
]


def medians(path):
    data = json.loads(path.read_text())
    result = {}
    for b in data["benchmarks"]:
        if b.get("error_occurred"):
            result[b["run_name"]] = None
        elif b.get("aggregate_name") == "median":
            result[b["run_name"]] = b["real_time"]
    return result


def main():
    directory = pathlib.Path(sys.argv[1])
    relative = "--relative" in sys.argv
    runs = {key: medians(directory / f"{key}.json") for key, _ in COLUMNS}
    names = list(runs["bench_luaembed"].keys())
    print("| scenario | " + " | ".join(label for _, label in COLUMNS) + " |")
    print("|---|" + "---:|" * len(COLUMNS))
    for name in names:
        base = runs["bench_luaembed"].get(name)
        cells = []
        for key, _ in COLUMNS:
            value = runs[key].get(name)
            if value is None:
                cells.append("–")
            elif relative and base:
                cells.append(f"{value / base:.2f}")
            else:
                cells.append(f"{value:.0f}")
        print(f"| {name.removesuffix('_measure')} | " + " | ".join(cells) + " |")


if __name__ == "__main__":
    main()
