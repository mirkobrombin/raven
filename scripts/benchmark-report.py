#!/usr/bin/env python3
"""Put the results of scripts/benchmark-suite.py together as tables, and compare them with the nights before.

Machines differ from night to night, so nights are compared by how Raven stands to the other runtimes on the same machine, never by times.

usage: benchmark-report.py RESULTS VERSIONS HISTORY
"""

from datetime import date
import json
from math import exp, log
from pathlib import Path
from statistics import median
import sys

LABELS = {"raven": "Raven", "wine": "Wine", "soda": "Soda"}
TITLES = {"programs": "Programs", "calls": "Windows calls", "graphics": "Graphics", "applications": "Applications and installers"}
NIGHTS, KEPT, WORSE = 5, 400, 1.25


def collect(results):
    """The values of each figure by runtime, how many trials ran, and the reason of the last failure."""
    figures, failures = {}, {}
    for entry in results["trials"]:
        if entry["failure"]:
            count, _ = failures.get((entry["workload"], entry["runtime"]), (0, ""))
            failures[entry["workload"], entry["runtime"]] = count + 1, entry["failure"]
        for name, (value, unit) in entry["figures"].items():
            figure = figures.setdefault(name, {"workload": entry["workload"], "unit": unit, "values": {}})
            figure["values"].setdefault(entry["runtime"], []).append(value)
    return figures, failures


def times_faster(figure, other):
    """How many times faster than `other` Raven is, or how many times less memory it takes; None without both."""
    values = figure["values"]
    if not values.get("raven") or not values.get(other):
        return None
    ours, theirs = median(values["raven"]), median(values[other])
    if not ours or not theirs:
        return None
    return ours / theirs if figure["unit"] == "fps" else theirs / ours


def number(value):
    return f"{value:,.0f}" if value >= 100 else f"{value:.1f}" if value >= 10 else f"{value:.3f}"


def cell(figure, runtime, failures):
    values = figure["values"].get(runtime)
    failed = failures.get((figure["workload"], runtime), (0, ""))[0]
    if not values:
        return "failed" if failed else "-"
    text = f"{number(median(values))} ({number(min(values))} to {number(max(values))})"
    return text + (f", {failed} failed" if failed else "")


def table(results, others):
    figures, failures = collect(results)
    print(f"\n### {TITLES[results['group']]}\n")
    ntsync = ", ".join(f"{LABELS[name]} {'yes' if runtime['ntsync'] else 'no'}" for name, runtime in results["runtimes"].items())
    print(f"{results['processor']}. Waits through the kernel's ntsync: {ntsync}.\n")
    print("| | Unit |", " | ".join(LABELS[name] for name in ("raven", *others)), "|", " | ".join(f"Raven to {LABELS[name]}" for name in others), "|")
    print("|---|---|" + "---:|" * (1 + 2 * len(others)))
    for name, figure in figures.items():
        cells = [cell(figure, runtime, failures) for runtime in ("raven", *others)]
        ratios = [times_faster(figure, other) for other in others]
        print("|", " | ".join([name, figure["unit"], *cells, *(f"{ratio:.2f}x" if ratio else "-" for ratio in ratios)]), "|")
    for other in others:
        ratios = [ratio for figure in figures.values() if (ratio := times_faster(figure, other))]
        if ratios:
            print(f"\nRaven to {LABELS[other]} over {len(ratios)} figures: {exp(sum(map(log, ratios)) / len(ratios)):.2f}x (geometric mean), "
                  f"ahead in {sum(ratio > 1 for ratio in ratios)}.")
    for (workload, runtime), (count, reason) in sorted(failures.items()):
        names = [name for name, figure in figures.items() if figure["workload"] == workload]
        said = " ".join(reason.replace("`", "'").replace("|", "/").split())[:200]
        print(f"\n- {LABELS[runtime]}, {names[0] if names else f'workload {workload}'}: {count} failed, the last with `{said}`")
    return {name: {other: ratio for other in others if (ratio := times_faster(figure, other))} for name, figure in figures.items()}


def compare(ratios, history):
    """The figures where Raven stands clearly worse to a runtime than in the last nights."""
    worse = []
    for name, now in ratios.items():
        for other, ratio in now.items():
            before = [night["ratios"][name][other] for night in history[-NIGHTS:] if other in night["ratios"].get(name, {})]
            if len(before) >= 3 and median(before) > ratio * WORSE:
                worse.append(f"| {name} | {LABELS[other]} | {median(before):.2f}x | {ratio:.2f}x |")
    print("\n### Against the nights before\n")
    if len(history) < 3:
        print(f"{len(history)} earlier nights: the comparison starts after three.")
    elif worse:
        print("| Worse tonight | Against | Last nights | Tonight |\n|---|---|---:|---:|\n" + "\n".join(worse))
    else:
        print(f"Nothing is more than {WORSE - 1:.0%} worse than in the last {min(len(history), NIGHTS)} nights.")


def main():
    folder, versions, kept = map(Path, sys.argv[1:])
    versions = json.loads(versions.read_text())
    history = json.loads(kept.read_text()) if kept.is_file() else []
    groups = {result["group"]: result for result in (json.loads(path.read_text()) for path in folder.rglob("result-*.json"))}
    for name, runtime in (item for result in groups.values() for item in result["runtimes"].items()):
        if name not in versions:
            versions[name] = runtime["version"]
    print("## Raven, Wine and Soda\n")
    for name, version in versions.items():
        print(f"- {LABELS[name]}: {version}")
    print("\nMedians, with the lowest and the highest trial. Above 1.00x Raven is ahead: faster, or with less memory. The machines have no graphics "
          "card: Vulkan runs on the processor, so the frame rates tell what each runtime costs and not what a game reaches.")
    ratios = {}
    for group in TITLES:
        if group in groups:
            ratios |= table(groups[group], [name for name in groups[group]["runtimes"] if name != "raven"])
        else:
            print(f"\n### {TITLES[group]}\n\nNo results.")
    compare(ratios, history)
    history.append({"date": date.today().isoformat(), "versions": versions, "ratios": ratios})
    kept.write_text(json.dumps(history[-KEPT:], separators=(",", ":")) + "\n")


if __name__ == "__main__":
    main()
