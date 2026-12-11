#!/usr/bin/env python3
"""Verify desktop result order, interaction counts, frame timing and resident memory."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path


def percentile(values, fraction):
    return sorted(values)[math.ceil(fraction * len(values)) - 1]


def check(manifest, samples, rounds, release):
    orders = manifest["list_orders"]
    entries = manifest["entries"]
    expected = {}
    for iteration in range(1, rounds + 1):
        for field in ("name", "parent", "size", "modified"):
            desc = field in ("size", "modified")
            for stage in ("first", "reverse", "repeat"):
                direction = "desc" if desc != (stage == "reverse") else "asc"
                expected[iteration, stage, field] = field + "-" + direction
        expected[iteration, "burst", "modified"] = "modified-desc"
    if release:
        expected[0, "selected", "size"] = "size-desc"

    counts = Counter()
    latencies = defaultdict(list)
    dialogs = []
    longest_gap = 0
    summary = {}

    def require(condition, message):
        if not condition:
            raise ValueError(message)

    for row in samples:
        event = row["event"]
        counts[event] += 1
        if event != "pss":
            require(row["gui_gap_us"] > 0, "invalid GUI timer sample")
            longest_gap = max(longest_gap, row["gui_gap_us"])
        if event == "sort":
            order = row["order"]
            field = order.split("-")[0]
            key = row["round"], row["stage"], field
            require(expected.pop(key, None) == order, "wrong or duplicate sort: %s" % (key,))
            require(row["ok"] and row["sha256"] == orders[order] and row["us"] >= 0, "wrong ordered rows")
            latencies[field + "_" + row["stage"]].append(row["us"])
        elif event == "cancel":
            require(row["ok"] and row["items"] == entries and 0 <= row["dialog_us"] <= row["returned_us"],
                    "bulk cancellation failed")
            if release:
                require(row.get("round") == len(dialogs) + 1, "missing or duplicate cancellation round")
            dialogs.append(row["dialog_us"])
        elif event == "live_selection":
            require(row["ok"] and row["items"] == entries and min(row["create_us"], row["remove_us"]) >= 0,
                    "changed membership in live selection")
            summary["live_selection"] = row
        elif event == "scroll":
            intervals = row["intervals_us"]
            require(row["seconds"] == 30 and len(intervals) + 1 == row["frames"] and min(intervals) > 0,
                    "incomplete scrolling samples")
            require(sum(intervals) >= (row["seconds"] - 1) * 1000000 and row["last_row_visible"],
                    "incomplete scroll or unreachable last row")
            require(row["p95_us"] == percentile(intervals, .95) and row["max_us"] == max(intervals)
                    and row["over_50ms"] == sum(n > 50000 for n in intervals), "inconsistent frame statistics")
            if release:
                require(row["p95_us"] <= 20000, "scroll frame P95 exceeds 20 ms")
            summary["scroll"] = {k: v for k, v in row.items() if k != "intervals_us"}
        elif event == "pss":
            require(row["seconds_each"] == 60 and min(row["visible_kib"], row["resident_kib"]) > 0,
                    "missing idle memory sample")
            if release:
                require(max(row["visible_kib"], row["resident_kib"]) <= 200 * 1024, "steady PSS exceeds 200 MiB")
            summary["pss"] = row
        else:
            raise ValueError("unknown measurement " + event)

    require(not expected, "missing sorts: %d" % len(expected))
    require(dialogs and counts["scroll"] == 1, "missing or duplicate ordinary interactions")
    if release:
        require(len(dialogs) == rounds, "incomplete bulk cancellation trials")
        require(counts["pss"] == counts["live_selection"] == 1, "missing or duplicate release measurements")
        require(longest_gap <= 100000, "observed GUI timer gap exceeds 100 ms")
    summary["max_gui_gap_us"] = longest_gap
    summary["cancel"] = dict(n=len(dialogs), first_us=dialogs[0], p50_us=percentile(dialogs, .5),
                             p95_us=percentile(dialogs, .95), max_us=max(dialogs))
    summary["sorts"] = {
        key: dict(n=len(times), p50_us=percentile(times, .5), p95_us=percentile(times, .95), max_us=max(times))
        for key, times in latencies.items()
    }
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("log", type=Path)
    parser.add_argument("--rounds", type=int, choices=range(1, 101), default=100)
    parser.add_argument("--baseline", action="store_true", help="verify a pre-dev9 run without release budgets")
    args = parser.parse_args()
    try:
        with args.log.open() as stream:
            result = check(json.loads(args.manifest.read_text()), (json.loads(line) for line in stream),
                           args.rounds, not args.baseline)
        print(json.dumps(result, sort_keys=True, indent=2))
    except (KeyError, ValueError) as error:
        parser.exit(1, str(error) + "\n")
