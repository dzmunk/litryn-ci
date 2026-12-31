"""Linux-only bare-input probe driver; real XTEST keys pass through stock IBus.

No browser events or IME commit/preedit signals are manufactured here. Run only on
an isolated nested display. The Node owner restores the original IBus engine.
"""

import ctypes as c
import json
import os
import sys
import time

# A nested X display still shares the desktop IBus service. Refuse mutations
# before connecting to that service unless the operator explicitly opted in.
if (
    len(sys.argv) > 1
    and sys.argv[1] in ("engine", "keys")
    and os.environ.get("LITRYN_ALLOW_DESKTOP_IME") != "1"
):
    raise SystemExit(
        "BLOCKED: desktop IME tests require explicit operator consent and LITRYN_ALLOW_DESKTOP_IME=1"
    )

import gi

gi.require_version("IBus", "1.0")
from gi.repository import IBus

IBus.init()
bus = IBus.Bus.new()
if not bus.is_connected():
    raise RuntimeError("IBus session unavailable")
if sys.argv[1] == "info":
    print(
        json.dumps(
            {
                "engine": bus.get_global_engine().get_name(),
                "address": IBus.get_address(),
                "version": f"{IBus.MAJOR_VERSION}.{IBus.MINOR_VERSION}.{IBus.MICRO_VERSION}",
            }
        )
    )
    sys.exit(0)
if sys.argv[1] == "engine":
    if not bus.set_global_engine(sys.argv[2]):
        raise RuntimeError("IBus engine activation refused")
    if bus.get_global_engine().get_name() != sys.argv[2]:
        raise RuntimeError("IBus engine activation did not persist")
    sys.exit(0)
if sys.argv[1] not in ("keys", "focus") or len(sys.argv) < 4:
    raise RuntimeError("Expected keys TITLE ENGINE KEYSYM...")

x = c.CDLL("libX11.so.6")
t = c.CDLL("libXtst.so.6")
x.XOpenDisplay.argtypes = [c.c_char_p]
x.XOpenDisplay.restype = c.c_void_p
x.XCloseDisplay.argtypes = [c.c_void_p]
x.XDefaultRootWindow.argtypes = [c.c_void_p]
x.XDefaultRootWindow.restype = c.c_ulong
x.XGetInputFocus.argtypes = [c.c_void_p, c.POINTER(c.c_ulong), c.POINTER(c.c_int)]
x.XQueryTree.argtypes = [
    c.c_void_p,
    c.c_ulong,
    c.POINTER(c.c_ulong),
    c.POINTER(c.c_ulong),
    c.POINTER(c.POINTER(c.c_ulong)),
    c.POINTER(c.c_uint),
]
x.XSetInputFocus.argtypes = [c.c_void_p, c.c_ulong, c.c_int, c.c_ulong]
x.XRaiseWindow.argtypes = [c.c_void_p, c.c_ulong]
x.XInternAtom.argtypes = [c.c_void_p, c.c_char_p, c.c_int]
x.XInternAtom.restype = c.c_ulong
x.XGetWindowProperty.argtypes = [
    c.c_void_p,
    c.c_ulong,
    c.c_ulong,
    c.c_long,
    c.c_long,
    c.c_int,
    c.c_ulong,
    c.POINTER(c.c_ulong),
    c.POINTER(c.c_int),
    c.POINTER(c.c_ulong),
    c.POINTER(c.c_ulong),
    c.POINTER(c.POINTER(c.c_ubyte)),
]
x.XStringToKeysym.argtypes = [c.c_char_p]
x.XStringToKeysym.restype = c.c_ulong
x.XKeysymToKeycode.argtypes = [c.c_void_p, c.c_ulong]
x.XKeysymToKeycode.restype = c.c_uint
x.XFlush.argtypes = [c.c_void_p]
x.XFree.argtypes = [c.c_void_p]
t.XTestFakeKeyEvent.argtypes = [c.c_void_p, c.c_uint, c.c_int, c.c_ulong]

