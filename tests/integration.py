#!/usr/bin/env python3
"""Exercise the real X11 prompt with disposable Assuan and Git signing data."""
import ctypes
import os
import pathlib
import select
import struct
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from urllib.parse import unquote_to_bytes

BINARY = pathlib.Path(sys.argv[1]).resolve()


def run(*args, **kwargs):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, timeout=20, **kwargs)


def focused_geometry(process, previous_height=0):
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise AssertionError(f"Process exited before prompting ({process.returncode})")
        windows = subprocess.run(["xdotool", "search", "--onlyvisible", "--class", "Pinpass"],
                                 capture_output=True).stdout.splitlines()
        focus = subprocess.run(["xdotool", "getwindowfocus"], capture_output=True).stdout.strip()
        if focus in windows:
            geometry = subprocess.run(["xdotool", "getwindowgeometry", "--shell", focus],
                                      capture_output=True)
            fields = dict(row.split(b"=", 1) for row in geometry.stdout.splitlines())
            if int(fields.get(b"HEIGHT", 0)) > previous_height:
                return focus, int(fields[b"WIDTH"]), int(fields[b"HEIGHT"])
        time.sleep(0.025)
    raise AssertionError("Pinpass did not get X11 focus")


def focused_window(process, previous_height=0):
    return focused_geometry(process, previous_height)[2]


def key(*keys):
    run("xdotool", "key", "--clearmodifiers", *keys)


def type_text(text):
    run("xdotool", "type", "--clearmodifiers", "--delay", "15", "--", text)


@contextmanager
def clipboard(text):
    command = ["xclip", "-selection", "clipboard", "-target", "UTF8_STRING"]
    with subprocess.Popen([*command, "-quiet"],
                          stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL) as owner:
        try:
            owner.stdin.write(text)
            owner.stdin.close()
            deadline = time.monotonic() + 2
            while time.monotonic() < deadline:
                probe = subprocess.run([*command, "-out"],
                                       capture_output=True, timeout=2)
                if probe.returncode == 0 and probe.stdout == text:
                    break
                time.sleep(0.025)
            else:
                raise AssertionError("Clipboard owner did not serve test data")
            yield
        finally:
            owner.terminate()


def line(process):
    assert select.select([process.stdout], [], [], 10)[0], "Missing protocol response"
    value = process.stdout.readline()
    assert value.endswith(b"\n"), value
    return value.rstrip(b"\n")


def send(process, command, expected=b"OK"):
    process.stdin.write(command + b"\n")
    reply = line(process)
    assert reply.startswith(expected), (command, reply)
    return reply


def get_data(helper):
    result = b""
    while (reply := line(helper)).startswith(b"D "):
        result += unquote_to_bytes(reply[2:])
    assert reply == b"OK", reply
    return result


@contextmanager
def xsettings_dpi(dpi):
    x11 = ctypes.CDLL("libX11.so.6")
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XDefaultRootWindow.restype = x11.XInternAtom.restype = ctypes.c_ulong
    display = ctypes.c_void_p(x11.XOpenDisplay(None))
    assert display, "Could not open the test display"
    root = ctypes.c_ulong(x11.XDefaultRootWindow(display))
    selection = ctypes.c_ulong(x11.XInternAtom(display, b"_XSETTINGS_S0", 0))
    property_atom = ctypes.c_ulong(x11.XInternAtom(display, b"_XSETTINGS_SETTINGS", 0))
    # A big-endian settings property with one fixed-point DPI integer.
    data = struct.pack(">B3xIIBxH8sIi", 1, 1, 1, 0, 7, b"Xft/DPI", 1, int(dpi * 1024))
    try:
        x11.XChangeProperty(display, root, property_atom, property_atom, 8, 0, data, len(data))
        x11.XSetSelectionOwner(display, selection, root, ctypes.c_ulong(0))
        x11.XSync(display, 0)
        yield
    finally:
        x11.XSetSelectionOwner(display, selection, ctypes.c_ulong(0), ctypes.c_ulong(0))
        x11.XDeleteProperty(display, root, property_atom)
        x11.XCloseDisplay(display)


