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
        samples = [docs / f"{i:02d}-报告.txt" for i in range(32)]
        for sample in samples:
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
            run(["xdotool", "mousemove", "--window", window, "70", "114", "mousedown", "1", "sleep", ".12",
                 "mousemove", "--window", window, "110", "115", "sleep", ".2",
                 "mousemove", "--window", window, "160", "117", "sleep", ".08",
                 "mousemove", "--window", target, "100", "78", "sleep", ".15",
                 "mousemove", "--window", target, "110", "79", "sleep", ".08"])

        drag_over_target()
        key("Escape")
        run(["xdotool", "mouseup", "1"])
        time.sleep(.15)
        assert not received.exists()

        def check_drop(expected):
            drag_over_target()
            run(["xdotool", "mouseup", "1"])
            wait_for(received.exists, "cross-process file drop")
            urls = [path.as_uri() for path in expected]
            payload = "copy\n" + "\n".join(urls) + "".join("\nuri=" + url for url in urls)
            actual = received.read_text()
            assert actual == payload, (actual, payload)
            received.unlink()
            run(["xdotool", "windowactivate", "--sync", window])

        check_drop(samples[:1])
        # Include selected rows that are scrolled out of view. A plain drag
        # on the first one must not disclose any of the others to the target.
        run(["xdotool", "mousemove", "--window", window, "70", "114", "click", "1"])
        key("ctrl+a")
        time.sleep(.5)
        check_drop(samples[:1])
        key("ctrl+a")
        run(["xdotool", "keydown", "Control_L"])
        try:
            check_drop(samples)
            # Remove an interior row and check both encodings again. Ctrl
            # must not add an unchecked file to the transfer.
            run(["xdotool", "mousemove", "--window", window, "70", "137", "click", "1"])
            check_drop(samples[:1] + samples[2:])
        finally:
            run(["xdotool", "keyup", "Control_L"])
        # A previous Ctrl drag must not opt the next press into batch mode.
        check_drop(samples[:1])
        assert all(path.read_text() == "drag fixture" for path in samples)
        key("ctrl+q")
        assert owner.wait(5) == 0


if __name__ == "__main__":
    main(*sys.argv[1:])
