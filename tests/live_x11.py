"""Keep one real X11 search open and verify live results through the public copy-path action."""
import contextlib
import os
from pathlib import Path
import sys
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
        os.environ.update(XDG_RUNTIME_DIR=str(runtime), XDG_CONFIG_HOME=str(base / "config"),
                          XDG_SESSION_TYPE="x11", QT_QPA_PLATFORM="xcb", LC_ALL="C.UTF-8")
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
        renamed = root / "b-report-改名.txt"
        created.rename(renamed)
        expect_first(renamed)
        renamed.unlink()
        expect_first(anchor)
        key("ctrl+w")
        wait_for(lambda: not visible(), "background")
        background = root / "a-report-后台.txt"
        background.write_text("resident")
        key("Super_L+space")
        wait_for(lambda: visible() == [win] and active_window() == win, "global wake")
        expect_first(background)
        key("ctrl+q")
        assert owner.wait(5) == 0


if __name__ == "__main__":
    main(sys.argv[1])
