"""Keep one real X11 search open and verify live results through the public copy-path action."""
import contextlib
import os
from pathlib import Path
import sys
import sqlite3
import tempfile
import time

from resident_x11 import active_window, child, clipboard_text, key, run, visible, wait_for


def expect_first(path):
    # An unsupported notification backend may use the documented 15-second recovery interval.
    deadline = time.monotonic() + 22
    while time.monotonic() < deadline:
        key("ctrl+f")
        key("Down")
        key("ctrl+shift+c")
        time.sleep(0.04)
        if clipboard_text() == str(path):
            return
        time.sleep(0.1)
    raise AssertionError("The first search result did not become " + str(path))


def main(app):
    with tempfile.TemporaryDirectory() as tmp, contextlib.ExitStack() as stack:
        base = Path(tmp)
        root = base / "办公"
        root.mkdir()
        runtime = base / "runtime"
        runtime.mkdir(mode=0o700)
        os.environ.update(XDG_CACHE_HOME=str(base / "cache"), XDG_RUNTIME_DIR=str(runtime), XDG_CONFIG_HOME=str(base / "config"),
                          XDG_SESSION_TYPE="x11", QT_QPA_PLATFORM="xcb", LC_ALL="C.UTF-8")
        database = base / "cache" / "slothfind" / "index.db"

        def committed(path):
            if not database.is_file():
                return False
            try:
                with contextlib.closing(sqlite3.connect(str(database), timeout=0.05)) as db:
                    return bool(db.execute(
                        "SELECT 1 FROM entries e JOIN dirs d ON d.id=e.parent WHERE d.path=? AND e.name=?",
                        (os.fsencode(path.parent), os.fsencode(path.name))).fetchone())
            except sqlite3.OperationalError:
                return False

        def expect_selection(path):
            # Do not refocus the search or press Down. Use the original selection after it moves.
            wait_for(lambda: committed(path), "renamed entry committed")
            key("ctrl+shift+c")
            wait_for(lambda: clipboard_text() == str(path), "selection did not follow " + str(path))

        # The destination must already be watched for the kernel to report both move events.
        archive = root / "archive"
        archive.mkdir()
        anchor = root / "z-report-基准.txt"
        anchor.write_text("anchor")
        stack.enter_context(child(["openbox"]))
        wait_for(lambda: "window id" in run(["xprop", "-root", "_NET_SUPPORTING_WM_CHECK"]), "WM")
        owner = stack.enter_context(child([app, "--root", str(root)]))
        win = wait_for(visible, "main window")[0]
        run(["xdotool", "windowactivate", "--sync", win])
        key("ctrl+f")
        run(["xdotool", "type", "report"])
        expect_first(anchor)
        created = root / "a-report-新建.txt"
        created.write_text("new")
        expect_first(created)
        renamed = archive / "zz-report-改名.txt"
        created.rename(renamed)
        expect_selection(renamed)
        saved = root / "saved"
        archive.rename(saved)
        renamed = saved / renamed.name
        expect_selection(renamed)
        renamed.unlink()
        expect_first(anchor)
        key("ctrl+w")
        wait_for(lambda: not visible(), "background")
        background = root / "a-report-后台.txt"
        background.write_text("resident")
        key("Super_L+space")
        wait_for(lambda: visible() == [win] and active_window() == win, "global wake")
        expect_first(background)
        private = root / "收回权限"
        private.mkdir()
        secret = private / "private-report-个人.txt"
        secret.write_text("private")
        wait_for(lambda: committed(secret), "live update committed to the index")
        key("ctrl+q")
        assert owner.wait(5) == 0
        renamed = root / "c-report-归档.txt"
        anchor.rename(renamed)
        background.unlink()
        new = root / "d-report-新入.txt"
        new.write_text("offline")
        restricted = os.geteuid() != 0
        expected = {str(renamed), str(new)}
        if restricted:
            private.chmod(0o111)
            stack.callback(private.chmod, 0o700)
        else:
            expected.add(str(secret))
        restarted = stack.enter_context(child([app, "--root", str(root)]))
        win = wait_for(visible, "restarted window")[0]
        run(["xdotool", "windowactivate", "--sync", win])
        key("ctrl+f")
        run(["xdotool", "type", "report"])
        expect_first(renamed)
        key("ctrl+a")
        key("ctrl+shift+c")
        wait_for(lambda: set(clipboard_text().splitlines()) == expected, "offline changes after restart")
        key("ctrl+q")
        assert restarted.wait(5) == 0


if __name__ == "__main__":
    main(sys.argv[1])
