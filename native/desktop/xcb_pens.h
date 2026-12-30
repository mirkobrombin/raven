#pragma once

#include "presentation.h"

#include <xcb/xcb.h>
#include <xcb/xinput.h>

namespace raven {

// The pens of graphics tablets on an X server (XInput 2). The server moves the pointer for them as for a mouse; what is read here comes
// beside that, from the pen's own device: the finer position, the pressure and the tilt.
class XcbPens {
public:
	// Finds the pens, and asks to hear of those that come and go.
	void start(xcb_connection_t *connection, xcb_window_t root);
	void find();
	// Asks for what the pens do over a window.
	void watch(xcb_window_t window) const;
	bool is_pen(uint16_t device) const { return pen(device) != nullptr; }
	// How a pen is after an event of its own, with its position in the event's window; null when the device is no pen.
	std::shared_ptr<PenState> read(const xcb_input_button_press_event_t &event);
	// See DesktopPresentation::tablets.
	const std::vector<std::string> &names() const { return tablet_names; }

private:
	struct Axis {
		uint16_t number = 0;
		double least = 0, most = 0;
		bool present = false;
	};
	struct Pen {
		uint16_t device = 0;
		Axis pressure, tilt_x, tilt_y;
		PenState state;
	};
	const Pen *pen(uint16_t device) const;
	Axis *axis_named(Pen &pen, xcb_atom_t label) const;
	uint32_t tablet_named(const std::string &name);

	xcb_connection_t *connection = nullptr;
	xcb_atom_t pressure = XCB_ATOM_NONE, tilt_x = XCB_ATOM_NONE, tilt_y = XCB_ATOM_NONE;
	std::vector<Pen> pens;
	std::vector<std::string> tablet_names;
};

}
