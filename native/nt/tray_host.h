#pragma once

namespace raven {

// Shows the icons a program puts in the notification area as StatusNotifierItems, which the trays of the Linux desktops show, and their
// menus as the tray draws them. Serves one runtime over its socket (tray_protocol.h) until the runtime closes it; the exit code.
int serve_tray(int socket);

}
