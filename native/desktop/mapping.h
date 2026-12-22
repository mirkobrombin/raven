#pragma once

#include "objects.h"

#include <array>
#include <optional>
#include <vector>

namespace raven {

// An affine transform as XFORM orders it: x' = x m[0] + y m[2] + m[4], y' = x m[1] + y m[3] + m[5].
using Transform = std::array<double, 6>;

Transform multiply(const Transform &first, const Transform &second);
// Nothing when the transform flattens the plane.
std::optional<Transform> inverse(const Transform &transform);
std::array<double, 2> apply(const Transform &transform, double x, double y);

// From page to device units: the window mapped onto the viewport. From logical to device units: the world transform, then that.
Transform page_transform(const DesktopDC &dc);
Transform device_transform(const DesktopDC &dc);

// Brings the state of a context up to its mode, extents, origins and world transform once one of them changed. A mapping that only moves
// goes into the origin of the context and drawing adds it as it goes; one that scales or turns is left out of the origin and marks the
// context as mapped, and the drawing calls convert their coordinates to device units first (see register_mapped_api).
void settle_mapping(DesktopDC &dc);
// Keeps the path of a context on the pixels it was recorded on when the part of the origin that is the mapping's becomes the one given.
void move_path(DesktopDC &dc, int32_t dx, int32_t dy);

// How the drawing code of a context, which adds the origin and nothing else, gets its coordinates from the logical ones: unchanged unless
// the context is mapped, and in device units when it is.
struct DeviceMap {
	explicit DeviceMap(const DesktopDC &dc);
	Transform forward;
	// Whether horizontal and vertical lines stay so.
	bool upright;
	// How many device units a logical unit along x and y is long.
	double scale_x, scale_y;

	std::array<double, 2> exact(double x, double y) const { return apply(forward, x, y); }
	std::array<int32_t, 2> point(double x, double y) const;
	std::array<int32_t, 2> logical(double x, double y) const;
	// The rectangle the corners span, with its edges in order; of a turned one, the box around it.
	DesktopRect box(const DesktopRect &rect) const;
	DesktopRect logical_box(const DesktopRect &rect) const;
	// The four corners of a rectangle in turn.
	std::vector<std::array<double, 2>> corners(const DesktopRect &rect) const;
	// The pixels of a region given in logical units.
	DesktopRegion region(const DesktopRegion &region) const;
	int32_t width(int32_t value) const;
	int32_t height(int32_t value) const;
};

// The font a context draws with: the one selected, in the size and the direction the mapping gives it. Null when there is none. A mapped
// one stays valid until the thread asks for the next.
const DesktopFont *context_font(const DesktopObjects &objects, const DesktopDC &dc);

// SetMapMode: the extents a mode has on a device of this many pixels and millimetres. False for a mode there is not.
struct DeviceSize {
	int32_t pixels_x, pixels_y, millimetres_x, millimetres_y;
};
bool set_map_mode(DesktopDC &dc, uint32_t mode, const DeviceSize &size);
// MM_ISOTROPIC draws both axes at one scale: the larger viewport extent shrinks to it.
void keep_isotropic(DesktopDC &dc, const DeviceSize &size);

}
