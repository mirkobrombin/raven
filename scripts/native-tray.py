#!/usr/bin/env python3
"""Check that an icon of the notification area reaches the tray of the Linux desktop, and what the user does there the program.

testdata/native_loader/tray_icon_client.c adds an icon. This script plays the tray on a session bus of its own: it reads the icon as a
StatusNotifierItem, clicks it, opens its menu (com.canonical.dbusmenu) and chooses from it, closes it, clicks twice, and sees it leave.
What the program writes in the icon's tip tells how far it is.

usage: native-tray.py RAVEN CLIENT WORKDIR
"""

from pathlib import Path
import os
import subprocess
import sys
import threading
import time

from gi.repository import Gio, GLib

WATCHER = "org.kde.StatusNotifierWatcher"
ITEM = "org.kde.StatusNotifierItem"
MENU = "com.canonical.dbusmenu"
INTERFACE = f"""<node><interface name="{WATCHER}"><method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method>
</interface></node>"""


class Tray:
    """The watcher that icons register with, and calls to the icon that did."""

    def __init__(self, address):
        flags = Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION
        self.bus = Gio.DBusConnection.new_for_address_sync(address, flags, None, None)
        self.items = []
        node = Gio.DBusNodeInfo.new_for_xml(INTERFACE)
        self.bus.register_object("/StatusNotifierWatcher", node.interfaces[0], self.register, None, None)
        self.request(WATCHER)
        threading.Thread(target=GLib.MainLoop().run, daemon=True).start()

    def register(self, _bus, _sender, _path, _interface, _method, parameters, invocation):
        self.items.append(parameters.unpack()[0])
        invocation.return_value(None)

    def request(self, name):
        self.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
                           GLib.Variant("(su)", (name, 4)), None, 0, 5000, None)

    def call(self, path, interface, method, parameters=None):
        return self.bus.call_sync(self.items[0], path, interface, method, parameters, None, 0, 5000, None).unpack()

    def look(self):
        return self.call("/StatusNotifierItem", "org.freedesktop.DBus.Properties", "GetAll", GLib.Variant("(s)", (ITEM,)))[0]

    def event(self, entry, name):
        self.call("/Menu", MENU, "Event", GLib.Variant("(isvu)", (entry, name, GLib.Variant("i", 0), 0)))


def wait_for(what, ready):
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        if ready():
            return
        time.sleep(0.05)
    raise SystemExit(f"waited in vain for {what}")


def expect(what, found, wanted):
    if found != wanted:
        raise SystemExit(f"{what}: {found!r} instead of {wanted!r}")


def drive(tray):
    wait_for("the icon", lambda: tray.items)
    look = tray.look()
    expect("title", look["Title"], "Raven tray")
    expect("tip", look["ToolTip"][2], "Raven tray")
    expect("menu", look["Menu"], "/Menu")
    (width, height, pixels), = look["IconPixmap"]
    expect("size", (width, height), (16, 16))
    expect("left pixel", bytes(pixels[:4]), b"\xff\xff\x00\x00")
    expect("right pixel's alpha", pixels[15 * 4], 0)
    # The menu is not opened for a tray that reads it as the icon arrives.
    expect("early menu", tray.call("/Menu", MENU, "AboutToShow", GLib.Variant("(i)", (0,))), (False,))
    time.sleep(1.2)
    tray.call("/StatusNotifierItem", ITEM, "Activate", GLib.Variant("(ii)", (10, 20)))
    wait_for("the click", lambda: tray.look()["Title"] == "clicked")

    expect("menu to read again", tray.call("/Menu", MENU, "AboutToShow", GLib.Variant("(i)", (0,))), (True,))
    _, (_, _, entries) = tray.call("/Menu", MENU, "GetLayout", GLib.Variant("(iias)", (0, -1, [])))
    expect("entries", [entry[:2] for entry in entries], [
        (1, {"label": "_Open__it"}),
        (2, {"type": "separator"}),
        (3, {"label": "Quiet & calm", "toggle-type": "checkmark", "toggle-state": 1}),
        (4, {"label": "Not now", "enabled": False}),
        (5, {"label": "More", "children-display": "submenu"}),
    ])
    expect("submenu", entries[4][2], [(6, {"label": "Deep"}, [])])
    # An entry that is grayed chooses nothing, and a tray may tell of the choice after the menu closed.
    tray.event(4, "clicked")
    tray.event(0, "closed")
    tray.event(6, "clicked")
    wait_for("the choice", lambda: tray.look()["Title"] == "chosen")

    tray.call("/Menu", MENU, "AboutToShow", GLib.Variant("(i)", (0,)))
    tray.event(0, "closed")
    wait_for("the closed menu", lambda: tray.look()["Title"] == "closed")
    # The first click is longer ago than a double click takes.
    time.sleep(0.6)
    for _ in range(2):
        tray.call("/StatusNotifierItem", ITEM, "Activate", GLib.Variant("(ii)", (10, 20)))

    def gone():
        owned = tray.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
                                   GLib.Variant("(s)", (tray.items[0],)), None, 0, 5000, None)
        return not owned.unpack()[0]
    wait_for("the icon to leave", gone)


def main():
    raven, client, work = (Path(argument).resolve() for argument in sys.argv[1:4])
    work.mkdir(parents=True, exist_ok=True)
    daemon = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--print-address=1"], stdout=subprocess.PIPE, text=True)
    program = None
    try:
        address = daemon.stdout.readline().strip()
        tray = Tray(address)
        env = os.environ | {"DBUS_SESSION_BUS_ADDRESS": address, "RAVEN_PREFIX": str(work / "prefix")}
        with open(work / "client.log", "w+", encoding="utf-8", errors="replace") as log:
            program = subprocess.Popen([str(raven), "--run-process", "--execution=native", "--timeout-ms=60000", str(client)], env=env,
                                       stdout=log, stderr=subprocess.STDOUT)
            try:
                drive(tray)
                program.wait(timeout=30)
            finally:
                if program.poll() is None:
                    program.terminate()
                    program.wait()
                log.seek(0)
                output = log.read()
                print(output)
        if "Native entry returned 0 " not in output:
            raise SystemExit("the client failed")
        print("The tray showed the icon and its menu")
    finally:
        daemon.terminate()


if __name__ == "__main__":
    main()
