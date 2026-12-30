#pragma once

#include "graphics/icon_bitmap.h"
#include "graphics/icon_group.h"
#include "cursor_picture.h"
#include "region.h"
#include "shared_pixels.h"
#include "nonclient.h"
#include "colors.h"
#include "desktop_hold.h"
#include "menu.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <shared_mutex>
#include <stdexcept>
#include <array>
#include <chrono>
#include <functional>
#include <span>
#include <memory>
#include <optional>
#ifdef RAVEN_SKIA
#include "graphics/text.h"
#endif

#include <map>
#include <set>
#include <variant>
#include <string>
#include <string_view>

namespace raven {

struct DesktopIcon {
	IconBitmap image;
	bool monochrome;
	bool shared;
	// A cursor's hot spot, the point that follows the mouse; an icon's is its centre.
	bool cursor = false;
	uint32_t hotspot_x = 0, hotspot_y = 0;
	// The IDC_ identifier of the system cursor this is or was copied from, which the host shows in its own shape.
	uint32_t system = 0;
	// The pictures of an animated cursor; the image is the first of them.
	std::shared_ptr<const CursorPicture> animation{};
};

struct DesktopBitmap {
	uint32_t width;
	uint32_t height;
	uint32_t depth;
	// Top-down DDB rows: word-aligned monochrome bits or straight-alpha BGRA32.
	std::vector<uint8_t> bits;
	uint64_t address = 0;
	bool top_down = true;
	bool stock = false;
	// Guest-backed window storage does not imply a public DIB section.
	bool dib_section = false;
	// Host view of the guest-visible pixels; guest-backed bitmaps always carry one.
	std::shared_ptr<SharedPixels> shared{};
	// DIB sections keep the format their creator asked for: bytes per row, and the color table of indexed depths (COLORREF).
	uint32_t stride = 0;
	std::vector<uint32_t> palette{};
	// The channel masks of a BI_BITFIELDS section, as its creator gave them.
	std::array<uint32_t,3> masks{};
	// The physical size a program records with SetBitmapDimensionEx, in 0.1 mm; GDI keeps it and never uses it.
	int32_t dimension_x = 0, dimension_y = 0;
	// It lies on the clipboard, which deletes it: a program that does so changes nothing (RavenClipboardHold).
	bool held = false;
	std::span<uint8_t> pixels() { return shared ? std::span<uint8_t>(shared->data(), shared->size()) : std::span<uint8_t>(bits); }
	std::span<const uint8_t> pixels() const { return shared ? std::span<const uint8_t>(shared->data(), shared->size()) : std::span<const uint8_t>(bits); }
};

// A logical palette: its entries as COLORREF, in the program's order.
struct DesktopPalette {
	std::vector<uint32_t> entries{};
	bool held = false;
};

// A metafile that is not being recorded: the bytes its file has, enhanced or of 16-bit Windows.
struct DesktopMetafile {
	bool enhanced=true;
	std::vector<uint8_t> bytes{};
};

class MetafileRecorder;
struct PrinterDevice;

struct DesktopFont {
	std::array<uint8_t,92> definition{};
	bool pending_delete = false;
};

inline constexpr uint64_t desktop_system_font = 0xfffe;
inline constexpr uint64_t desktop_gui_font = 0xfffd;
inline constexpr uint64_t desktop_fixed_font = 0xfffc;
inline constexpr uint64_t desktop_stock_brush = 0xfff0;
inline constexpr uint64_t desktop_system_brush = 0xffc0;
inline constexpr uint64_t desktop_stock_pen = 0xffb0;
// IDC_* identifiers 32512..32651 map onto this block of system cursor handles.
inline constexpr uint64_t desktop_stock_cursor = 0xfa00;
inline constexpr uint32_t desktop_stock_cursor_count = 140;

struct DesktopBrush {
	uint32_t color = 0;
	bool hollow = false,pending_delete = false;
	// BS_HATCHED selects a hatch pattern drawn in color; BS_PATTERN and BS_DIBPATTERN carry their own pixels.
	uint32_t style = 0,hatch = 0;
	uint32_t pattern_width = 0,pattern_height = 0;
	// A monochrome pattern stores 0 for the text color and 1 for the background color.
	bool pattern_mono = false;
	std::vector<uint32_t> pattern{};
};

struct DesktopPen {
	uint32_t color=0;
	bool hollow=false,pending_delete=false;
	// PS_* style (0 solid .. 6 inside frame) and width in logical units; geometric pens draw wide lines with round caps.
	uint32_t style=0;
	int32_t width=0;
	bool geometric=false;
};

// SetMapMode and the extents of the window and the viewport it, or the program, set. MM_TEXT maps one to one.
struct DesktopMapping {
	uint32_t mode=1;
	int32_t window_width=1,window_height=1,viewport_width=1,viewport_height=1;
};

// What SetTextCharacterExtra adds after each character and SetTextJustification spreads over so many spaces, in logical units.
struct DesktopSpacing {
	int32_t character=0,breaks_width=0,breaks=0;
};

// Attributes SaveDC keeps and RestoreDC puts back.
struct DesktopDCState {
	uint64_t bitmap=0,font=0,brush=0,pen=0;
	std::optional<DesktopRegion> clip{},application_clip{},meta_clip{};
	uint32_t text_color=0,background_color=0,background_mode=0,rop2=13,text_align=0,poly_fill=1;
	int32_t origin_x=0,origin_y=0,position_x=0,position_y=0;
	std::optional<DesktopRect> bounds{};
	int32_t brush_org_x=0,brush_org_y=0,window_org_x=0,window_org_y=0,viewport_org_x=0,viewport_org_y=0;
	uint32_t graphics_mode=1,stretch_mode=1,arc_direction=1,coordinates=1;
	std::array<float,6> world{1,0,0,1,0,0};
	DesktopMapping mapping{};
	bool mapped=false;
	int32_t user_dx=0,user_dy=0;
	DesktopSpacing spacing{};
	float miter_limit=10;
};

struct DesktopDC {
	uint64_t bitmap;
	uint64_t default_bitmap;
	uint64_t window = 0;
	std::optional<DesktopRegion> clip{};
	uint64_t font = desktop_system_font;
	bool leased = false;
	// A context over the shared pixels of a window another process owns (GetDC of that window); zero otherwise.
	uint64_t foreign = 0;
	bool window_frame = false;
	uint32_t text_color = 0,background_color = 0xffffff,background_mode = 2;
	uint64_t brush = desktop_stock_brush;
	int32_t origin_x=0,origin_y=0;
	std::optional<DesktopRect> bounds{};
	// Application clipping is independent of BeginPaint's update region.
	std::optional<DesktopRegion> application_clip{};
	// What SetMetaRgn folded the application's clipping into: a limit of its own that only RestoreDC widens again.
	std::optional<DesktopRegion> meta_clip{};
	uint64_t pen=desktop_stock_pen+1;
	int32_t position_x=0,position_y=0;
	// R2_COPYPEN until SetROP2 changes how pens combine with the destination.
	uint32_t rop2=13;
	// TA_LEFT|TA_TOP|TA_NOUPDATECP, ALTERNATE polygon filling, and the origins that shift logical coordinates.
	uint32_t text_align=0,poly_fill=1;
	int32_t brush_org_x=0,brush_org_y=0,window_org_x=0,window_org_y=0,viewport_org_x=0,viewport_org_y=0;
	// Window and viewport origins move logical coordinates; this offset is what they contributed to origin_x and origin_y.
	int32_t user_dx=0,user_dy=0;
	// GM_COMPATIBLE until SetGraphicsMode, which lets a program set the world transform (XFORM order).
	uint32_t graphics_mode=1;
	// BLACKONWHITE until SetStretchBltMode; StretchBlt resamples the same way whatever the mode.
	uint32_t stretch_mode=1;
	DesktopSpacing spacing{};
	// The longest a corner of a geometric pen may stick out, in widths of the pen.
	float miter_limit=10;
	// AD_COUNTERCLOCKWISE until SetArcDirection.
	uint32_t arc_direction=1;
	// What SetRelAbs keeps: ABSOLUTE or RELATIVE.
	uint32_t coordinates=1;
	std::array<float,6> world{1,0,0,1,0,0};
	DesktopMapping mapping{};
	// The mapping or the world transform does more than move: logical coordinates are converted before drawing (see settle_mapping).
	bool mapped=false;
	// The path a BeginPath bracket records: its figures as logical points, each closed when it becomes a region. Open while the
	// bracket lasts; EndPath closes it for PathToRegion.
	struct Path {
		bool open=true;
		std::vector<std::vector<std::array<double,2>>> figures;
	};
	std::optional<Path> path{};
	// Parts of the window other windows cover; drawing never reaches them.
	std::optional<DesktopRegion> visible{};
	std::vector<DesktopDCState> saved{};
	// A metafile context records what is drawn on it here; its state is kept as any context's.
	std::shared_ptr<MetafileRecorder> recorder{};
	// The printer this context prints on, or whose sheets a memory context is compatible with.
	std::shared_ptr<PrinterDevice> printer{};
	bool printing=false;
	// The rectangle SetBoundsRect and GetBoundsRect answer, in clip coordinates, and whether drawing widens it.
	DesktopRect drawn{};
	bool accumulates=false;
	void touch(int64_t left,int64_t top,int64_t right,int64_t bottom)
	{
		if (!accumulates) return;
		const int64_t dx=int64_t(origin_x)-user_dx,dy=int64_t(origin_y)-user_dy;
		gather({int32_t(left-dx),int32_t(top-dy),int32_t(right-dx),int32_t(bottom-dy)});
	}
	void gather(const DesktopRect &area)
	{
		if (area.left>=area.right || area.top>=area.bottom) return;
		if (drawn.left>=drawn.right || drawn.top>=drawn.bottom) { drawn=area; return; }
		drawn={std::min(drawn.left,area.left),std::min(drawn.top,area.top),std::max(drawn.right,area.right),std::max(drawn.bottom,area.bottom)};
	}
	// COLORADJUSTMENT as the program set it: its size, the standard gammas and white, and nothing else.
	std::array<uint16_t,12> color_adjustment{24,0,0,10000,10000,10000,0,10000,0,0,0,0};
	// The pixels and millimetres SetVirtualResolution gives the metric mapping modes in place of the device's.
	std::optional<std::array<int32_t,4>> resolution{};
	// Clip coordinates belong to the DC, not its bitmap backing.
	bool contains(int64_t x,int64_t y) const
	{
		x-=int64_t(origin_x)-user_dx; y-=int64_t(origin_y)-user_dy;
		if (bounds && (x<bounds->left || y<bounds->top || x>=bounds->right || y>=bounds->bottom)) return false;
		if (x<INT32_MIN || x>INT32_MAX || y<INT32_MIN || y>INT32_MAX) return false;
		return (!clip || clip->contains(int32_t(x),int32_t(y))) &&
			(!application_clip || application_clip->contains(int32_t(x),int32_t(y))) &&
			(!meta_clip || meta_clip->contains(int32_t(x),int32_t(y))) &&
			(!visible || visible->contains(int32_t(x),int32_t(y)));
	}
	// The device pixels of [x0,x1) x [y0,y1) that pass contains(), as rectangles, so a caller can skip the per-pixel test.
	std::vector<DesktopRect> paintable(int64_t x0,int64_t y0,int64_t x1,int64_t y1) const
	{
		const int64_t dx=int64_t(origin_x)-user_dx, dy=int64_t(origin_y)-user_dy;
		x0-=dx; x1-=dx; y0-=dy; y1-=dy;
		if (bounds) {
			x0=std::max<int64_t>(x0,bounds->left); y0=std::max<int64_t>(y0,bounds->top);
			x1=std::min<int64_t>(x1,bounds->right); y1=std::min<int64_t>(y1,bounds->bottom);
		}
		x0=std::max<int64_t>(x0,INT32_MIN); y0=std::max<int64_t>(y0,INT32_MIN);
		x1=std::min<int64_t>(x1,INT32_MAX); y1=std::min<int64_t>(y1,INT32_MAX);
		if (x0>=x1 || y0>=y1) return {};
		if (!clip && !application_clip && !meta_clip && !visible)
			return {DesktopRect{int32_t(x0+dx),int32_t(y0+dy),int32_t(x1+dx),int32_t(y1+dy)}};
		DesktopRegion area;
		area.add({int32_t(x0),int32_t(y0),int32_t(x1),int32_t(y1)});
		for (const auto *region : {&clip,&application_clip,&meta_clip,&visible})
			if (*region) area.combine(area,**region,1);
		auto result=area.rectangles();
		for (auto &rect : result) {
			rect.left=int32_t(rect.left+dx); rect.right=int32_t(rect.right+dx);
			rect.top=int32_t(rect.top+dy); rect.bottom=int32_t(rect.bottom+dy);
		}
		return result;
	}
};

struct DesktopClass {
	std::string name;
	uint64_t instance;
	uint64_t procedure;
	uint64_t background = 0;
	uint32_t window_extra = 0;
	std::vector<uint8_t> extra{};
	uint32_t style = 0;
	uint16_t atom = 0;
	uint64_t icon = 0,cursor = 0;
	// Default menu resource: an integer identifier, or a name when the identifier is zero.
	uint32_t menu_id = 0;
	std::u16string menu_name{};
};

struct DesktopAccelerator {
	uint8_t flags;
	uint16_t key,command;
};

struct DesktopMenuItem {
	uint32_t type,state,id;
	std::u16string text;
	uint64_t submenu=0;
	// Text was given, though it may be empty.
	bool texted=false;
	// Owner-draw payload and the check-mark and item bitmaps an application attached.
	uint64_t data=0,bitmap_checked=0,bitmap_unchecked=0,bitmap_item=0;
};

// Where an item is: the menu that holds it and its place there.
struct MenuPlace {
	uint64_t menu=0;
	size_t index=0;
	bool found=false;
};

// What GetMenuState tells of an item that has no submenu.
uint32_t menu_item_state(const DesktopMenuItem &item);

struct DesktopMenu {
	std::vector<DesktopMenuItem> items;
	uint32_t help=0;
	uint64_t parent=0;
	// What SetMenuInfo gave it: its style, the most rows of pixels it shows (0 for the screen), its background and the program's own value.
	uint32_t style=0,max_height=0;
	uint64_t background=0,data=0;
};

// One scroll bar of a window: range, page size, position and which arrows are disabled.
struct DesktopScroll {
	int32_t min=0,max=100,pos=0,track=0;
	uint32_t page=0,disabled=0;
};

struct DesktopWindow {
	uint16_t class_id;
	uint64_t procedure;
	std::u16string title;
	int32_t x, y, width, height;
	bool destroying = false;
	uint64_t bitmap = 0, dc = 0;
	bool visible = false;
	bool painting = false, erase_pending = false;
	DesktopRegion update{};
	// A window with no client area still has its frame to paint once invalidated: on Windows the update region takes in the
	// non-client area, and the WM_PAINT it raises has BeginPaint send WM_NCPAINT, as an empty MFC toolbar draws its gripper then.
	bool frame_pending = false;
	uint64_t update_generation=0;
	// The update region is part of the client area: a window left with no client area has none to paint, whatever was invalidated
	// while it had one. paint.net lays a label out to no height and makes a bitmap of its size when it paints.
	bool needs_paint() const { return (!update.empty() && width>0 && height>0) || frame_pending; }
	// Since when a top-level window has waited for its controls' paint before the compositor shows it (see NativeWindows::present).
	std::optional<std::chrono::steady_clock::time_point> present_waiting{};
	// Whether the window has been shown on the screen once: until then it waits longer for its first paint.
	bool presented = false;
	// Whether the window has ever finished a WM_PAINT: one that has not shows nothing of its own yet.
	bool painted = false;
	// The frame extended into the client area by DwmExtendFrameIntoClientArea: left, right, top and bottom widths, a negative one for all of it.
	std::optional<std::array<int32_t,4>> glass{};
	// The dark caption and border DWMWA_USE_IMMERSIVE_DARK_MODE asks for.
	bool dark_frame = false;
	// The colors DWMWA_BORDER_COLOR, DWMWA_CAPTION_COLOR and DWMWA_TEXT_COLOR give the frame, as COLORREFs, in place of the theme's;
	// a border of DWMWA_COLOR_NONE is not drawn.
	std::optional<uint32_t> border_color{}, caption_fill{}, caption_text{};
	// A child whose program answered its last WM_NCPAINT without the default handling, drawing its border itself.
	bool own_frame = false;
	// The size the program gave each item of the menu bar, and the bar it was asked about (menu_bar.cpp).
	std::vector<std::pair<int32_t,int32_t>> menu_sizes;
	std::u16string menu_measured;
	uint64_t instance = 0,userdata = 0;
	// The guest thread that created the window: its messages go to that thread's queue and its procedure runs on it.
	uint32_t thread = 0;
	uint32_t style = 0x84000000;
	std::vector<uint8_t> extra{};
	// Client origin and extent stay distinct from the outer window rectangle.
	DesktopRect outer{x,y,int32_t(int64_t(x)+width),int32_t(int64_t(y)+height)};
	uint64_t parent = 0,child_id = 0;
	uint32_t ex_style = 0;
	// How the window takes to scaling (see dpi_awareness.h).
	uint32_t dpi_context = 0x6010;
	// The resolution a top-level window of a program that draws for each monitor is drawn at, 0 for that of the program, and whether
	// the program asked for a frame of that resolution, which it has anyway in the second version of that awareness.
	uint32_t dpi = 0;
	bool scaled_frame = false;
	// SetWindowDisplayAffinity: whether the window asks to be left out of screen captures.
	uint32_t display_affinity = 0;
	// The help topic SetWindowContextHelpId gave the window.
	uint32_t context_help = 0;
	// An overlapped window created hidden receives WM_SIZE and WM_MOVE when it is first shown rather than while it is created.
	bool need_size = false;
	uint64_t menu = 0;
	bool client_ready = true;
	// Owner of a top-level window (a different relation from the parent of a child) and the sibling order, bottom to top.
	uint64_t owner = 0;
	// A message-only window (parent HWND_MESSAGE) is kept as a top-level window, but it is not on the desktop: messages sent to every
	// top-level window, WM_ACTIVATEAPP among them, do not reach it.
	bool message_only = false;
	// A child moved to the desktop (SetParent with no parent, as a drop-down list is) keeps no owner, but is shown on the host window
	// of the root it came from: a host window of its own would be placed by the compositor rather than where the program put it.
	uint64_t shown_on = 0;
	uint64_t order = 0;
	// Windows links a new window into its parent's z-order only after WM_NCCREATE; until then sibling walks do not see it.
	bool linked = true;
	// Outer rectangle to return to when a maximized or minimized window is restored.
	DesktopRect restore{};
	// A minimized window that was maximized before, and returns to that.
	bool restore_maximized = false;
	// Hidden because its owner was minimized or hid its popups, and shown again with it.
	bool hidden_by_owner = false;
	// The window it owns, directly or through others, that was active last.
	uint64_t last_popup = 0;
	// The window that was active when this one became so.
	uint64_t active_before = 0;
	std::map<std::u16string,uint64_t> properties{};
	// Horizontal and vertical scroll bars (SB_HORZ, SB_VERT).
	std::array<DesktopScroll,2> scroll{};
	// A window of another process, kept here under its own handle because windows of this process lie in it or are owned by it: its place
	// and size are its own, and what it is asked goes to its process (see guest_windows.cpp).
	bool stand_in = false;
};

class DesktopObjects {
public:
	explicit DesktopObjects(size_t limit = 256 * 1024 * 1024, IconDisplay display = {},DesktopMetrics metrics = {},DesktopColors colors = desktop_colors);
	DesktopObjects(const DesktopObjects &) = delete;
	DesktopObjects &operator=(const DesktopObjects &) = delete;
	using Object = std::variant<DesktopIcon, DesktopBitmap, DesktopDC, DesktopWindow, DesktopFont, DesktopBrush, DesktopMenu, DesktopRegion, DesktopPen, DesktopPalette, DesktopMetafile>;
	// `given` is the handle of another process's window that stands in here (see DesktopWindow::stand_in); every other object gets one.
	uint64_t add(Object object, uint64_t given = 0);
	bool erase(uint64_t handle);
	const DesktopMenu *menu(uint64_t handle) const;
	DesktopMenu *edit_menu(uint64_t handle);
	// An item by its position in one menu, or by its number in the menu and its submenus.
	MenuPlace find_item(uint64_t menu, uint32_t id, bool by_position) const;
	// Accelerator tables live outside the object map; their handles never collide with GDI or window handles.
	uint64_t add_accelerators(std::vector<DesktopAccelerator> table);
	const std::vector<DesktopAccelerator> *accelerators(uint64_t handle) const;
	bool remove_accelerators(uint64_t handle);
	std::vector<uint64_t> accelerator_handles() const;
	// Changes whenever an accelerator table is made or destroyed.
	uint64_t accelerators_version() const { return accelerator_version; }
	uint64_t load_menu(const MenuTemplate &definition);
	const DesktopIcon *icon(uint64_t handle) const;
	DesktopIcon *icon(uint64_t handle);
	const DesktopBitmap *bitmap(uint64_t handle) const;
	DesktopBitmap *bitmap(uint64_t handle);
	DesktopDC *dc(uint64_t handle);
	const DesktopDC *dc(uint64_t handle) const;
	const DesktopRegion *region(uint64_t handle) const;
	bool replace_region(uint64_t handle,DesktopRegion region);
	bool select_clip(uint64_t dc,std::optional<DesktopRegion> region);
	// Folds the clipping of a context into its meta region and leaves it without clipping of its own.
	void fold_clip(DesktopDC &device);
	const DesktopFont *font(uint64_t handle) const;
	uint64_t select_font(uint64_t dc, uint64_t font);
	// SetDCBrushColor and SetDCPenColor recolor the shared stock DC brush and pen; the previous color is returned.
	uint32_t set_dc_brush_color(uint32_t color);
	uint32_t set_dc_pen_color(uint32_t color);
	bool delete_font(uint64_t font);
	// A context to draw on, for a caller that changes nothing of it the guest's tables hold.
	DesktopDC *drawn_dc(uint64_t handle);
	const DesktopBrush *brush(uint64_t handle) const;
	uint32_t system_color(int32_t index) const;
	uint64_t system_brush(int32_t index) const;
	uint64_t select_brush(uint64_t dc,uint64_t brush);
	bool delete_brush(uint64_t brush);
	const DesktopPen *pen(uint64_t handle) const;
	DesktopPalette *palette(uint64_t handle);
	const DesktopMetafile *metafile(uint64_t handle) const;
	uint64_t select_pen(uint64_t dc,uint64_t pen);
	bool delete_pen(uint64_t pen);
	void update_window_dcs(uint64_t window);
	void detach_window_dcs(uint64_t window);
	void attach_window_dcs(uint64_t root,uint64_t bitmap);
	// A window handed out for change is recorded, so what the guest reads of it can follow (see NativeWindows::publish_windows).
	DesktopWindow *window(uint64_t handle);
	const DesktopWindow *window(uint64_t handle) const;
	// Windows, menus and bitmaps handed out for change, added or erased since the guest's tables were last brought up to date.
	struct TouchedHandles {
		std::vector<uint64_t> handles{};
		// Set when more were touched than are recorded: every one may have changed.
		bool overflow=false;
		// The handles touched, each once.
		std::vector<uint64_t> &settled()
		{
			std::sort(handles.begin(), handles.end());
			handles.erase(std::unique(handles.begin(), handles.end()), handles.end());
			return handles;
		}
		// Calls under the shared desktop lock touch their own objects at once (see DesktopLock); everything else that reads or clears the
		// handles holds the lock whole.
		void touch(uint64_t handle)
		{
			while (busy.test_and_set(std::memory_order_acquire))
				busy.wait(true, std::memory_order_relaxed);
			if (handles.empty() || handles.back()!=handle) {
				if (handles.size()<4096) handles.push_back(handle);
				else overflow=true;
			}
			busy.clear(std::memory_order_release);
			busy.notify_one();
		}
		std::atomic_flag busy{};
	};
	TouchedHandles &touched_windows() { return windows_touched; }
	TouchedHandles &touched_menus() { return menus_touched; }
	TouchedHandles &touched_bitmaps() { return bitmaps_touched; }
	TouchedHandles &touched_dcs() { return dcs_touched; }
	// The brushes the guest may fill with without waiting (see the drawn FillRect in preludes.S): `shown_brushes` handles, each at its low
	// eight bits, zero for none. A brush is shown once a fill found it, and hidden when it goes.
	static constexpr size_t shown_brushes = 256;
	void set_brush_table(uint64_t *table) { brush_table = table; }
	void show_brush(uint64_t handle) const { if (brush_table) __atomic_store_n(&brush_table[handle % shown_brushes], handle, __ATOMIC_RELEASE); }
	TouchedHandles &touched_icons() { return icons_touched; }
	TouchedHandles &touched_regions() { return regions_touched; }
	std::vector<uint64_t> menu_handles() const;
	std::vector<uint64_t> bitmap_handles() const;
	std::vector<uint64_t> dc_handles() const;
	std::vector<uint64_t> icon_handles() const;
	std::vector<uint64_t> region_handles() const;
	uint64_t window_root(uint64_t handle) const;
	// Children of a window in z-order, bottom to top. Top-level windows are the children of window zero.
	// Bottom to top. A window still in WM_NCCREATE is listed only with `unlinked`, for the walks that end its parent.
	std::vector<uint64_t> child_windows(uint64_t parent, bool unlinked = false) const;
	// Moves a window to the top or bottom of its siblings.
	void restack(uint64_t window,bool top);
	bool is_child(uint64_t parent,uint64_t child) const;
	bool window_visible(uint64_t handle) const;
	void configure_window_dc(uint64_t window,DesktopDC &device,bool frame) const;
	uint64_t invalid_window(uint64_t filter) const;
	// The window WM_PAINT goes to next for `thread`, under `filter` when one is given: the first waiting after `after`, going round, or
	// the waiting parent above it. Worked out under one hold of the table, so a peek beside the turn can ask while others invalidate.
	uint64_t paint_target(uint64_t filter,uint32_t thread,uint64_t after) const;
	// The windows waiting to be painted that `thread` paints, each with its update generation, under one hold of the table.
	std::map<uint64_t,uint64_t> paint_generations(uint32_t thread) const;
	std::vector<uint64_t> window_handles() const;
	// The visible windows waiting to be painted, in handle order. A message loop asks at every call; the list is worked out again
	// only after a window was handed out for change, added or erased, or the runtime said one may have changed (windows_changed).
	const std::vector<uint64_t> &waiting_paint() const;
	// A window handed out earlier can still be changed through the pointer kept: what the guest reads is brought up to date then.
	void windows_changed() { ++window_generation; }
	bool set_title(uint64_t window,std::u16string title);
	bool invalidate(uint64_t window,DesktopRect rect,bool erase);
	// Told the thread of a window that has just come to need painting, for a wait of that thread to look again.
	std::function<void(uint32_t)> invalidated;
	bool validate(uint64_t window,DesktopRect rect);
	// Takes a region, in client coordinates, out of what the window has to repaint.
	bool validate(uint64_t window,const DesktopRegion &region);
	bool start_paint(uint64_t window);
	void finish_paint(uint64_t window);
	// A paint whose surface went away while it ran, as a window resized inside its own paint: the window is no longer painting.
	void abandon_paint(uint64_t window);
	uint16_t register_class(DesktopClass definition);
	uint32_t unregister_class(uint16_t atom);
	uint16_t find_class(uint64_t instance, std::string_view name) const;
	uint16_t find_class(uint64_t instance,uint16_t atom) const;
	bool class_registered(uint64_t instance,std::string_view name,bool global) const;
	const DesktopClass *window_class(uint16_t atom) const;
	DesktopClass *window_class(uint16_t atom);
	bool selected(uint64_t bitmap) const;
	// Selects a bitmap into a context, keeping count of the contexts each bitmap is selected into.
	void reselect(DesktopDC &dc, uint64_t bitmap);
	size_t count() const;
	size_t bytes() const;
	IconDisplay display() const;
#ifdef RAVEN_SKIA
	// One glyph engine serves every GDI and nonclient text operation of the process.
	TextRenderer &text();
#endif
	const DesktopMetrics &nonclient_metrics() const;
	bool set_screen_size(int32_t width,int32_t height);
	// The dots per inch the interface is drawn at; says whether they changed.
	bool set_resolution(uint32_t dpi);
	// The monitors beside the primary one; says whether they changed.
	bool set_other_monitors(const std::vector<DesktopMonitor> &monitors);
	// Whether there is a graphics tablet; true when that changed.
	bool set_tablets(bool present);
	// The resolution of the primary monitor, which need not stay the one the interface is drawn at.
	bool set_primary_resolution(uint32_t dpi);
	// The size windows maximized on a monitor fill.
	void set_work_area(size_t monitor,int32_t width,int32_t height);
	void set_nonclient_metrics(const DesktopMetrics &metrics);

private:
	// Calls under the shared desktop lock (desktop_hold.h) may add and remove objects of their own while others read the table: while
	// the calling thread holds the lock shared, a member reads the table under `storage` shared and changes it under it whole. Under the
	// desktop lock whole nobody else is in the table, and nothing is taken. A member another calls within its hold takes nothing more;
	// one that changes the table is never called within a hold that only reads it.
	mutable std::shared_mutex storage;
	class TableHold {
	public:
		TableHold(const DesktopObjects &owner, bool whole) : owner(owner)
		{
			if (!desktop_shared_depth) {
				if (lock_checked)
					check_whole();
				return;
			}
			counted = true;
			if (depth++) {
				if (whole && !whole_held)
					throw std::logic_error("the desktop's table is changed within a hold that only reads it");
				return;
			}
			whole_held = whole;
			if (whole)
				owner.storage.lock();
			else
				owner.storage.lock_shared();
		}
		~TableHold()
		{
			if (!counted || --depth)
				return;
			if (whole_held)
				owner.storage.unlock();
			else
				owner.storage.unlock_shared();
		}
		TableHold(const TableHold &) = delete;
		TableHold &operator=(const TableHold &) = delete;

