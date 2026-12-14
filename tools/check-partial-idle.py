#!/usr/bin/env python3
"""Run two isolated packaged clients against a private make-corpus.py fixture (Linux)."""
import argparse
from contextlib import closing, ExitStack
import ctypes
import json
import os
from pathlib import Path
import sqlite3
import struct
import subprocess
import tempfile
import time


def report(**values):
    print(json.dumps(values, sort_keys=True), flush=True)


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def directory_observer(path, cleanup):
    libc = ctypes.CDLL(None, use_errno=True)
    fd = libc.inotify_init1(os.O_NONBLOCK | os.O_CLOEXEC)
    check(fd >= 0, "inotify_init1 failed")
    cleanup.callback(os.close, fd)
    check(libc.inotify_add_watch(fd, os.fsencode(path), 0x20) >= 0, "IN_OPEN watch failed")

    def openings():
        count = 0
        while True:
            try:
                data = os.read(fd, 65536)
            except BlockingIOError:
                return count
            offset = 0
            while offset < len(data):
                wd, mask, _, size = struct.unpack_from("iIII", data, offset)
                check(wd >= 0 and mask & 0x20, "lost IN_OPEN events")
                # Count only the watched directory itself, not its immediate children.
                count += int(size == 0)
                offset += 16 + size

    return openings


class Client:
    def __init__(self, app, root, blocked, home, normal):
        runtime = home / "run"
        runtime.mkdir(parents=True, mode=0o700)
        self.db = home / "cache/slothfind/index.db"
        env = dict(os.environ, HOME=str(home), XDG_RUNTIME_DIR=str(runtime),
                   XDG_SESSION_ID=home.name, DISPLAY="", WAYLAND_DISPLAY="",
                   DBUS_SESSION_BUS_ADDRESS="unix:path=" + str(runtime / "no-bus"),
                   XDG_CACHE_HOME=str(home / "cache"), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), QT_QPA_PLATFORM="offscreen")
        args = [str(app), "--background", "--root", str(root)]
        if normal:
            args += ["--exclude", str(blocked)]
        self.process = subprocess.Popen(args, env=env)
        self.proc = Path("/proc") / str(self.process.pid)

    def stop(self):
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()

    def read(self, sql, params=()):
        with closing(sqlite3.connect(self.db.as_uri() + "?mode=ro", uri=True)) as conn:
            return conn.execute(sql, params).fetchone()[0]

    def wait_generation(self, minimum):
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            check(self.process.poll() is None, "early process exit")
            try:
                generation = self.read("SELECT generation FROM meta")
                if generation >= minimum:
                    return generation
            except (sqlite3.OperationalError, TypeError):
                pass
            time.sleep(.1)
        raise RuntimeError("cache generation timeout")

    def watches(self):
        return sum(f.read_bytes().count(b"inotify wd:") for f in (self.proc / "fdinfo").iterdir())

    def sample(self):
        check(self.process.poll() is None, "early process exit")

        def field(path, key):
            for line in path.read_text().splitlines():
                if line.startswith(key + ":"):
                    return int(line.split()[1])
            raise RuntimeError("missing " + key)

        ticks = sum(map(int, (self.proc / "stat").read_text().split()[13:15]))
        return dict(cpu_ticks=ticks, write_bytes=field(self.proc / "io", "write_bytes"),
                    pss_kib=field(self.proc / "smaps_rollup", "Pss"),
                    main_switches=field(self.proc / "status", "voluntary_ctxt_switches"))


