"""Exercise the installed application's desktop entry points in a private X11 session."""
import contextlib
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


def run(args, **kwargs):
    return subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=7,
                          check=True, **kwargs).stdout.decode().strip()


def wait_for(check, what, timeout=5):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        value = check()
        if value:
            return value
        time.sleep(0.04)
    raise AssertionError(what)


def visible(pattern="^SlothFind ·"):
    found = subprocess.run(["xdotool", "search", "--onlyvisible", "--name", pattern],
                           stdout=subprocess.PIPE, check=False)
    return found.stdout.decode().split()

def active_window():
    result = subprocess.run(["xdotool", "getactivewindow"], stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, timeout=3)
    return result.stdout.decode().strip()


def key(keys):
    run(["xdotool", "key", keys])


def clipboard_text():
    result = subprocess.run(["xclip", "-selection", "clipboard", "-o"], stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, timeout=3)
    return result.stdout.decode() if result.returncode == 0 else ""


@contextlib.contextmanager
def child(args):
    proc = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=sys.stderr)
    try:
        yield proc
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


@contextlib.contextmanager
def x_display():
    x = ctypes.CDLL("libX11.so.6")
    ptr, ulong, integer = ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int
    for name, restype, argtypes in (
            ("XOpenDisplay", ptr, [ctypes.c_char_p]), ("XDefaultRootWindow", ulong, [ptr]),
            ("XInternAtom", ulong, [ptr, ctypes.c_char_p, integer]),
            ("XGetSelectionOwner", ulong, [ptr, ulong]),
            ("XKeysymToKeycode", ctypes.c_ubyte, [ptr, ulong]),
            ("XGrabKey", integer, [ptr, integer, ctypes.c_uint, ulong, integer, integer, integer]),
            ("XSync", integer, [ptr, integer]), ("XCloseDisplay", integer, [ptr])):
        fn = getattr(x, name)
        fn.restype, fn.argtypes = restype, argtypes
    display = x.XOpenDisplay(None)
    assert display
    try:
        yield x, display
    finally:
        x.XCloseDisplay(display)


@contextlib.contextmanager
def reserved_shortcut():
    # This second X11 client owns Super+Space only for the conflict scenario.
    with x_display() as (x, display):
        x.XGrabKey(display, x.XKeysymToKeycode(display, 0x20), 1 << 6,
                   x.XDefaultRootWindow(display), 0, 1, 1)
        x.XSync(display, 0)
        yield


def geometry(win):
    data = run(["xdotool", "getwindowgeometry", "--shell", win])
    fields = dict(row.split("=", 1) for row in data.splitlines() if "=" in row)
    return tuple(int(fields[key]) for key in ("X", "Y", "WIDTH", "HEIGHT"))