	private:
		const DesktopObjects &owner;
		bool counted = false;
		static inline thread_local unsigned depth = 0;
		static inline thread_local bool whole_held = false;
		// RAVEN_CHECK_DESKTOP_LOCK stops the process when a thread reads the table holding the desktop lock neither way.
		static inline const bool lock_checked = std::getenv("RAVEN_CHECK_DESKTOP_LOCK") != nullptr;
		static void check_whole();
	};
	TouchedHandles windows_touched{}, menus_touched{}, bitmaps_touched{}, dcs_touched{}, icons_touched{}, regions_touched{};
	uint64_t *brush_table = nullptr;
	// How many contexts each bitmap is selected into.
	std::map<uint64_t,uint32_t> selections;
	// The windows among the objects, in handle order.
	std::set<uint64_t> window_set;
	// Calls under the shared desktop lock hand windows out for change at once (see TouchedHandles::touch).
	std::atomic<uint64_t> window_generation=0;
	mutable uint64_t waiting_generation=~uint64_t(0);
	mutable std::vector<uint64_t> waiting{};
	void count_selection(uint64_t bitmap, int change)
	{
		if (!bitmap) return;
		auto &count = selections[bitmap];
		count = uint32_t(int64_t(count) + change);
		if (!count) selections.erase(bitmap);
	}
	std::map<uint64_t, Object> objects;
	std::map<uint16_t,DesktopClass> classes;
	std::map<uint64_t,std::vector<DesktopAccelerator>> accelerator_tables;
	uint64_t accelerator_version=0;
#ifdef RAVEN_SKIA
	std::unique_ptr<TextRenderer> text_engine;
#endif
	uint32_t next_atom = 0xc000;
	uint32_t next_class = 1;
	uint64_t next = 0x10000;
	// Windows are numbered apart from other objects, under a tag of this process (see foreign_surface.h).
	uint64_t next_window = 0;
	uint64_t next_order = 0;
	size_t used = 0;
	size_t limit;
	IconDisplay icon_display;
	DesktopMetrics window_metrics;
	// Immutable default bitmap identity, shared by all memory DCs in this owner.
	DesktopBitmap default_bitmap{1,1,1,{0,0},0,true,true};
	DesktopFont system_font,gui_font,fixed_font;
	std::array<DesktopBrush,31> system_brushes{};
	std::array<DesktopBrush,7> stock_brushes{{{0xffffff},{0xc0c0c0},{0x808080},{0x404040},{0},{0,true},{0xffffff}}};
	std::array<DesktopPen,4> stock_pens{{{0xffffff},{0},{0,true},{0}}};
	bool font_selected(uint64_t handle) const;
	bool brush_selected(uint64_t handle) const;
	bool pen_selected(uint64_t handle) const;
};

}
