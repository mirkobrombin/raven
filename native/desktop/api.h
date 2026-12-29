#pragma once

#include "drawn_memory.h"
#include "objects.h"
#include "nt/api.h"
#include "nt/environment.h"
#include "nt/resources.h"
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef RAVEN_SKIA
#include "graphics/text.h"
#endif

namespace raven {

class NativeDesktop {
public:
	NativeDesktop(NativeProcess &process, NativeEnvironment &environment, DesktopObjects &objects, NativeResources &resources);
	bool dispatch(std::string_view name);
	// GDI entry points that follow the shared registry conventions; they take precedence over the older dispatchers.
	void register_gdi_api(ApiRegistry &registry);
	void register_figure_api(ApiRegistry &registry);
	// The mapping modes, extents, origins and transforms of a context, and the conversions between its coordinates.
	void register_mapping_api(ApiRegistry &registry);
	// Puts the conversion to device units in front of the drawing calls registered so far, for the contexts that are mapped.
	void register_mapped_api(ApiRegistry &registry);
	void register_text_api(ApiRegistry &registry);
	void register_image_api(ApiRegistry &registry);
	// The smaller state of a context: text spacing, palettes, the miter limit, and the regions painted with it.
	void register_context_api(ApiRegistry &registry);
	// The transfers with a transparent colour or a mask.
	void register_placed_images(ApiRegistry &registry);
	void register_image_copies(ApiRegistry &registry);
	void register_font_files(ApiRegistry &registry);
	// Metafiles, and the recording put in front of every drawing call registered so far for the contexts that make them.
	void register_metafile_api(ApiRegistry &registry);
	// What Direct2D shows in a context.
	void register_canvas_api(ApiRegistry &registry);
	void register_metafile_records(ApiRegistry &registry);
	// The drawing off the screen that uxtheme offers.
	void register_buffered_paint(ApiRegistry &registry);
	// The contexts Direct3D asks for to draw in the memory of a surface.
	void register_memory_dc(ApiRegistry &registry);
	// The contexts that print, and the documents made with them.
	void register_printer_api(ApiRegistry &registry);
	void set_host_files(std::function<std::optional<std::vector<uint8_t>>(std::u16string_view)> read) { read_host_file=std::move(read); }
	// How a program names a host file.
	void set_dos_paths(std::function<std::u16string(const std::string &)> name) { dos_path=std::move(name); }
	static std::span<const std::string_view> user_exports();
	static std::span<const std::string_view> gdi_exports();
	static std::span<const std::string_view> control_exports();
	// Loads an RT_MENU resource of a module by integer identifier; zero when the resource does not exist.
	uint64_t menu_resource(uint64_t instance,uint64_t identifier);
	// What tells the windows that a window's context was drawn into, with the part of the surface the context reaches when it is
	// bounded: all a drawing through it can have changed.
	void set_updated(std::function<void(uint64_t,const DesktopRect *)> notify) { updated=std::move(notify); }
	void drew(const DesktopDC &dc) const
	{
		if (!dc.window || !updated) return;
		if (!dc.bounds) { updated(dc.window,nullptr); return; }
		const int64_t dx=int64_t(dc.origin_x)-dc.user_dx,dy=int64_t(dc.origin_y)-dc.user_dy;
		const auto edge=[](int64_t value) { return int32_t(std::clamp<int64_t>(value,INT32_MIN,INT32_MAX)); };
		const DesktopRect area{edge(dc.bounds->left+dx),edge(dc.bounds->top+dy),edge(dc.bounds->right+dx),edge(dc.bounds->bottom+dy)};
		updated(dc.window,&area);
	}
	// Carries out a drawing a guest thread left without waiting for it (see DrawingQueue), but for a text.
	void draw_left(const uint64_t *record);
	// Lets GDI services call guest callbacks such as font enumeration procedures.
	void set_call(std::function<NativeResult(uint64_t,std::span<const uint64_t>)> call) { invoke=std::move(call); }
	// Module whose resources answer LoadBitmap/LoadImage requests that name no module (the OEM bitmaps).
	void set_oem_module(uint64_t base) { oem_module=base; }
	// The descriptor and size of the section a program created, for DIB sections that live in one.
	void set_section_source(std::function<std::optional<std::pair<int, uint64_t>>(uint64_t)> find) { section_source=std::move(find); }
	// Hears of the pixels of each DIB section, with the size 0 before they are unmapped.
	void set_pixel_memory(std::function<void(uint64_t address, uint64_t size)> note) { pixel_memory=std::move(note); }
	void set_source(std::function<std::optional<ModuleBytes>(std::string_view)> read) { source=std::move(read); }
	// Carries out a release the guest already answered (see NativeWindows::take_deferred): 1 DestroyIcon, 2 DeleteDC, 3 DeleteObject.
	void apply_deferred(uint32_t operation, uint64_t handle);

private:
	void register_mapped_images(ApiRegistry &registry);
	void register_mapped_text(ApiRegistry &registry);
	void register_metafile_images(ApiRegistry &registry);
	void register_metafile_text(ApiRegistry &registry);

