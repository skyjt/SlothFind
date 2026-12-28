"""Optional end-to-end check in Xvfb. Only synthetic names reach a local HTML page."""
import contextlib
import os
from pathlib import Path
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from resident_x11 import active_window, child, key, run, visible, wait_for


def main(app, browser):
    with tempfile.TemporaryDirectory() as temp, contextlib.ExitStack() as stack:
        base = Path(temp)
        docs = base / "documents"
        docs.mkdir()
        names = ["a.txt", "b.txt", "c.txt"]
        for name in names:
            (docs / name).write_text("fixture")
        page = base / "receiver.html"
        page.write_text("""<!doctype html><title>DropCheck-0</title>
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'unsafe-inline'">
Drop here
<script>
let n = 0;
window.ondragover = e => { e.preventDefault(); e.dataTransfer.dropEffect = 'copy'; };
window.ondrop = e => {
    e.preventDefault();
    const files = Array.from(e.dataTransfer.files, f => f.name);
    document.title = 'DropCheck-' + (++n) + '-' + files.join(',');
};
</script>""")
        runtime = base / "runtime"
        runtime.mkdir(mode=0o700)
        os.environ.update(XDG_CACHE_HOME=str(base / "cache"), XDG_CONFIG_HOME=str(base / "config"),
                          XDG_RUNTIME_DIR=str(runtime), QT_QPA_PLATFORM="xcb", LC_ALL="C.UTF-8")
        stack.enter_context(child(["openbox"]))
        wait_for(lambda: "window id" in run(["xprop", "-root", "_NET_SUPPORTING_WM_CHECK"]), "WM")
        chrome = stack.enter_context(child([
            browser, "--no-first-run", "--no-default-browser-check", "--disable-background-mode",
            "--disable-background-networking", "--disable-sync", "--ozone-platform=x11",
            "--user-data-dir=" + str(base / "profile"), "--new-window", page.as_uri()
        ]))
        try:
            # A fresh Chrome profile may need longer than a normal UI action to start.
            target = wait_for(lambda: visible("DropCheck-0"), "browser receiver", timeout=30)[0]
        except AssertionError:
            print(run(["xwininfo", "-root", "-tree"])[:3000], flush=True)
            raise
        run(["xdotool", "windowsize", target, "550", "520", "windowmove", target, "1190", "120"])
        owner = stack.enter_context(child([app, "--root", str(docs)]))
        window = wait_for(visible, "file search")[0]
        wait_for(lambda: active_window() == window, "search focus")
        run(["xdotool", "windowmove", window, "30", "140", "type", "*"])
        time.sleep(.7)

        def drop(number, ctrl, expected):
            run(["xdotool", "windowactivate", "--sync", window, "mousemove", "--window",
                 window, "70", "114", "click", "1"])
            key("ctrl+a")
            time.sleep(.5)
            if ctrl:
                run(["xdotool", "keydown", "Control_L"])
            try:
                run(["xdotool", "mousemove", "--window", window, "70", "114", "mousedown", "1",
                     "sleep", ".12", "mousemove", "--window", window, "100", "115",
                     "sleep", ".1", "mousemove", "--window", window, "150", "115",
                     "sleep", ".25", "mousemove", "--window", target, "170", "200",
                     "sleep", ".2", "mousemove", "--window", target, "200", "220",
                     "sleep", ".15", "mouseup", "1"])
            finally:
                if ctrl:
                    run(["xdotool", "keyup", "Control_L"])
            marker = "DropCheck-{}-".format(number)
            try:
                title = wait_for(lambda: visible(marker), "drop " + marker)[0]
            except AssertionError:
                print(run(["xwininfo", "-root", "-tree"])[:4500], flush=True)
                raise
            actual = run(["xdotool", "getwindowname", title])
            print("Ctrl" if ctrl else "Plain", actual, flush=True)
            assert actual.split(" - ")[0] == marker + ",".join(expected), actual

        drop(1, False, names[:1])
        drop(2, True, names)
        drop(3, False, names[:1])
        run(["xdotool", "windowactivate", "--sync", window])
        key("ctrl+q")
        assert owner.wait(5) == 0

        # Close the last window so Chrome finishes writing its temporary profile before cleanup.
        run(["xdotool", "windowactivate", "--sync", target])
        key("ctrl+shift+w")
        chrome.wait(timeout=15)


if __name__ == "__main__":
    main(*sys.argv[1:])
