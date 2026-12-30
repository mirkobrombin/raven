#include "xcb_pens.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace raven {

namespace {

template <typename T> std::unique_ptr<T, decltype(&std::free)> reply(T *value)
{
	return {value, &std::free};
}

double number(const xcb_input_fp3232_t &value)
{
	return value.integral + value.frac / 4294967296.0;
}

std::string lower(std::string text)
{
	for (auto &letter : text)
		if (letter >= 'A' && letter <= 'Z')
			letter = char(letter + 'a' - 'A');
	return text;
}

}

// The atom an axis is labelled with, none when no driver of the server made it.
static xcb_atom_t label_of(xcb_connection_t *connection, const char *name)
{
	const auto atom = reply(xcb_intern_atom_reply(connection, xcb_intern_atom(connection, 1, uint16_t(std::strlen(name)), name), nullptr));
	return atom ? atom->atom : xcb_atom_t(XCB_ATOM_NONE);
}

void XcbPens::start(xcb_connection_t *used, xcb_window_t root)
{
	connection = used;
	struct {
		xcb_input_event_mask_t head;
		uint32_t mask;
	} selection{{XCB_INPUT_DEVICE_ALL, 1}, XCB_INPUT_XI_EVENT_MASK_HIERARCHY};
	xcb_input_xi_select_events(connection, root, 1, &selection.head);
	find();
}

const XcbPens::Pen *XcbPens::pen(uint16_t device) const
{
	const auto found = std::find_if(pens.begin(), pens.end(), [&](const Pen &item) { return item.device == device; });
	return found == pens.end() ? nullptr : &*found;
}

XcbPens::Axis *XcbPens::axis_named(Pen &pen, xcb_atom_t label) const
{
	if (label == XCB_ATOM_NONE)
		return nullptr;
	return label == pressure ? &pen.pressure : label == tilt_x ? &pen.tilt_x : label == tilt_y ? &pen.tilt_y : nullptr;
}

// The number of the tablet a device belongs to. The two ends of a pen are devices of their own, whose names begin with the tablet's.
uint32_t XcbPens::tablet_named(const std::string &name)
{
	const auto plain = lower(name);
	size_t end = name.size();
	for (const char *part : {" stylus", " eraser", " pen"})
		end = std::min(end, plain.find(part));
	const auto tablet = end ? name.substr(0, end) : name;
	auto found = std::find(tablet_names.begin(), tablet_names.end(), tablet);
	if (found == tablet_names.end())
		found = tablet_names.insert(tablet_names.end(), tablet);
	return uint32_t(found - tablet_names.begin()) + 1;
}
