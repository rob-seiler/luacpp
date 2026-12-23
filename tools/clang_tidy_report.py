#!/usr/bin/env python3
"""Turns clang-tidy output into a Markdown report and gates CI on it.

    clang_tidy_report.py <clang-tidy log> <baseline file> <report.md>
                         [--root DIR] [--only PATH_PREFIX ...]

Every finding goes into the report. The run fails if a finding comes from a
check that is not listed in the baseline file (one check name per line, '#'
comments): checks with no findings today stay at zero. Baseline checks that
no longer have findings are listed so they can be removed from the baseline.
"""
import argparse
import collections
import os
import re
import sys

RUNNING = re.compile(r"^Running clang-tidy for (\d+) files")
PROGRESS = re.compile(r"^\[\s*\d+/\s*\d+\]")
CRASH = re.compile(r"^(Stack dump:|PLEASE submit a bug report)")
FINDING = re.compile(r"^(?P<file>.+?):(?P<line>\d+):(?P<col>\d+): (?P<kind>warning|error|fatal error): "
                     r"(?P<msg>.*?)(?: \[(?P<checks>[\w.,-]+)\])?$")


def read_baseline(path):
    checks = set()
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if line:
                checks.add(line)
    return checks


def relative(path, root):
    path = os.path.normpath(path)
    try:
        rel = os.path.relpath(path, root)
    except ValueError:  # other drive on Windows
        return path.replace(os.sep, "/")
    return path.replace(os.sep, "/") if rel.startswith("..") else rel.replace(os.sep, "/")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("log")
    parser.add_argument("baseline")
    parser.add_argument("report")
    parser.add_argument("--root", default=os.getcwd())
    parser.add_argument("--only", action="append", default=[],
                        help="count only findings in files under this prefix (repeatable)")
    args = parser.parse_args()

    baseline = read_baseline(args.baseline)
    findings = {}  # (file, line, col, check) -> message; headers repeat per TU
    expected, processed, crashed = None, 0, False
    with open(args.log, encoding="utf-8", errors="replace") as f:
        for raw in f:
            m = RUNNING.match(raw)
            if m:
                expected = int(m[1])
            elif PROGRESS.match(raw):
                processed += 1
            elif CRASH.match(raw):
                crashed = True
            m = FINDING.match(raw.rstrip())
            if not m:
                continue
            if m["checks"] is None and m["kind"] == "warning":
                continue  # a note-like warning without a check name
            # Compiler errors (missing include, ...) count as findings too.
            file = relative(m["file"], args.root)
            if args.only and not file.startswith(tuple(args.only)):
                continue
            for check in (m["checks"] or "clang-diagnostic-error").split(","):
                key = (file, int(m["line"]), int(m["col"]), check)
                findings[key] = m["msg"]

    per_check = collections.Counter(key[3] for key in findings)
    new = sorted(key for key in findings if key[3] not in baseline)
    fixed = sorted(baseline - set(per_check))

    # run-clang-tidy exits non-zero on any finding, so CI ignores its status:
    # a run that analyzed nothing, stopped early or crashed fails here.
    incomplete = None
    if not expected:
        incomplete = "the log does not show clang-tidy analyzing any file"
    elif processed != expected:
        incomplete = f"clang-tidy processed {processed} of {expected} files"
    elif crashed:
        incomplete = "clang-tidy crashed (stack dump in the log)"

    out = ["# clang-tidy report", ""]
    if incomplete:
        out += [f"**Run incomplete:** {incomplete}. See clang-tidy.log.", ""]
    out.append(f"{len(findings)} findings in {len(per_check)} checks; "
               f"{len(new)} outside the baseline.")
    out.append("")
    if new:
        out += ["## New findings (fail the build)", "",
                "Fix them, or add the check to `tools/clang-tidy-baseline.txt`.", ""]
        out += [f"- `{f}:{l}:{c}` **{chk}**: {findings[(f, l, c, chk)]}" for f, l, c, chk in new]
        out.append("")
    if fixed:
        out += ["## Baseline checks without findings", "",
                "These can be removed from the baseline (they would then fail on new findings):", ""]
        out += [f"- `{chk}`" for chk in fixed]
        out.append("")
    if per_check:
        out += ["## Findings per check", "", "| Check | Findings | Baseline |", "|---|---:|:---:|"]
        for check, count in sorted(per_check.items(), key=lambda kv: (-kv[1], kv[0])):
            out.append(f"| `{check}` | {count} | {'yes' if check in baseline else '**no**'} |")
        out.append("")
        out += ["## All findings", "", "<details><summary>expand</summary>", ""]
        for (f, l, c, chk), msg in sorted(findings.items()):
            out.append(f"- `{f}:{l}:{c}` {chk}: {msg}")
        out += ["", "</details>", ""]

    with open(args.report, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out))
    print(f"{len(findings)} findings, {len(new)} outside the baseline -> {args.report}")
    if incomplete:
        print(f"error: {incomplete}", file=sys.stderr)
    return 1 if new or incomplete else 0


if __name__ == "__main__":
    sys.exit(main())
