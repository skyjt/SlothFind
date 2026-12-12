#!/usr/bin/env python3
"""Compare background cache I/O on a private generated tree. Requires strace, Qt offscreen and Python 3.7+."""
import argparse
from contextlib import closing, contextmanager
import json
import os
from pathlib import Path
import re
import runpy
import signal
import sqlite3
import subprocess
import tempfile
import time

here = Path(__file__).resolve().parent
corpus = runpy.run_path(str(here / "make-corpus.py"))
verify = runpy.run_path(str(here / "verify-restart.py"))


def query(db, sql, args=()):
    with closing(sqlite3.connect(db.as_uri() + "?mode=ro", uri=True, timeout=0.05)) as conn:
        row = conn.execute(sql, args).fetchone()
        return row[0] if row else None


def wait(proc, predicate):
    end = time.monotonic() + 180
    while time.monotonic() < end and proc.poll() is None:
        try:
            if predicate():
                return
        except sqlite3.OperationalError:
            pass  # Opening the database or committing a transaction.
        time.sleep(0.04)
    raise RuntimeError("process exited or timed out waiting for cache")


@contextmanager
def traced(exe, home, tree, trace):
    env = dict(os.environ, HOME=str(home), XDG_CACHE_HOME=str(home / "cache"),
               XDG_CONFIG_HOME=str(home / "config"), XDG_DATA_HOME=str(home / "data"),
               XDG_RUNTIME_DIR=str(home), QT_QPA_PLATFORM="offscreen", LC_ALL="C.UTF-8",
               DBUS_SESSION_BUS_ADDRESS="unix:path=" + str(home / "no-bus"))
    cmd = ["strace", "-y", "-f", "-qq", "-s", "0", "-o", str(trace), "-e",
           "trace=getdents64,pread64,pwrite64,fdatasync,fsync", str(exe), "--background",
           "--root", str(tree)]
    with subprocess.Popen(cmd, start_new_session=True, env=env) as proc:
        try:
            yield proc
        finally:
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGTERM)
                proc.wait(timeout=10)


def calls(lines):
    partial = {}
    for line in lines:
        tid, call = line.split(None, 1)
        if call.endswith(" <unfinished ...>"):
            partial[tid] = call[:-len(" <unfinished ...>")]
        elif call.startswith("<... "):
            yield partial.pop(tid) + call.split(" resumed>", 1)[1]
        else:
            yield call
    assert not partial, "sample ended in the middle of a syscall"


def run(exe, home, tree, count):
    db = home / "cache/slothfind/index.db"
    generation = lambda: query(db, "SELECT generation FROM meta")
    initial = home / "initial.trace"
    with traced(exe, home, tree, initial) as proc:
        wait(proc, lambda: generation() == 1)
        assert query(db, "SELECT count(*) FROM entries") == count
    trace = home / "restart.trace"
    offset, previous = 0, 1
    results = []

    def sample(event, ready=None):
        nonlocal offset, previous
        if ready:
            wait(proc, ready)
        time.sleep(0.25)
        with trace.open("rb") as stream:
            stream.seek(offset)
            lines = stream.read().decode(errors="replace").splitlines()
            offset = stream.tell()
        dirs, reads, pages = set(), [], []
        syncs = writes = 0
        for call in calls(lines):
            if call.startswith("getdents64(") and "<" + str(tree) in call:
                dirs.add(call.split("<", 1)[1].split(">", 1)[0])
            if call.startswith(("fdatasync(", "fsync(")) and "/cache/slothfind" in call:
                assert call.endswith("= 0")
                syncs += 1
            if "<" + str(db) + ">" not in call:
                continue
            if call.startswith("pread64("):
                size, pos = map(int, re.search(r", (\d+), (\d+)\)", call).groups())
                reads.append(size)
                if size == 4096:
                    pages.append(pos)
            if call.startswith("pwrite64("):
                writes += 1
        current = generation()
        results.append(dict(event=event, dirs=len(dirs), commits=current - previous,
                            read_bytes=sum(reads), read_calls=len(reads), db_writes=writes,
                            jumps=sum(abs(a-b) > 4096 for a, b in zip(pages, pages[1:])), syncs=syncs))
        previous = current

    parent = tree / "d0000" / "s02"
    file = parent / "save.txt"
    folder = parent / "new"
    with traced(exe, home, tree, trace) as proc:
        sample("restart", lambda: trace.exists() and trace.stat().st_size > count and
               time.time() - trace.stat().st_mtime > 1)
        assert results[-1]["dirs"] == 1 + count // 20 and previous == 1
        sample("idle", lambda: time.time() - trace.stat().st_mtime > 3)
        changed = lambda: generation() > previous
        file.write_bytes(b"one")
        sample("create_file", changed)
        folder.mkdir()
        sample("mkdir", changed)
        folder = folder.rename(parent / "renamed")
        sample("rename_dir", changed)
        folder.rmdir()
        sample("rmdir", changed)
        for i in range(20):
            file.write_bytes(b"a" * (10 + i))
            time.sleep(0.15)
        def size():
            return query(db, "SELECT size FROM entries WHERE parent=(SELECT id FROM dirs WHERE path=?) "
                             "AND name=?", (os.fsencode(parent), os.fsencode(file.name)))

        sample("saves_150ms", lambda: size() == 29)
        for i in range(20):
            file.write_bytes(b"b" * (50 + i))
        sample("saves_back_to_back", lambda: size() == 69)
        file.unlink()
        sample("delete_file", changed)
        assert query(db, "SELECT count(*) FROM entries") == count
        assert sorted(verify["db_rows"](db)) == sorted(verify["disk_rows"](os.fsencode(tree)))
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executables", type=Path, nargs="+", help="one or more slothfind binaries")
    parser.add_argument("--groups", type=int, default=100, help="1..100, each with 1000 entries")
    args = parser.parse_args()
    if not 1 <= args.groups <= 100:
        parser.error("use 1..100 groups")
    with tempfile.TemporaryDirectory() as tmp:
        tree = Path(tmp) / "tree"
        tree.mkdir()
        corpus["build"](os.fsencode(tree), args.groups, 42, True)
        for i, exe in enumerate(args.executables):
            home = Path(tmp) / str(i)
            home.mkdir(mode=0o700)
            data = run(exe.resolve(), home, tree, args.groups * 1000)
            print(json.dumps(dict(run=i + 1, entries=args.groups * 1000, events=data)), flush=True)