	NativeProcess &process;
	NativeEnvironment &environment;
	DesktopObjects &objects;
	NativeResources &resources;
	std::function<void(uint64_t,const DesktopRect *)> updated;
	std::function<NativeResult(uint64_t,std::span<const uint64_t>)> invoke;
	std::function<std::optional<std::vector<uint8_t>>(std::u16string_view)> read_host_file;
	std::function<std::u16string(const std::string &)> dos_path;
	uint64_t oem_module=0;
	// The metafile contexts that are recording.
	std::set<uint64_t> recording_contexts;
	std::function<std::optional<std::pair<int, uint64_t>>(uint64_t)> section_source;
	std::function<std::optional<ModuleBytes>(std::string_view)> source;
	std::function<void(uint64_t address, uint64_t size)> pixel_memory;
	void unmap_pixels(uint64_t address);
	// What ScriptShape gave each glyph of a logical font, keyed by its definition: the character behind each of the face's glyphs, and
	// the characters the face lacks, named by identifiers from the face's glyph count up so that ScriptPlace and ScriptTextOut measure
	// and draw them by character, through the fallback faces.
	struct ScriptGlyphs {
		uint32_t base = 0;
		std::vector<std::u16string> missing;
		std::unordered_map<uint16_t, std::u16string> characters;
	};
	std::map<std::string, ScriptGlyphs> script_glyphs;
#ifdef RAVEN_SKIA
	bool text_dispatch(std::string_view name);
	uint64_t text_output(std::span<const uint64_t> arguments);
#endif
	uint64_t load_icon(std::span<const uint64_t> arguments);
	// Where a module keeps the string of a number, and its length in characters.
	std::optional<std::pair<uint64_t, uint16_t>> string_resource(uint64_t module, uint16_t id);
	uint64_t load_string(std::span<const uint64_t> arguments);
	bool menu_dispatch(std::string_view name);
	bool color_dispatch(std::string_view name);
	bool clip_dispatch(std::string_view name);
	bool pen_dispatch(std::string_view name);
	bool caps_dispatch(std::string_view name);
	bool load_dispatch(std::string_view name);
	uint64_t scratch=0;
	// Two guest pages for what goes to guest functions and resource lookups: results in the first, names in the second.
	uint64_t scratch_pages();
	// A resource's name as the lookups take it: an identifier, or the guest address of wide text, which an ANSI name is copied to.
	uint64_t resource_name(ApiCall &call,uint64_t name,bool ansi);
	uint64_t lookup(std::span<const uint64_t> arguments);
	uint64_t create(std::span<const uint64_t> arguments);
	uint64_t create_icon(std::span<const uint8_t> bytes,uint32_t width,uint32_t height,uint32_t flags);
	// The picture of an icon or cursor resource at a size (0 its own), or nothing with the last error set.
	std::optional<DesktopIcon> decode_icon(std::span<const uint8_t> bytes,uint32_t width,uint32_t height,uint32_t flags);
	std::optional<DesktopIcon> decode_cursor(const CursorBits &bits,uint32_t width,uint32_t height,uint32_t flags);
	// The cursor a program names by module and resource, or a system one without a module; 0 with the last error set. A shared one is
	// loaded once, and the program's next request for it gets the same handle.
	uint64_t load_cursor(uint64_t instance,uint64_t name,uint32_t width,uint32_t height,bool shared);
	// A .cur, .ani or .ico file as a cursor; 0 with the last error set.
	uint64_t cursor_from_file(std::span<const uint8_t> file,uint32_t width,uint32_t height,bool shared);
	void register_cursors(ApiRegistry &registry);
	struct SharedCursor {
		std::vector<uint8_t> resource;
		uint64_t handle = 0;
	};
	// By the address of the resource. A module loaded later can have another one there, so the bytes are compared.
	std::map<uint64_t,SharedCursor> shared_cursors;
	bool extract_dispatch(std::string_view name);
	bool info(uint64_t handle, uint64_t output);
	uint64_t get_object(std::span<const uint64_t> arguments, bool ansi);
	uint64_t create_font(uint64_t definition);
	uint64_t get_bits(std::span<const uint64_t> arguments);
	// The bitmaps that are copies of the program's memory, by handle.
	std::map<uint64_t,DrawnMemory> drawn_memory;
	void flush_drawn_memory();
	uint64_t create_dc(uint64_t source);
	bool delete_dc(uint64_t handle);
	uint64_t open_device(ApiCall &call, bool wide);
	bool end_page(uint64_t handle);
	void drop_page(uint64_t handle);
	uint64_t select(uint64_t dc, uint64_t bitmap);
	uint64_t create_section(std::span<const uint64_t> arguments);
	// The size 0 is that of the original; these throw the error of the call.
	uint64_t copy_bitmap(uint64_t handle, uint32_t width, uint32_t height, uint32_t flags);
	uint64_t copy_icon(uint64_t handle, uint32_t width, uint32_t height, uint32_t flags);
	uint64_t compatible_bitmap(std::span<const uint64_t> arguments);
	uint64_t allocate_bitmap(uint32_t width,uint32_t height,uint32_t depth,bool section,bool top_down);
	uint64_t allocate_dib(uint32_t width,uint32_t height,uint32_t bits,bool top_down,std::vector<uint32_t> palette,uint64_t section=0,uint64_t section_offset=0);
	// The pixels of a DIB section, where the guest has them and as the host does.
	struct MappedPixels {
		uint64_t address;
		std::shared_ptr<SharedPixels> pixels;
	};
	MappedPixels map_pixels(size_t bytes);
	void keep_pixels(std::shared_ptr<SharedPixels> pixels);
	std::mutex kept_lock;
	std::vector<std::shared_ptr<SharedPixels>> kept;
	size_t kept_size = 0;
	// let_go: the desktop lock is let go while the pixels are unmapped (see delete_bitmap).
	bool delete_bitmap(uint64_t handle, bool let_go = false);
	bool draw(std::span<const uint64_t> arguments);
	bool fill(std::span<const uint64_t> arguments);
	bool frame(std::span<const uint64_t> arguments);
};

// Stretches an icon's color and masks to a new size, as loading one at another size and drawing it stretched do.
void resize_icon(IconBitmap &image, uint32_t width, uint32_t height, bool monochrome);
// The same for a whole object: the hot spot of a cursor moves with it, and an animated one keeps its first picture alone.
void resize_icon(DesktopIcon &icon, uint32_t width, uint32_t height);

}