def dpi_scaling():
    screen_width, screen_height = map(int, run("xdotool", "getdisplaygeometry").stdout.split())
    with subprocess.Popen([BINARY], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, bufsize=0) as helper:
        assert line(helper).startswith(b"OK")

        def confirm(expected_width, scale):
            helper.stdin.write(b"CONFIRM\n")
            window, width, height = focused_geometry(helper)
            assert width == expected_width, (width, expected_width)
            assert height <= screen_height - 24, (height, screen_height)
            run("xdotool", "mousemove", "--window", window,
                str(width - round(50 * scale)), str(height - round(42 * scale)), "click", "1")
            assert line(helper) == b"OK", "Click did not confirm the scaled prompt"
            return height

        try:
            run("xrdb", "-remove")
            normal_height = confirm(480, 1)
            run("xrdb", "-load", input=b"Xft.dpi: 132.5\n")
            fractional_height = confirm(663, 132.5 / 96)
            assert abs(fractional_height - normal_height * 132.5 / 96) <= 4
            with xsettings_dpi(192):
                double_height = confirm(960, 2)
                assert abs(double_height - normal_height * 2) <= 4
            with xsettings_dpi(-1):
                confirm(663, 132.5 / 96)
            run("xrdb", "-load", input=b"Xft.dpi: nan\n")
            assert confirm(480, 1) == normal_height
            run("xrdb", "-load", input=b"Xft.dpi: 384\n")
            max_width = screen_width - 24
            if max_width >= 1920:
                quadruple_height = confirm(1920, 4)
                assert abs(quadruple_height - normal_height * 4) <= 6
            else:
                confirm(max_width, max_width / 320)
            send(helper, b"BYE")
            assert helper.wait(timeout=5) == 0
        finally:
            run("xrdb", "-remove")


def editing(helper):
    helper.stdin.write(b"GETPIN\n")
    focused_window(helper)
    type_text("replace me")
    key("ctrl+a")
    type_text("abc")
    key("Home", "Right", "Delete")
    type_text("X")
    key("End", "shift+Left", "Left", "shift+End", "BackSpace", "Return")
    assert get_data(helper) == b"aX"

    helper.stdin.write(b"GETPIN\n")
    focused_window(helper)
    type_text("left middle right")
    key("ctrl+Left", "ctrl+Left", "ctrl+shift+Right")
    with clipboard(b"center"):
        key("shift+Insert", "End", "ctrl+BackSpace", "Home", "ctrl+Delete")
        type_text("LEFT")
        key("Return")
        assert get_data(helper) == b"LEFT center "

    helper.stdin.write(b"GETPIN\n")
    focused_window(helper)
    with clipboard("Ae\u0301👩‍💻B".encode()):
        key("ctrl+v", "Left", "BackSpace", "Left", "Delete")
        type_text("X")
        key("Return")
        assert get_data(helper) == b"AXB"

    helper.stdin.write(b"GETPIN\n")
    focused_window(helper)
    with clipboard(b"a" * 8191):
        key("ctrl+v", "shift+Left")
        type_text("X")
        key("Return")
        assert get_data(helper) == b"a" * 8190 + b"X"

    helper.stdin.write(b"GETPIN\n")
    focused_window(helper)
    type_text("keep replace")
    key("ctrl+shift+Left")
    with clipboard(b"wrong\nline"):
        key("ctrl+v", "ctrl+c", "ctrl+x")
        assert run("xclip", "-selection", "clipboard", "-out").stdout == b"wrong\nline"
        type_text("new")
        key("Return")
        assert get_data(helper) == b"keep new"