display = x.XOpenDisplay(None)
if not display:
    raise RuntimeError("No nested X display")
try:

    def title(window):
        kind = c.c_ulong()
        form = c.c_int()
        count = c.c_ulong()
        remaining = c.c_ulong()
        data = c.POINTER(c.c_ubyte)()
        x.XGetWindowProperty(
            display,
            window,
            x.XInternAtom(display, b"_NET_WM_NAME", 0),
            0,
            256,
            0,
            0,
            c.byref(kind),
            c.byref(form),
            c.byref(count),
            c.byref(remaining),
            c.byref(data),
        )
        value = c.string_at(data, count.value) if data and form.value == 8 else b""
        if data:
            x.XFree(data)
        return value

    matches = []
    visits = 0

    def find(window, depth):
        global visits
        visits += 1
        if visits > 1024:
            raise RuntimeError("Unexpected window count on isolated display")
        if title(window).startswith(sys.argv[2].encode()):
            matches.append(window)
            return
        if not depth:
            return
        root = c.c_ulong()
        parent = c.c_ulong()
        children = c.POINTER(c.c_ulong)()
        count = c.c_uint()
        x.XQueryTree(
            display, window, c.byref(root), c.byref(parent), c.byref(children), c.byref(count)
        )
        try:
            for i in range(count.value):
                find(children[i], depth - 1)
        finally:
            if children:
                x.XFree(children)

    find(x.XDefaultRootWindow(display), 3)
    if len(matches) != 1:
        raise RuntimeError("Expected exactly one probe window")
    window = matches[0]
    if sys.argv[1] == "focus":
        x.XRaiseWindow(display, window)
        x.XSetInputFocus(display, window, 2, 0)
        x.XFlush(display)
        time.sleep(0.2)  # Test gesture pacing, never a completion inference.
    if sys.argv[1] == "keys" and bus.get_global_engine().get_name() != sys.argv[3]:
        if not bus.set_global_engine(sys.argv[3]):
            raise RuntimeError("IBus engine activation refused")
    time.sleep(0.2)
    if sys.argv[1] == "focus":
        x.XTranslateCoordinates.argtypes = [
            c.c_void_p,
            c.c_ulong,
            c.c_ulong,
            c.c_int,
            c.c_int,
            c.POINTER(c.c_int),
            c.POINTER(c.c_int),
            c.POINTER(c.c_ulong),
        ]
        t.XTestFakeMotionEvent.argtypes = [c.c_void_p, c.c_int, c.c_int, c.c_int, c.c_ulong]
        t.XTestFakeButtonEvent.argtypes = [c.c_void_p, c.c_uint, c.c_int, c.c_ulong]
        xpos = c.c_int()
        ypos = c.c_int()
        child = c.c_ulong()
        x.XTranslateCoordinates(
            display,
            window,
            x.XDefaultRootWindow(display),
            100,
            180,
            c.byref(xpos),
            c.byref(ypos),
            c.byref(child),
        )
        t.XTestFakeMotionEvent(display, -1, xpos.value, ypos.value, 0)
        for down in (1, 0):
            t.XTestFakeButtonEvent(display, 1, down, 0)
        x.XFlush(display)
        time.sleep(0.2)
    for key in sys.argv[4:]:
        focused = c.c_ulong()
        revert = c.c_int()
        x.XGetInputFocus(display, c.byref(focused), c.byref(revert))
        if focused.value != window:
            raise RuntimeError("Probe lost OS window focus")
        code = x.XKeysymToKeycode(display, x.XStringToKeysym(key.encode()))
        if not code:
            raise RuntimeError("Unsupported key symbol")
        for down in (1, 0):
            if not t.XTestFakeKeyEvent(display, code, down, 0):
                raise RuntimeError("XTEST key injection refused")
            x.XFlush(display)
            time.sleep(0.04)
        time.sleep(0.15)
finally:
    x.XCloseDisplay(display)
