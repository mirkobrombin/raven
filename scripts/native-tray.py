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