def protocol():
    with subprocess.Popen([BINARY], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, bufsize=0) as helper:
        assert line(helper).startswith(b"OK")
        assert send(helper, b"GETINFO flavor", b"D ") == b"D pinpass:x11"
        assert line(helper) == b"OK"
        send(helper, b"OPTION unsupported=1", b"ERR 83886254")
        send(helper, b"unknown", b"ERR 83886355")
        send(helper, b"SETDESC x%00", b"ERR 83886360")
        send(helper, b"SETDESC " + b"x" * 1001, b"ERR 83886147")
        send(helper, b"OPTION no-grab")
        send(helper, b"SETDESC Test%0AOnly synthetic values are entered.")
        send(helper, b"SETTITLE Assuan test")
        send(helper, b"SETPROMPT Passphrase")
        helper.stdin.write(b"GETPIN\n")
        focused_window(helper)
        type_text("old")
        key("ctrl+u")
        type_text("hey % cafx")
        key("BackSpace")
        key("eacute")
        key("Return")
        assert (entered := get_data(helper)) == "hey % café".encode(), entered
        for text, expected in (
            ("café % 🔑".encode(), "prefix café % 🔑".encode()),
            (b"wrong\nline", b"prefix "),
            (b"a" * 8192, b"prefix "),
        ):
            with clipboard(text):
                helper.stdin.write(b"GETPIN\n")
                focused_window(helper)
                type_text("prefix ")
                key("ctrl+v", "Return")
                assert (entered := get_data(helper)) == expected, (len(text), entered[:50])
        editing(helper)
        send(helper, b"RESET")
        send(helper, b"SETREPEAT Repeat")
        helper.stdin.write(b"GETPIN\n")
        focused_window(helper)
        type_text("match me")
        key("Return")
        type_text("wrong")
        key("Return")
        type_text("replace me")
        with clipboard(b"match me"):
            key("ctrl+a", "ctrl+v", "Return")
            assert line(helper) == b"S PIN_REPEATED"
            assert get_data(helper) == b"match me"
        send(helper, b"SETNOTOK Deny")
        helper.stdin.write(b"CONFIRM\n")
        focused_window(helper)
        key("Tab", "Return")
        assert line(helper).startswith(b"ERR 83886194")
        helper.stdin.write(b"MESSAGE\n")
        focused_window(helper)
        key("Escape")
        assert line(helper) == b"OK"
        helper.stdin.write(b"GETPIN\n")
        focused_window(helper)
        key("Escape")
        assert line(helper).startswith(b"ERR 83886179")
        send(helper, b"SETTIMEOUT 1")
        started = time.monotonic()
        helper.stdin.write(b"GETPIN\n")
        focused_window(helper)
        assert line(helper).startswith(b"ERR 83886142")
        assert time.monotonic() - started >= 0.9, "Caret blink shortened the inactivity timeout"
        send(helper, b"BYE")
        assert helper.wait(timeout=5) == 0


def signing(root, env):
    identity = "Pinpass Test <pinpass@example.invalid>"
    passphrase = "disposable test only"
    repo = root / "git"
    repo.mkdir()
    run("gpg", "--batch", "--pinentry-mode", "loopback", "--passphrase", passphrase,
        "--quick-generate-key", identity, "ed25519", "sign", "1d", env=env)
    run("gpgconf", "--kill", "gpg-agent", env=env)
    run("git", "init", "-q", repo, env=env)
    with subprocess.Popen(
        ["git", "-c", "user.name=Pinpass Test", "-c", "user.email=pinpass@example.invalid",
         "-c", "gpg.format=openpgp", "-c", "gpg.program=gpg", "-c",
         "user.signingkey=pinpass@example.invalid", "commit", "-S", "--allow-empty",
         "-m", "Disposable signed commit"],
        cwd=repo, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    ) as process:
        try:
            first = focused_window(process)
            type_text("wrong on purpose")
            key("Return")
            focused_window(process, previous_height=first)
            type_text(passphrase)
            key("Return")
            _, errors = process.communicate(timeout=15)
            assert process.returncode == 0, errors.decode()
        finally:
            if process.poll() is None:
                process.kill()
    run("git", "-C", repo, "verify-commit", "HEAD", env=env)


with tempfile.TemporaryDirectory(prefix="pinpass-test-", dir="/tmp") as temp:
    root = pathlib.Path(temp)
    home = root / "gnupg"
    home.mkdir(mode=0o700)
    (home / "gpg-agent.conf").write_text(f"pinentry-program {BINARY}\nno-allow-external-cache\n")
    env = os.environ.copy()
    env.update(GNUPGHOME=str(home), GIT_CONFIG_GLOBAL="/dev/null", GIT_CONFIG_NOSYSTEM="1",
               XDG_CONFIG_HOME=str(root / "config"))
    os.environ["XDG_CONFIG_HOME"] = env["XDG_CONFIG_HOME"]
    try:
        run(BINARY, "--doctor")
        run("xmodmap", "-e", "keycode 135 = eacute")
        dpi_scaling()
        protocol()
        signing(root, env)
        print("X11 DPI scaling, Assuan, and disposable Git signing passed")
    finally:
        run("gpgconf", "--kill", "gpg-agent", env=env)
