#pragma once

#include "cursor_picture.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <span>
#include <string_view>
#include <chrono>
#include <vector>
#include <string>

namespace raven {

// pointer_wheel: message carries the signed wheel delta in 1/120 notches (wparam 1 for the horizontal wheel), x and y the pointer position.
// popup_done: the compositor dismissed a popup (for example by a click outside it).
// pointer_relative: x and y carry the movement of the mouse itself, unaccelerated and not stopped by the screen edges.
// resize: x and y carry the size the host gives the window, wparam 1 when the host shows it maximized.
// A pointer event a pen stands behind carries in lparam what GetMessageExtraInfo answers for it.
// moved: the host shows the window on another output, whose corner x and y are, relative to the primary one's.
enum class DesktopEventKind { message, pointer_motion, pointer_button, keymap, modifiers, keyboard_focus, key, popup_done, resize, pointer_wheel,
	pointer_relative, pointer_leave, composition, moved,
	// Another client copied something; one asks for what this process offered, by the request in wparam, in the form that keymap names.
	selection_changed, selection_request,
	// A pen on a graphics tablet moved, came near or left, or its tip or a button changed: `pen` says how it is now, x and y the pixel.
	pen };

// What an input method of the host composed since it last spoke, in UTF-8: the text it settled, then the text still being composed, with
// the part of it that the cursor covers, in bytes; both are -1 while the cursor is hidden.
struct TextComposition {
	std::string committed,preedit;
	int32_t cursor_begin=-1,cursor_end=-1;
};

// How a pen is held to its tablet. The position is in pixels of the window's frame, with their fractions; pressure goes from 0 to 65535, the
// tilt from -90 to 90 degrees to the right and towards the user, and the rotation clockwise from 0 to 359 degrees.
struct PenState {
	enum : uint32_t { has_pressure=1,has_rotation=2,has_tilt=4 };
	// The tablet and the pen, numbered from 1 as they were first seen, and which of the measures above the pen has.
	uint32_t tablet=0,tool=0,measures=0;
	bool in_range=false,contact=false,eraser=false;
	// The buttons on its side: bit 0 the lower one, bit 1 the upper.
	uint32_t buttons=0;
	double x=0,y=0;
	uint32_t pressure=0,rotation=0;
	int32_t tilt_x=0,tilt_y=0;
};

// Where the program takes text: a host window, and the rectangle of its frame (left, top, right, bottom) that an input method keeps its
// candidates off.
struct TextPlace {
	uint64_t window=0;
	std::array<int32_t,4> area{};
	bool operator==(const TextPlace &) const=default;
};

struct DesktopEvent {
	uint64_t window;
	uint32_t message;
	uint64_t wparam=0,lparam=0;
	DesktopEventKind kind=DesktopEventKind::message;
	int32_t x=0,y=0;
	std::string keymap{};
	std::vector<uint32_t> held_keys{};
	std::shared_ptr<const TextComposition> composition{};
	std::shared_ptr<const PenState> pen{};
};

// The window system the presentation talks to, which decides the surface type a graphics driver is given.
enum class HostPlatform { wayland, xcb };

// A host surface a graphics driver can present into, over a window's client area: on Wayland the display connection and a surface, on X11
// the XCB connection and a child window with its visual.
struct HostSurface {
	void *display = nullptr;
	void *surface = nullptr;
	HostPlatform platform = HostPlatform::wayland;
	uint32_t window = 0, visual = 0;
};

// One of the images of a program that lies in memory other processes can map: the file, where in it the rows start, and their length in
// bytes. Its pixels are 32 bits without alpha.
struct SharedFrame {
	int file = -1;
	uint64_t offset = 0;
	uint32_t stride = 0;
};

// Images the host's window system shows in a surface from the memory they lie in, with no copy.
class SharedFrames {
public:
	virtual ~SharedFrames() = default;
	virtual void show(size_t image) = 0;
	// Whether the window system may still read a shown image, as far as listen() has heard.
	virtual bool held(size_t image) const = 0;
	// Takes in what the window system says, waiting for it at most this long.
	virtual void listen(std::chrono::milliseconds longest) = 0;
};

// What another client of the host copied: the forms it comes in, and a counter that changes with every new selection.
struct SelectionOffer {
	uint64_t counter=0;
	std::set<std::string> forms;
};

struct DesktopPresentation {
	std::function<void(uint64_t,std::string_view,uint32_t,uint32_t,std::span<const uint8_t>)> present;
	std::function<void(uint64_t)> remove;
	std::function<std::vector<DesktopEvent>(std::chrono::milliseconds)> poll;
	// Shows or updates a popup anchored at (x, y) of its parent surface, taking a pointer and keyboard grab.
	std::function<void(uint64_t handle,uint64_t parent,int32_t x,int32_t y,uint32_t width,uint32_t height,std::span<const uint8_t> pixels)> popup;
	// Hands a pointer drag that began on the frame to the compositor: 0 moves the window, 1..10 resize from that edge.
	std::function<void(uint64_t handle,uint32_t action)> interactive;
	// Offers the host's selection in these forms, by their MIME names. A client that takes one makes a selection_request event, which
	// selection_answer answers.
	std::function<void(const std::vector<std::string> &forms)> selection_publish;
	std::function<void(uint64_t request,std::string_view data)> selection_answer;
	// The forms of a selection that another client owns; nothing while there is none, or while this process owns it.
	std::function<std::optional<SelectionOffer>()> selection_offer;
	std::function<std::map<std::string,std::string>(const std::vector<std::string> &forms)> selection_fetch;
	// Returns the surface a driver renders to for the program's window (window), placed over the rectangle (x, y, width, height) of the
	// frame of the host window of its root (handle) while shown, and kept where nothing shows it otherwise, or when that host window does
	// not exist yet: a program makes its swap chain before it shows the window. Every window has a surface of its own. Pointer and
	// keyboard input keep going to the host window. Asking again for the same window moves, resizes, shows or hides the surface it has.
	std::function<std::optional<HostSurface>(uint64_t handle,uint64_t window,int32_t x,int32_t y,uint32_t width,uint32_t height,bool shown)>
		host_surface;
	std::function<void(uint64_t window)> release_host_surface;
	// Keeps the pointer inside the rectangle (left, top, right, bottom) of the window's frame, or holds it still when the rectangle is a
	// point; no rectangle lets it go.
	std::function<void(uint64_t handle,std::optional<std::array<int32_t,4>> rectangle)> confine;
	// Shows or updates a program's own popup window (a menu or a list it draws itself) at (x, y) of the surface of the window that owns it.
	// Windows has no grab: input outside it keeps going where it goes, and the program closes its popup itself.
	std::function<void(uint64_t handle,uint64_t owner,int32_t x,int32_t y,uint32_t width,uint32_t height,std::span<const uint8_t> pixels)>
		owned_popup;
	// The descriptor that becomes readable when events arrive, for a caller that waits on it with others and then polls without
	// waiting; -1 while there is none.
	std::function<int()> descriptor;
	// The display connection also serves contexts created before a window is shown.
	std::function<void *()> host_display;
	// Logical size of the primary output; absent when the backend has no output information.
	std::function<std::optional<std::pair<int32_t,int32_t>>()> screen_size;
	// Requests or leaves maximization while retaining the surface a graphics context renders into.
	std::function<void(uint64_t,bool)> maximize;
	// The pointer over the program's windows: a system cursor by its IDC_ identifier (32512 the arrow), or none for 0; or the picture
	// of a cursor of the program, beside the system cursor to show where it cannot be.
	std::function<void(uint32_t shape,std::shared_ptr<const CursorPicture> picture)> cursor;
	// Shows the pixels of a child window drawn by GDI over the surfaces drivers render to in the host window of its root (handle), at (x,
	// y) of its frame: Windows composes child windows over a parent's swap chain, as the edit box of a pane drawn by Direct2D. No size
	// removes the window's surface. Input keeps going to the host window.
	std::function<void(uint64_t handle,uint64_t window,int32_t x,int32_t y,uint32_t width,uint32_t height,std::span<const uint8_t> pixels,
		size_t stride)> overlay;
	HostPlatform platform = HostPlatform::wayland;
	// Minimizes a top-level window to the host's taskbar, keeping its surface; absent, a minimized window is removed from the screen.
	std::function<void(uint64_t)> minimize;
	// Keeps a top-level window above the top-level window that owns it, as Windows keeps an owned dialog; 0 for no owner. Given before the
	// window's first frame.
	std::function<void(uint64_t handle,uint64_t owner)> transient_for;
	// Shows a top-level window inside a window of another program, the host window system's id of that window (an X11 window), as an
	// editor shows in its host's; 0 shows it on its own again. Given before the window's first frame. Absent where the window system
	// cannot show a window inside another program's.
	std::function<void(uint64_t handle,uint64_t host)> embed;
	// Whether the window's pixels carry premultiplied alpha, as those a layered window hands over do: the compositor blends them over
	// what lies below instead of showing them opaque. Given before the frame.
	std::function<void(uint64_t handle,bool alpha)> translucent;
	// Said before a frame is presented: it differs from the window's last one inside this rectangle alone (left, top, right, bottom),
	// so the rest of it need not be looked at.
	std::function<void(uint64_t handle,std::array<int32_t,4> area)> changed_within;
	// Said before a frame of a maximized window is presented: the part of it in the work area (left, top, right, bottom), which the host
	// shows as the window. A program can place the sizing border of its maximized window past the work area's edges, as Windows does.
	std::function<void(uint64_t handle,std::array<int32_t,4> area)> shown_within;
	// The names of the graphics tablets, in the order of their numbers; empty for one that is gone. Absent where none are known.
	std::function<std::vector<std::string>()> tablets;
	// Whether a poll that waits for nothing would find nothing to take in or do: no event kept for the program, none read or readable
	// from the connection, nothing left to send. Peeks beside the turn ask it under the shared desktop lock, several at once; absent,
	// every peek polls itself.
	std::function<bool()> quiet;
	// Whether events the connection has read wait for the program, asked by any thread and without the desktop lock: a graphics driver
	// presenting reads the same connection, and most of what arrives is for it. It may be asked after the presentation is gone. Absent,
	// whatever arrives is taken to be the program's.
	std::function<bool()> unread;
	// Requests or leaves full screen for a top-level window, as Windows shows one whose rectangle covers the screen unless it is
	// maximized with its caption. Said before the window's frame.
	std::function<void(uint64_t,bool)> full_screen;
	// The size a program gave the screen, or none for its own again. The host's screen keeps its mode: a full-screen window of that size is
	// shown enlarged, and the pointer over it is told in the program's pixels. Absent where the host cannot enlarge a window.
	std::function<void(std::optional<std::pair<int32_t,int32_t>>)> screen_mode;
	// Where the program takes text now, for the input method of the host, or that it takes none. `restart` drops what is being composed.
	// Absent where the host has no input methods.
	std::function<void(const std::optional<TextPlace> &place,bool restart)> text_input;
	// Images of the surface's size to show in it as they lie in memory, with red or blue in their first byte; null where the window system
	// does not take them so. Absent where it takes no such memory.
	std::function<std::unique_ptr<SharedFrames>(const HostSurface &surface,std::span<const SharedFrame> images,uint32_t width,uint32_t height,
		bool red_first)> shared_frames;
	// The least and the greatest width and height the user may give a top-level window: least width, least height, greatest width, greatest
	// height, 0 for none. Absent where the host does not keep a window to them.
	std::function<void(uint64_t handle,std::array<int32_t,4> sizes)> limits;
	// The outputs beside the primary one, as rectangles (left, top, right, bottom) relative to its corner. Absent where only one is known.
	std::function<std::vector<std::array<int32_t,4>>()> other_screens;
	// How the program draws from now on: for pixels of 96 to the inch that the host enlarges as it does for any program that does not know
	// better (0), for the real pixels of the primary output everywhere (1) or for those of the output each window is on (2). Gives the
	// dots per inch of the primary output as the program draws there; positions and sizes are in its pixels after that. Absent where the
	// resolution is not known.
	std::function<uint32_t(uint32_t awareness)> resolution;
	// The dots per inch of the outputs, the primary one first and then as other_screens gives them, for a program that draws for each.
	std::function<std::vector<uint32_t>()> resolutions;
	// At how many dots per inch the frames of a window are drawn from now on, for such a program.
	std::function<void(uint64_t handle,uint32_t dpi)> drawn_at;
	// The output a window is to be full screen on, by its corner relative to the primary one's. Said before full_screen; absent where
	// only one is known.
	std::function<void(uint64_t handle,int32_t x,int32_t y)> full_screen_on;
};

}
