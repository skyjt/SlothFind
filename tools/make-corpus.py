#!/usr/bin/env python3
"""Create a private desktop benchmark tree and independent ordered-result digests (Python 3.7+)."""
import argparse
from array import array
import hashlib
import json
import os
from pathlib import Path
import random
import stat
import struct
import sys
import unicodedata

TOPICS = "年度报告 季度报告 预算决算 会议纪要 项目计划 采购订单 采购合同 工资报表 业务简报 客户清单 培训资料 办公通知 工程图纸 部门总结 调研报告 发票明细 产品说明 质量评审 变更记录 开发日志 核算底稿 运维手册 供货协议 资产台账".split()
EXT = ("pdf", "xlsx", "docx", "txt", "csv", "odt", "png", "zip")


def folded(text):
    return unicodedata.normalize("NFC", unicodedata.normalize("NFC", text).casefold())


def queries(seed, files):
    rng = random.Random(seed)
    common = TOPICS + list(EXT) + ["报告", "采购", "年度", "季度", "材料", ".PDF", "BÜRO", "STRASSE", "é", "计划", "纪要", "独有验收"]
    regular = dict.fromkeys(q for q in common if len(q) > 1)
    for topic in TOPICS:
        for digit in range(5):
            regular[topic + "-批" + str(digit)] = None
    for bucket in rng.sample(range(500), 300):
        regular["批%03d" % bucket] = None
    for number in rng.sample(range(10000), 240):
        regular["%04d" % number] = None
    for number in rng.sample(range(500), 120):
        regular["%03d-" % number] = None
    for number in rng.sample(range(files), min(100, files)):
        regular["-%06d." % number] = None
    while len(regular) < 992:
        regular["缺档%03d" % len(regular)] = None
    assert len(regular) == 992
    return list(regular) + list("报批单项012é")


def build(root, groups, seed, list_orders=False):
    rng = random.Random(seed)
    # Keep the oracle in this separate process, including its sort buffers.
    rows = []
    def remember(parent, name):
        raw = name.encode()
        rows.append((folded(name), raw, parent))
        return os.path.join(parent, raw) if parent else raw

    def directory(parent, name):
        path = remember(parent, name)
        os.mkdir(os.path.join(root, path))
        return path

    serial = 0
    for group in range(groups):
        district = directory(b"", "d%04d" % group)
        for branch in range(50):
            parent = district if branch == 0 else directory(district, "s%02d" % branch)
            for _ in range(19):
                topic = rng.choice(TOPICS)
                if serial % 61 == 0:
                    topic = ("Büro", "Straße", "Cafe\u0301")[serial % 3]
                name = "%s-批%03d-%06d.%s" % (topic, rng.randrange(500), serial, rng.choice(EXT))
                if serial == 0:
                    name = "远端季度报告-独有验收.pdf"
                path = remember(parent, name)
                full = os.path.join(root, path)
                with open(full, "xb") as stream:
                    if list_orders:
                        # Sparse sizes and repeated timestamps exercise tie breaks without filling the disk.
                        stream.truncate((serial * 7919 % 4093) * 1024)
                if list_orders:
                    when = 1600000000 + (serial * 3571 % 8191)
                    os.utime(full, (when, when))
                serial += 1
    return sorted(rows)


def list_order_digests(root, rows):
    sizes, modified = [], []
    for _, name, parent in rows:
        info = os.stat(os.path.join(root, parent, name), follow_symlinks=False)
        sizes.append(-1 if stat.S_ISDIR(info.st_mode) else info.st_size)
        modified.append(info.st_mtime_ns // 1000000000)
    ranks = range(len(rows))
    orders = {}
    for column, primary in (("name", lambda i: rows[i][0]), ("parent", lambda i: rows[i][2]),
                            ("size", sizes.__getitem__), ("modified", modified.__getitem__)):
        for desc in (False, True):
            indices = sorted(ranks, key=primary, reverse=desc)
            if column == "size":
                indices = [i for i in indices if sizes[i] >= 0] + [i for i in indices if sizes[i] < 0]
            words = array("I", indices)
            assert words.itemsize == 4
            if sys.byteorder != "little":
                words.byteswap()
            orders[column + ("-desc" if desc else "-asc")] = hashlib.sha256(words).hexdigest()
    return orders


def set_directory_times(root, groups):
    # Child creation changes its parent's mtime. Set deterministic values only after construction.
    for group in range(groups):
        district = os.path.join(root, ("d%04d" % group).encode())
        for branch in range(50):
            path = os.path.join(district, ("s%02d" % branch).encode()) if branch else district
            when = 1600000000 + ((group * 50 + branch) * 3571 % 8191)
            os.utime(path, (when, when))


def reference(rows, words):
    needles = {}
    for i, word in enumerate(words):
        needles.setdefault(folded(word), []).append(i)
    lengths = sorted({len(word) for word in needles})
    counts = [0] * len(words)
    sums = [hashlib.sha256() for _ in words]
    paths = hashlib.sha256()
    for rank, (key, raw, parent) in enumerate(rows):
        paths.update((parent + b"/" if parent else b"") + raw + b"\0")
        # Enumerate all distinct matching literals, including overlaps and fold-equivalent queries.
        matches = {part for n in lengths for pos in range(len(key) - n + 1)
                   for part in (key[pos:pos+n],) if part in needles}
        encoded = struct.pack("<I", rank)
        for part in matches:
            for i in needles[part]:
                counts[i] += 1
                sums[i].update(encoded)
    return paths.hexdigest(), [dict(text=w, hits=n, sha256=h.hexdigest())
                               for w, n, h in zip(words, counts, sums)]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path, help="new directory; created exclusively")
    parser.add_argument("manifest", type=Path, help="new JSON file outside the tree")
    parser.add_argument("--groups", type=int, default=1000, help="1..1000, each with 50 directories and 950 files")
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--list-orders", action="store_true",
                        help="vary file sizes and dates and independently hash all eight list orders")
    args = parser.parse_args()
    tree, manifest = args.tree.resolve(), args.manifest.resolve()
    if not 1 <= args.groups <= 1000 or tree in manifest.parents or manifest == tree or manifest.exists():
        parser.error("use 1..1000 groups and a new manifest outside the tree")
    tree.mkdir(mode=0o700)
    root = os.fsencode(tree)
    records = build(root, args.groups, args.seed, args.list_orders)
    digest, terms = reference(records, queries(args.seed, args.groups * 950))
    manifest_data = dict(seed=args.seed, entries=len(records), directories=args.groups * 50,
                         paths_sha256=digest, queries=terms)
    if args.list_orders:
        set_directory_times(root, args.groups)
        manifest_data["list_orders"] = list_order_digests(root, records)
    with manifest.open("x", encoding="utf-8") as output:
        json.dump(manifest_data, output, ensure_ascii=False, indent=1)
        output.write("\n")