def check_titlebar(win, app):
    def drag(x, y):
        run(["xdotool", "mousemove", "--window", win, str(x), str(y),
             "mousedown", "1", "sleep", ".08", "mousemove_relative", "--", "14", "10",
             "sleep", ".12", "mousemove_relative", "--", "36", "24", "sleep", ".12", "mouseup", "1"])

    def click(x, twice=False):
        run(["xdotool", "mousemove", "--window", win, str(x), "17",
             "click", "--repeat", "2" if twice else "1", "--delay", "80", "1"])

    def maximized():
        return "MAXIMIZED_VERT" in run(["xprop", "-id", win, "_NET_WM_STATE"])

    def reopen():
        run([app, "--show"])
        wait_for(lambda: visible() == [win] and active_window() == win, "restore the same window")

    # Openbox advertises _NET_WM_MOVERESIZE. A second title bar would add a top inset.
    frame = run(["xprop", "-id", win, "_NET_FRAME_EXTENTS"])
    assert frame.endswith("0, 0, 0, 0"), frame
    x, y, w, h = geometry(win)
    drag(w // 2, 17)
    wait_for(lambda: geometry(win)[0] > x and geometry(win)[1] > y, "title drag")
    drag(w - 2, h - 2)
    wait_for(lambda: geometry(win)[2] > w and geometry(win)[3] > h, "corner resize")
    restored = geometry(win)
    click(restored[2] // 2, twice=True)
    wait_for(maximized, "double click to maximize")
    wait_for(lambda: geometry(win)[2] > restored[2], "maximized geometry")
    click(geometry(win)[2] - 58)
    wait_for(lambda: not maximized() and geometry(win) == restored, "restore button")
    click(restored[2] - 94)
    wait_for(lambda: not visible(), "minimize button")
    reopen()
    click(restored[2] - 22)
    wait_for(lambda: not visible(), "close button should hide")
    reopen()


def main(app):
    with tempfile.TemporaryDirectory() as temporary, contextlib.ExitStack() as stack:
        base = Path(temporary)
        runtime = base / "runtime"
        runtime.mkdir(mode=0o700)
        os.environ.update(XDG_CACHE_HOME=str(base / "cache"), XDG_RUNTIME_DIR=str(runtime), XDG_CONFIG_HOME=str(base / "config"),
                          XDG_SESSION_TYPE="x11", QT_QPA_PLATFORM="xcb", LC_ALL="C.UTF-8")
        root = base / "office"
        root.mkdir()
        (root / "report.txt").write_text("sample")
        other = base / "other"
        other.mkdir()
        (other / "forwarded.txt").write_text("second scope")
        stack.enter_context(child(["openbox"]))
        wait_for(lambda: "window id" in run(["xprop", "-root", "_NET_SUPPORTING_WM_CHECK"]), "WM start")
        if shutil.which("stalonetray"):
            stack.enter_context(child(["stalonetray", "--geometry", "1x1-0+0", "--no-shrink"]))
            with x_display() as (x, display):
                selection = x.XInternAtom(display, b"_NET_SYSTEM_TRAY_S0", 0)
                wait_for(lambda: x.XGetSelectionOwner(display, selection), "system tray ownership")
        stack.enter_context(child(["xmessage", "-name", "SF-Foreign", "-title", "SF-Foreign", "focus"]))
        foreign = wait_for(lambda: visible("^SF-Foreign$"), "foreign window")[0]
        owner = stack.enter_context(child([app, "--background", "--root", str(root)]))
        def owns_lock(pid):
            return any(f.read_text().splitlines()[:1] == [str(pid)] for f in runtime.glob("*.lock"))
        wait_for(lambda: owns_lock(owner.pid), "first instance lock")
        run([app, "--background"])
        assert not visible(), "background startup opened the main window"
        run(["xdotool", "windowactivate", "--sync", foreign])
        key("Super_L+space")
        mainwin = wait_for(visible, "default global shortcut")[0]
        wait_for(lambda: active_window() == mainwin, "foreground activation")
        check_titlebar(mainwin, app)
        run(["xdotool", "type", "report"])
        key("alt+F4")
        wait_for(lambda: not visible(), "window manager close did not hide")
        assert owner.poll() is None
        if shutil.which("stalonetray"):
            tray_window = wait_for(lambda: visible("^stalonetray$"), "docked tray window")[0]
            run(["xdotool", "mousemove", "--window", tray_window, "10", "10", "click", "1"])
            wait_for(lambda: visible() == [mainwin], "tray click did not reopen")
            key("ctrl+w")
            wait_for(lambda: not visible(), "close after tray click")
        key("Caps_Lock")
        key("Num_Lock")
        key("Super_L+space")
        wait_for(lambda: visible() == [mainwin], "global shortcut with keyboard locks")
        key("Num_Lock")
        key("Caps_Lock")
        key("ctrl+c")
        wait_for(lambda: clipboard_text() == "report",
                 "reopen did not select the search text")
        run([app, "--toggle"])
        wait_for(lambda: not visible(), "toggle did not hide active window")
        env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS="unix:path=" + str(base / "absent-bus"))
        run([app, "--show", "--root", str(other)], env=env)
        wait_for(lambda: visible() == [mainwin], "local-socket activation")
        run(["xdotool", "type", "forwarded"])
        time.sleep(0.15)
        key("Return")
        key("ctrl+shift+c")
        wait_for(lambda: clipboard_text() == str(other / "forwarded.txt"),
                 "forwarded root was not used")
        key("ctrl+w")
        wait_for(lambda: not visible(), "Ctrl+W")
        alternate_runtime = base / "launcher-runtime"
        alternate_runtime.mkdir(mode=0o700)
        run([app, "--show"], env=dict(os.environ, XDG_RUNTIME_DIR=str(alternate_runtime)))
        wait_for(lambda: visible() == [mainwin], "same D-Bus session from another runtime directory")
        key("ctrl+w")
        wait_for(lambda: not visible(), "hide before simultaneous launchers")
        with contextlib.ExitStack() as launchers:
            peers = [launchers.enter_context(child([app, "--show"])) for _ in range(5)]
            assert all(p.wait(6) == 0 for p in peers)
        assert visible() == [mainwin] and owns_lock(owner.pid)
        key("ctrl+q")
        assert owner.wait(5) == 0
        with reserved_shortcut():
            blocked = stack.enter_context(child([app, "--background", "--root", str(root)]))
            wait_for(lambda: owns_lock(blocked.pid), "restart after explicit quit")
            run([app, "--background"])
            key("Super_L+space")
            time.sleep(0.2)
            assert not visible() and blocked.poll() is None, "occupied shortcut was stolen"
            run([app, "--show"])
            wait_for(visible, "launcher recovery after shortcut conflict")
            key("ctrl+q")
            assert blocked.wait(5) == 0
        config = base / "config" / "slothfind" / "slothfind.ini"
        config.parent.mkdir(parents=True, exist_ok=True)
        config.write_text("[General]\nglobalShortcut=Ctrl+Alt+J\nhideOnClose=false\n")
        changed = stack.enter_context(child([app, "--background", "--root", str(root)]))
        wait_for(lambda: owns_lock(changed.pid), "custom shortcut startup")
        run([app, "--background"])
        key("Super_L+space")
        time.sleep(0.15)
        assert not visible(), "old shortcut still active after changing preferences"
        key("ctrl+alt+j")
        changedwin = wait_for(visible, "saved alternative shortcut did not raise window")[0]
        # The same close button must exit when hiding on close is disabled.
        run(["xdotool", "mousemove", "--window", changedwin,
             str(geometry(changedwin)[2] - 18), "17", "click", "1"])
        assert changed.wait(5) == 0
        # The native title bar can also be explicitly requested on X11.
        native = stack.enter_context(child(["env", "SLOTHFIND_NATIVE_TITLEBAR=1", app,
                                            "--root", str(root)]))
        win = wait_for(visible, "native title bar")[0]
        wait_for(lambda: active_window() == win, "native window focus")
        extents = run(["xprop", "-id", win, "_NET_FRAME_EXTENTS"])
        assert int(extents.split("=")[1].split(",")[2]) > 0, extents
        key("ctrl+q")
        assert native.wait(5) == 0
        print("X11 window controls, native fallback, shortcut, locked modifiers, focus, tray, single instance, IPC fallback, conflict and custom binding passed")


if __name__ == "__main__":
    main(sys.argv[1])
