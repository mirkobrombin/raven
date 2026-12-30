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

void XcbPens::find()
{
	pressure = label_of(connection, "Abs Pressure");
	tilt_x = label_of(connection, "Abs Tilt X");
	tilt_y = label_of(connection, "Abs Tilt Y");
	const auto known = std::exchange(pens, {});
	tablet_names.clear();
	const auto answer = reply(xcb_input_xi_query_device_reply(connection, xcb_input_xi_query_device(connection, XCB_INPUT_DEVICE_ALL), nullptr));
	if (!answer)
		return;
	for (auto info = xcb_input_xi_query_device_infos_iterator(answer.get()); info.rem; xcb_input_xi_device_info_next(&info)) {
		if (!info.data->enabled || info.data->type != XCB_INPUT_DEVICE_TYPE_SLAVE_POINTER)
			continue;
		const std::string name(xcb_input_xi_device_info_name(info.data), size_t(xcb_input_xi_device_info_name_length(info.data)));
		const auto plain = lower(name);
		const auto named = [&](const char *part) { return plain.find(part) != plain.npos; };
		// The tablet's own buttons and the fingers on it are devices with a pressure axis too.
		if (named(" pad") || named("-pad") || named("touch") || named("finger"))
			continue;
		Pen found;
		found.device = info.data->deviceid;
		for (auto part = xcb_input_xi_device_info_classes_iterator(info.data); part.rem; xcb_input_device_class_next(&part)) {
			if (part.data->type != XCB_INPUT_DEVICE_CLASS_TYPE_VALUATOR)
				continue;
			const auto &valuator = *reinterpret_cast<const xcb_input_valuator_class_t *>(part.data);
			if (auto *axis = axis_named(found, valuator.label); axis && valuator.mode == XCB_INPUT_VALUATOR_MODE_ABSOLUTE)
				*axis = {valuator.number, number(valuator.min), number(valuator.max), true};
		}
		if (!found.pressure.present || found.pressure.most <= found.pressure.least)
			continue;
		found.state.tablet = tablet_named(name);
		found.state.tool = found.device;
		found.state.eraser = named("eraser");
		found.state.measures = PenState::has_pressure | (found.tilt_x.present && found.tilt_y.present ? uint32_t(PenState::has_tilt) : 0U);
		if (const auto before = std::find_if(known.begin(), known.end(), [&](const Pen &item) { return item.device == found.device; });
			before != known.end()) {
			found.state.contact = before->state.contact;
			found.state.buttons = before->state.buttons;
		}
		pens.push_back(found);
	}
}

void XcbPens::watch(xcb_window_t window) const
{
	struct Selection {
		xcb_input_event_mask_t head;
		uint32_t mask;
	};
	std::vector<Selection> selections;
	for (const auto &item : pens)
		selections.push_back({{item.device, 1}, XCB_INPUT_XI_EVENT_MASK_BUTTON_PRESS | XCB_INPUT_XI_EVENT_MASK_BUTTON_RELEASE |
			XCB_INPUT_XI_EVENT_MASK_MOTION});
	if (!selections.empty())
		xcb_input_xi_select_events(connection, window, uint16_t(selections.size()), &selections.front().head);
}

std::shared_ptr<PenState> XcbPens::read(const xcb_input_button_press_event_t &event)
{
	const auto found = std::find_if(pens.begin(), pens.end(), [&](const Pen &item) { return item.device == event.sourceid; });
	if (found == pens.end())
		return nullptr;
	auto &state = found->state;
	// The event has the values of the axes its mask names, in their order.
	const auto *mask = xcb_input_button_press_valuator_mask(&event);
	const auto *values = xcb_input_button_press_axisvalues(&event);
	for (uint32_t axis = 0; axis < uint32_t(event.valuators_len) * 32; ++axis) {
		if (!(mask[axis / 32] & (1U << (axis % 32))))
			continue;
		const double value = number(*values++);
		if (axis == found->pressure.number)
			state.pressure = uint32_t(std::lround(std::clamp((value - found->pressure.least) / (found->pressure.most - found->pressure.least), 0.0, 1.0) *
				65535));
		else if (found->tilt_x.present && axis == found->tilt_x.number)
			state.tilt_x = int32_t(std::lround(std::clamp(value, -90.0, 90.0)));
		else if (found->tilt_y.present && axis == found->tilt_y.number)
			state.tilt_y = int32_t(std::lround(std::clamp(value, -90.0, 90.0)));
	}
	// The tip is the first button; those on the side are the second and the third.
	if (event.event_type != XCB_INPUT_MOTION) {
		const bool pressed = event.event_type == XCB_INPUT_BUTTON_PRESS;
		if (event.detail == 1)
			state.contact = pressed;
		else if (event.detail == 2 || event.detail == 3)
			state.buttons = pressed ? state.buttons | 1U << (event.detail - 2) : state.buttons & ~(1U << (event.detail - 2));
	}
	state.in_range = true;
	state.x = event.event_x / 65536.0;
	state.y = event.event_y / 65536.0;
	return std::make_shared<PenState>(state);
}

}
