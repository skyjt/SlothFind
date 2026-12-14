"""Read a SlothFind file drag in another X11 process after releasing the mouse."""
import contextlib
import os
from pathlib import Path
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from resident_x11 import active_window, child, key, run, visible, wait_for


def main(app, receiver):
    with tempfile.TemporaryDirectory() as temp, contextlib.ExitStack() as stack:
        base = Path(temp)
        docs = base / "documents"
        docs.mkdir()
        sample = docs / "报告.txt"
        sample.write_text("drag fixture")
        runtime = base / "runtime"
        runtime.mkdir(mode=0o700)
        os.environ.update(XDG_CACHE_HOME=str(base / "cache"), XDG_CONFIG_HOME=str(base / "config"), XDG_RUNTIME_DIR=str(runtime),
                          QT_QPA_PLATFORM="xcb", LC_ALL="C.UTF-8")
        stack.enter_context(child(["openbox"]))
        wait_for(lambda: "window id" in run(["xprop", "-root", "_NET_SUPPORTING_WM_CHECK"]), "WM")
        received = base / "received"
        stack.enter_context(child([receiver, str(received)]))
        target = wait_for(lambda: visible("^SlothFind transfer fixture$"), "drop target")[0]
        owner = stack.enter_context(child([app, "--root", str(docs)]))
        window = wait_for(visible, "file search")[0]
        wait_for(lambda: active_window() == window, "search focus")
        run(["xdotool", "windowmove", "--sync", window, "30", "190",
             "windowmove", "--sync", target, "1120", "200"])
        run(["xdotool", "type", "*"])
        time.sleep(0.4)
        def drag_over_target():
            run(["xdotool", "mousemove", "--window", window, "70", "105", "mousedown", "1", "sleep", ".12",
                 "mousemove", "--window", window, "110", "106", "sleep", ".2",
                 "mousemove", "--window", window, "160", "108", "sleep", ".08",
                 "mousemove", "--window", target, "100", "78", "sleep", ".15",
                 "mousemove", "--window", target, "110", "79", "sleep", ".08"])

        drag_over_target()
        key("Escape")
        run(["xdotool", "mouseup", "1"])
        time.sleep(.15)
        assert not received.exists()
        assert sample.read_text() == "drag fixture"
        drag_over_target()
        run(["xdotool", "mouseup", "1"])
        wait_for(received.exists, "cross-process file drop")
        assert received.read_text() == "copy\n" + sample.as_uri() + "\nuri=" + sample.as_uri()
        assert sample.read_text() == "drag fixture"
        run(["xdotool", "windowactivate", "--sync", window])
        key("ctrl+q")
        assert owner.wait(5) == 0


if __name__ == "__main__":
    main(*sys.argv[1:])