def run(app, corpus, entries, seconds):
    # Use a dedicated parent with nothing except the fixture. Never chmod an existing path.
    root = corpus.parent
    check(os.geteuid() != 0 and corpus.is_dir() and list(root.iterdir()) == [corpus],
          "use an unprivileged user and a dedicated parent containing only the corpus")
    with ExitStack() as cleanup:
        home = Path(cleanup.enter_context(tempfile.TemporaryDirectory())).resolve()
        check(root not in home.parents, "place TMPDIR outside the test root")
        blocked = Path(cleanup.enter_context(tempfile.TemporaryDirectory(prefix="denied-", dir=str(root))))
        recovered = blocked / "restored.txt"
        recovered.touch()
        blocked.chmod(0)
        cleanup.callback(blocked.chmod, 0o700)
        check(not os.access(blocked, os.R_OK), "permission denial ineffective")
        marker = Path(cleanup.enter_context(tempfile.NamedTemporaryFile(dir=str(root))).name)
        opens = directory_observer(corpus, cleanup)
        clients = {}
        # Neither excluded nor unreadable subdirectories have a visible directory row.
        expected = {"normal": entries + 2, "partial": entries + 2}
        for case in expected:
            client = Client(app, root, blocked, home / case, case == "normal")
            cleanup.callback(client.stop)
            clients[case] = client
            generation = client.wait_generation(1)
            count = client.read("SELECT count(*) FROM entries")
            initial = opens()
            report(phase="indexed", case=case, entries=count, opens=initial,
                   generation=generation, watches=client.watches())
            check(initial > 0 and generation == 1 and count == expected[case], "wrong starting tree")
        marker.write_bytes(b"updated")
        for client in clients.values():
            check(client.wait_generation(2) == 2, "unexpected update generation")
        time.sleep(2)
        changed = opens()
        report(phase="marker", opens=changed)
        check(changed == 0, "unrelated directory reopened on file change")

        hz = os.sysconf("SC_CLK_TCK")
        before = {name: c.sample() for name, c in clients.items()}
        peak = {name: sample["pss_kib"] for name, sample in before.items()}
        start = time.monotonic()
        report(phase="start", hz=hz, measurements=before)
        while True:
            time.sleep(min(30, max(0, start + seconds - time.monotonic())))
            samples = {name: c.sample() for name, c in clients.items()}
            elapsed = time.monotonic() - start
            idle = opens()
            report(phase="idle", seconds=elapsed, opens=idle, measurements=samples)
            check(idle == 0, "unrelated directory reopened at idle")
            for name, sample in samples.items():
                peak[name] = max(peak[name], sample["pss_kib"])
            if elapsed >= seconds:
                break
        for name, client in clients.items():
            diff = {k: samples[name][k] - before[name][k]
                    for k in ("cpu_ticks", "write_bytes", "main_switches")}
            generation = client.read("SELECT generation FROM meta")
            cpu = 100 * diff["cpu_ticks"] / hz / elapsed
            report(phase="summary", case=name, seconds=elapsed, cpu_percent=cpu,
                   max_pss_kib=peak[name], generation=generation, watches=client.watches(), **diff)
            check(generation == 2, "unexpected cache update at idle")

        blocked.chmod(0o700)
        clients["partial"].wait_generation(3)
        for name, client in clients.items():
            count = client.read("SELECT count(*) FROM entries")
            found = client.read("SELECT count(*) FROM entries e JOIN dirs d ON e.parent=d.id "
                                "WHERE d.path=? AND e.name=?", (os.fsencode(blocked), os.fsencode(recovered.name)))
            integrity = client.read("PRAGMA quick_check")
            report(phase="restore", case=name, entries=count, recovered=found, quick_check=integrity)
            check(count == expected[name] + 2 * found and found == int(name == "partial")
                  and integrity == "ok", "wrong result after permission recovery")
        restored = opens()
        report(phase="restored", opens=restored)
        check(restored == 0, "unrelated directory reopened on permission recovery")

        # Only now traverse the corpus ourselves. Compare raw paths independently of the app.
        for name, client in clients.items():
            paths = set()
            for parent, dirs, files in os.walk(os.fsencode(root)):
                if name == "normal" and parent == os.fsencode(root):
                    dirs.remove(os.fsencode(blocked.name))
                paths.update(os.path.join(parent, child) for child in dirs + files)
            count = len(paths)
            with closing(sqlite3.connect(client.db.as_uri() + "?mode=ro", uri=True)) as conn:
                for parent, child in conn.execute("SELECT d.path,e.name FROM entries e JOIN dirs d ON e.parent=d.id"):
                    paths.remove(os.path.join(parent, child))
            check(not paths, "cache missing entries")
            report(phase="verified", case=name, disk_paths=count, differences=0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("corpus", type=Path)
    parser.add_argument("--entries", type=int, default=1000000)
    parser.add_argument("--seconds", type=int, default=1800)
    args = parser.parse_args()
    check(args.seconds > 0 and args.entries > 0, "invalid sample limits")
    run(args.app.resolve(), args.corpus.resolve(), args.entries, args.seconds)
