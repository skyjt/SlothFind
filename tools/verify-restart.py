"""Compare the benchmark's final GUI and SQLite snapshots with an independent ordinary-user lstat walk."""
import argparse
import binascii
import hashlib
import itertools
import os
from pathlib import Path
import sqlite3
import stat
import subprocess
import tempfile


def disk_rows(root):
    pending = [root]
    while pending:
        with os.scandir(pending.pop()) as entries:
            for entry in entries:
                if entry.name.startswith(b"."):
                    continue
                info = entry.stat(follow_symlinks=False)
                directory = stat.S_ISDIR(info.st_mode)
                if directory:
                    pending.append(entry.path)
                sec, ns = divmod(info.st_ctime_ns, 10**9)
                yield (entry.path, info.st_dev, info.st_ino, info.st_mode,
                       -1 if directory else info.st_size, info.st_mtime_ns // 10**9, sec, ns)


def db_rows(path):
    db = sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)
    try:
        assert db.execute("PRAGMA quick_check").fetchall() == [("ok",)]
        for parent, name, *fields in db.execute(
            "SELECT d.path,e.name,e.dev,e.ino,e.mode,e.size,e.mtime,e.ctime,e.ns "
            "FROM entries e JOIN dirs d ON e.parent=d.id"
        ):
            yield (os.path.join(parent, name), *fields)
    finally:
        db.close()


def write(path, rows):
    count = 0
    with path.open("wb") as stream:
        for name, *fields in rows:
            stream.write(binascii.hexlify(name) + b"\t" + b"\t".join(str(n).encode() for n in fields) + b"\n")
            count += 1
    return count


def compare(root, database, gui, extra_roots=()):
    # Each fixture root is disjoint, synthetic and readable, without nested mounts or exclusions.
    with tempfile.TemporaryDirectory() as temp:
        base = Path(temp)
        walks = (disk_rows(os.fsencode(path.resolve())) for path in (root, *extra_roots))
        n = write(base / "disk", itertools.chain.from_iterable(walks))
        stored = write(base / "db", db_rows(database))
        env = dict(os.environ, LC_ALL="C", TMPDIR=temp)
        for source, name in [(base / "disk", "truth"), (base / "db", "cache"), (gui, "visible")]:
            subprocess.run(["sort", "-S", "48M", "-o", str(base / name), str(source)], env=env, check=True)
        for other in ["visible", "cache"]:
            subprocess.run(["cmp", str(base / "truth"), str(base / other)], check=True)
        print("disk={} sqlite={} full_gui={} differences=0".format(n, stored, n))
        digest = hashlib.sha256()
        with (base / "truth").open("rb") as sorted_truth:
            for block in iter(lambda: sorted_truth.read(1024 * 1024), b""):
                digest.update(block)
        print("sorted_rows_sha256=" + digest.hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("database", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--extra-root", action="append", type=Path, default=[], help="additional disjoint root")
    args = parser.parse_args()
    compare(args.root, args.database, args.manifest, args.extra_root)
