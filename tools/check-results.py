#!/usr/bin/env python3
"""Check a complete first-frame JSONL run against its independent corpus manifest."""
import argparse
import json
import math
from pathlib import Path


def check(manifest, log, rounds, enforce):
    terms = manifest["queries"]
    groups = {}
    modes = set()
    for line in log:
        row = json.loads(line)
        iteration, i = row["round"], row["query"]
        if not (1 <= iteration <= rounds and 0 <= i < len(terms)):
            raise ValueError("unexpected round or query")
        samples = groups.setdefault(iteration, {})
        if i in samples or row["hits"] != terms[i]["hits"] or not row["ok"] or row["us"] < 0:
            raise ValueError("duplicate, wrong or timed-out sample in round %d query %d" % (iteration, i))
        samples[i] = row["us"]
        modes.add(row["mode"])
    if len(modes) != 1 or not modes <= {"engine", "desktop"}:
        raise ValueError("expected one known measurement mode per log")
    mode = modes.pop()
    budget = 10000 if mode == "engine" else 50000
    passed = True
    for iteration in range(1, rounds + 1):
        samples = groups.get(iteration, {})
        if len(samples) != len(terms):
            raise ValueError("incomplete round %d" % iteration)
        categories = {"regular": [], "single": [], "no_hits": [], "over_ten_percent": []}
        for i, elapsed in samples.items():
            t = terms[i]
            categories["single" if len(t["text"]) == 1 else "regular"].append(elapsed)
            if not t["hits"]:
                categories["no_hits"].append(elapsed)
            if 10 * t["hits"] > manifest["entries"]:
                categories["over_ten_percent"].append(elapsed)
        for category, times in categories.items():
            if not times:
                continue
            times.sort()
            result = {name: times[math.ceil(f * len(times)) - 1]
                      for name, f in (("p50_us", .50), ("p95_us", .95), ("p99_us", .99), ("max_us", 1))}
            print(json.dumps(dict(mode=mode, round=iteration, category=category, n=len(times), **result)))
            if category == "regular" and result["p95_us"] > budget:
                passed = False
    return passed or not enforce


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("log", type=Path)
    parser.add_argument("--rounds", type=int, choices=range(1, 6), default=5)
    parser.add_argument("--enforce", action="store_true", help="require every regular P95 to meet its budget")
    args = parser.parse_args()
    with args.log.open() as stream:
        ok = check(json.loads(args.manifest.read_text()), stream, args.rounds, args.enforce)
    raise SystemExit(0 if ok else 1)
