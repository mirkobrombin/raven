#include "api.h"
#include "gdi.h"
#include "mapping.h"
#include "printer.h"
#include "cpu/served_queue.h"
#include "nt/api.h"
#include "nt/desktop_lock.h"
#include "nt/text.h"
#include "nt/sandbox.h"
#ifdef RAVEN_SKIA
#include "graphics/canvas.h"
#endif
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sys/mman.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <utility>

namespace raven {

namespace {

constexpr uint32_t clr_invalid = 0xffffffffU;

struct Point { int32_t x, y; };

Point read_point(const ApiCall &call, uint64_t address)
{
	return {call.load<int32_t>(address), call.load<int32_t>(address + 4)};
}

DesktopRect read_rect(const ApiCall &call, uint64_t address)
{
	return {call.load<int32_t>(address), call.load<int32_t>(address + 4), call.load<int32_t>(address + 8), call.load<int32_t>(address + 12)};
}

void write_point(const ApiCall &call, uint64_t address, int32_t x, int32_t y)
{
	if (!address)
		return;
	call.store<int32_t>(address, x);
	call.store<int32_t>(address + 4, y);
}

// One decoded device-independent bitmap: top-down BGRA rows with no alpha semantics unless the source carried it.
struct DibImage {
	int32_t width = 0, height = 0;
	std::vector<uint32_t> pixels;
	bool has_alpha = false;
};

// Reads BITMAPINFO plus the pixel data and converts any supported depth to 32-bit pixels (0xAARRGGBB), rows top to bottom.
// Fewer rows than the image height may be supplied; they follow each other in storage order from the first one given, and the others stay
// zero.
DibImage decode_dib(const ApiCall &call, uint64_t info, uint64_t bits, uint32_t usage, uint32_t rows_available = 0, int32_t *source_height_out = nullptr,
	uint32_t first_row = 0)
{
	const auto header_size = call.load<uint32_t>(info);
	if (header_size < 40)
		throw uint32_t(87);
	DibImage image;
	const auto width = call.load<int32_t>(info + 4);
	const auto height = call.load<int32_t>(info + 8);
	const auto bit_count = call.load<uint16_t>(info + 14);
	const auto compression = call.load<uint32_t>(info + 16);
	auto colors_used = call.load<uint32_t>(info + 32);
	if (width <= 0 || !height || width > 16384 || std::abs(int64_t(height)) > 16384)
		throw uint32_t(87);
	if (compression != 0 && compression != 3)
		throw uint32_t(120);
	const bool top_down = height < 0;
	const uint32_t rows = uint32_t(std::abs(int64_t(height)));
	if (source_height_out)
		*source_height_out = int32_t(rows);
	if (!(bit_count == 1 || bit_count == 4 || bit_count == 8 || bit_count == 16 || bit_count == 24 || bit_count == 32))
		throw uint32_t(87);
	uint64_t palette = info + header_size;
	uint32_t masks[3] = {0, 0, 0};
	if (compression == 3) {
		for (unsigned i = 0; i < 3; ++i)
			masks[i] = call.load<uint32_t>(palette + i * 4);
		palette += header_size == 40 ? 12 : 0;
	}
	if (bit_count <= 8 && (!colors_used || colors_used > (1U << bit_count)))
		colors_used = 1U << bit_count;
	std::vector<uint32_t> table(bit_count <= 8 ? 256 : 0, 0);
	if (bit_count <= 8 && usage != 1)
		for (uint32_t i = 0; i < colors_used; ++i)
			table[i] = call.load<uint32_t>(palette + i * 4) & 0xffffff;
	const size_t stride = ((size_t(width) * bit_count + 31) / 32) * 4;
	if (first_row >= rows)
		throw uint32_t(87);
	const uint32_t take = std::min(rows_available ? rows_available : rows, rows - first_row);
	image.width = width;
	image.height = int32_t(rows);
	image.pixels.assign(size_t(width) * rows, 0);
	const auto payload = call.read(bits, stride * take);
	for (uint32_t stored = 0; stored < take; ++stored) {
		const uint32_t row = top_down ? first_row + stored : rows - 1 - first_row - stored;
		const uint8_t *line = payload.data() + size_t(stored) * stride;
		if (bit_count == 32) {
			// The bytes are already in the order the image keeps them.
			uint32_t *const pixels = &image.pixels[size_t(row) * width];
			std::memcpy(pixels, line, stride);
			uint32_t any = 0;
			for (int32_t x = 0; x < width; ++x)
				any |= pixels[x];
			image.has_alpha |= any >> 24 != 0;
			continue;
		}
		for (int32_t x = 0; x < width; ++x) {
			uint32_t value = 0;
			switch (bit_count) {
			case 1: value = table[(line[x / 8] >> (7 - x % 8)) & 1]; break;
			case 4: value = table[(line[x / 2] >> (x % 2 ? 0 : 4)) & 15]; break;
			case 8: value = table[line[x]]; break;
			case 16: {
				const uint32_t word = line[x * 2] | (uint32_t(line[x * 2 + 1]) << 8);
				const uint32_t color = color_of_word(word, compression == 3 && masks[1] == green_of_six);
				value = color_red(color) << 16 | color_green(color) << 8 | color_blue(color);
				break;
			}
			default: value = line[x * 3 + 2] << 16 | line[x * 3 + 1] << 8 | line[x * 3];
			}
			image.pixels[size_t(row) * width + x] = value;
		}
	}
	return image;
}

// Rows of 32-bit pixels, top to bottom, `stride` pixels from one to the next.
struct PixelRows {
	const uint32_t *pixels;
	size_t stride;
	int32_t width, height;
	bool has_alpha;
};

// Puts an image at its own size on a surface of 32 bits, with its first pixel at (left, top) of the surface: the rectangles the clip
// leaves of the area take their part of each row at once. A DIB section keeps the alpha channel of what is copied into it.
void place_image(Painter &painter, const PixelRows &image, int64_t left, int64_t top, int64_t x0, int64_t y0, int64_t x1, int64_t y1)
{
	x0 = std::max<int64_t>({x0, left, 0});
	y0 = std::max<int64_t>({y0, top, 0});
	x1 = std::min<int64_t>({x1, left + image.width, painter.bitmap.width});
	y1 = std::min<int64_t>({y1, top + image.height, painter.bitmap.height});
	if (x0 >= x1 || y0 >= y1)
		return;
	const bool whole = painter.bitmap.dib_section || !image.has_alpha;
	for (const auto &area : painter.dc.paintable(x0, y0, x1, y1)) {
		const size_t count = size_t(area.right - area.left);
		for (int64_t y = area.top; y < area.bottom; ++y) {
			const uint32_t *from = image.pixels + size_t(y - top) * image.stride + size_t(area.left - left);
			uint8_t *to = painter.pixel_pointer(area.left, y);
			if (whole) {
				std::memcpy(to, from, count * 4);
				continue;
			}
			for (size_t at = 0; at < count; ++at) {
				const uint32_t pixel = from[at] & 0xffffff;
				std::memcpy(to + at * 4, &pixel, 4);
			}
		}
		painter.mark(area.left, area.top, area.right, area.bottom);
	}
}

PixelRows rows_of(const DibImage &image) { return {image.pixels.data(), size_t(image.width), image.width, image.height, image.has_alpha}; }

uint32_t colorref(uint32_t rgb) { return ((rgb & 0xff) << 16) | (rgb & 0xff00) | ((rgb >> 16) & 0xff); }

// COLORREF to 0x00RRGGBB.
uint32_t to_rgb(uint32_t color) { return colorref(color); }

}

// The open printers and their jobs. A handle is a number of this table, never a kernel object; a job collects what WritePrinter
// sends and goes to the printer's target at EndDocPrinter (or ClosePrinter, for a job left open).
class PrinterJobs {
public:
	uint64_t open(const Sandbox::Printer &printer)
	{
		std::lock_guard guard(lock);
		const auto handle = next;
		next += 4;
		table[handle] = {printer, {}};
		return handle;
	}
	bool known(uint64_t handle)
	{
		std::lock_guard guard(lock);
		const auto found = table.find(handle);
		return found != table.end() && !found->second.printer.name.empty();
	}
	uint32_t start(uint64_t handle)
	{
		std::lock_guard guard(lock);
		const auto found = table.find(handle);
		if (found == table.end())
			return 0;
		found->second.bytes.clear();
		found->second.job = ++jobs;
		return found->second.job;
	}
	bool write(uint64_t handle, const std::vector<uint8_t> &bytes)
	{
		std::lock_guard guard(lock);
		const auto found = table.find(handle);
		if (found == table.end())
			return false;
		if (!found->second.job)
			found->second.job = ++jobs;  // WritePrinter without StartDocPrinter: Windows writes it as a job of its own
		found->second.bytes.insert(found->second.bytes.end(), bytes.begin(), bytes.end());
		return true;
	}
	bool finish(uint64_t handle)
	{
		Open done;
		{
			std::lock_guard guard(lock);
			const auto found = table.find(handle);
			if (found == table.end())
				return false;
			done = found->second;
			found->second.bytes.clear();
			found->second.job = 0;
		}
		deliver(done);
		return true;
	}
	// Drops what was written of the job under way.
	bool abandon(uint64_t handle)
	{
		std::lock_guard guard(lock);
		const auto found = table.find(handle);
		if (found == table.end())
			return false;
		found->second.bytes.clear();
		found->second.job = 0;
		return true;
	}
	bool close(uint64_t handle)
	{
		Open done;
		{
			std::lock_guard guard(lock);
			const auto found = table.find(handle);
			if (found == table.end())
				return false;
			done = found->second;
			table.erase(found);
		}
		if (done.job && !done.bytes.empty())
			deliver(done);
		return true;
	}

	std::optional<Sandbox::Printer> printer(uint64_t handle)
	{
		std::lock_guard guard(lock);
		const auto found = table.find(handle);
		return found == table.end() || found->second.printer.name.empty() ? std::nullopt : std::optional(found->second.printer);
	}
	// The spooler itself has a handle with no printer's name.
	bool server(uint64_t handle)
	{
		std::lock_guard guard(lock);
		const auto found = table.find(handle);
		return found != table.end() && found->second.printer.name.empty();
	}
	uint32_t print(const Sandbox::Printer &printer, std::vector<uint8_t> document, int copies)
	{
		Open done{printer, std::move(document), 0, copies};
		{
			std::lock_guard guard(lock);
			done.job = ++jobs;
		}
		deliver(done);
		return done.job;
	}

private:
	struct Open {
		Sandbox::Printer printer;
		std::vector<uint8_t> bytes;
		uint32_t job = 0;
		// A PDF file made here, which the queue prints as any document, and how often.
		int copies = 0;
	};
	static void deliver(const Open &done)
	{
		const auto &target = done.printer.target;
		if (target.starts_with("file:")) {
			const std::filesystem::path folder = target.substr(5);
			std::error_code error;
			std::filesystem::create_directories(folder, error);
			char stamp[32];
			const auto now = std::time(nullptr);
			std::tm local{};
			localtime_r(&now, &local);
			std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &local);
			const auto file = folder / (std::string(stamp) + "-job" + std::to_string(done.job) + (done.copies ? ".pdf" : ".prn"));
			std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char *>(done.bytes.data()), std::streamsize(done.bytes.size()));
		}
		else if (target.starts_with("cups:")) {
			// lp reads the job from its standard input; the queue name is one argument, never a shell word.
			int pipe_ends[2];
			if (::pipe2(pipe_ends, O_CLOEXEC))
				return;
			posix_spawn_file_actions_t actions;
			posix_spawn_file_actions_init(&actions);
			posix_spawn_file_actions_adddup2(&actions, pipe_ends[0], 0);
			const auto queue = target.substr(5);
			std::vector<std::string> words{"lp", "-s", "-d", queue, done.copies ? "-n" : "-o", done.copies ? std::to_string(done.copies) : "raw"};
			std::vector<char *> arguments;
			for (auto &word : words)
				arguments.push_back(word.data());
			arguments.push_back(nullptr);
			pid_t child = 0;
			const bool started = posix_spawnp(&child, "lp", &actions, nullptr, arguments.data(), environ) == 0;
			posix_spawn_file_actions_destroy(&actions);
			::close(pipe_ends[0]);
			for (size_t sent = 0; started && sent < done.bytes.size();) {
				const auto written = ::write(pipe_ends[1], done.bytes.data() + sent, done.bytes.size() - sent);
				if (written <= 0)
					break;
				sent += size_t(written);
			}
			::close(pipe_ends[1]);
			if (started)
				::waitpid(child, nullptr, 0);
		}
	}
	std::mutex lock;
	std::map<uint64_t, Open> table;
	uint64_t next = 0x7e0000;
	uint32_t jobs = 0;
};

PrinterJobs &printer_jobs()
{
	static PrinterJobs jobs;
	return jobs;
}

std::optional<Sandbox::Printer> opened_printer(uint64_t handle) { return printer_jobs().printer(handle); }

bool opened_server(uint64_t handle) { return printer_jobs().server(handle); }

uint32_t print_document(const Sandbox::Printer &printer, std::vector<uint8_t> document, int copies)
{
	return printer_jobs().print(printer, std::move(document), copies);
}


// The brush a fill names: a handle, or a small integer that is a system color's index plus one.
static const DesktopBrush &fill_brush(const DesktopObjects &objects, uint64_t name)
{
	const uint64_t handle = name && name <= 31 ? objects.system_brush(int32_t(name - 1)) : name;
	const auto *brush = objects.brush(handle);
	if (!brush)
		throw uint32_t(handle > 0 && handle <= 32 ? 120 : 6);
	objects.show_brush(name);
	return *brush;
}

void NativeDesktop::draw_left(const uint64_t *record)
{
	auto *const dc = objects.drawn_dc(record[1]);
	if (!dc)
		return;
	const auto number = [record](size_t word) { return int32_t(uint32_t(record[word])); };
	bool changed = false;
	try {
		switch (record[0]) {
		case DrawingQueue::move:
			dc->position_x = number(2);
			dc->position_y = number(3);
			break;
		case DrawingQueue::line: {
			Painter painter(objects, *dc);
			Painter::Stroke stroke;
			painter.line(dc->position_x, dc->position_y, number(2), number(3), selected_pen(objects, *dc), false, stroke);
			changed = painter.changed();
			dc->position_x = number(2);
			dc->position_y = number(3);
			break;
		}
		case DrawingQueue::copy:
			if (auto *const source = objects.drawn_dc(record[6]))
				changed = blit(objects, *dc, number(2), number(3), number(4), number(5), source, number(7), number(8), number(4), number(5), rop_srccopy);
			break;
		case DrawingQueue::paint:
			changed = blit(objects, *dc, number(2), number(3), number(4), number(5), nullptr, 0, 0, number(4), number(5), uint32_t(record[6]));
			break;
		case DrawingQueue::fill: {
			int32_t area[4];
			std::memcpy(area, &record[2], sizeof area);
			Painter painter(objects, *dc);
			painter.fill(area[0], area[1], area[2], area[3], fill_brush(objects, record[6]));
			changed = painter.changed();
			break;
		}
		}
	} catch (const uint32_t &) {
		// The call had its answer already.
	}
	if (changed && dc->window && dc->leased)
		drew(*dc);
}

void NativeDesktop::register_canvas_api([[maybe_unused]] ApiRegistry &registry)
{
#ifdef RAVEN_SKIA
	// RavenCanvasShow(surface, dc, x, y): a surface of Direct2D's put into a context at a logical point, as SetDIBitsToDevice puts its
	// pixels there, straight from where they were drawn. Zero, with nothing drawn, for a context that takes them only another way: one
	// that records a metafile or whose bitmap has no 32-bit pixels.
	registry.add("RavenCanvasShow", 4, [this](ApiCall &call) {
		const DesktopScope scope;
		auto *dc = objects.dc(call[1]);
		if (!dc || dc->recorder) {
			call.ret(0);
			return;
		}
		try {
			Painter painter(objects, *dc);
			const auto corner = DeviceMap(*dc).point(call.i32(2), call.i32(3));
			const int64_t x = int64_t(corner[0]) + dc->origin_x, y = int64_t(corner[1]) + dc->origin_y;
			const bool shown = painter.bitmap.depth == 32 && canvas::look(call.u32(0), [&](const uint32_t *pixels, size_t stride, uint32_t width, uint32_t height) {
				place_image(painter, {pixels, stride, int32_t(width), int32_t(height), true}, x, y, x, y, x + width, y + height);
			});
			if (painter.changed() && dc->window && dc->leased && updated)
				drew(*dc);
			call.ret(shown);
		} catch (const uint32_t &) {
			call.ret(0);
		}
	});
#endif
}

void NativeDesktop::register_gdi_api(ApiRegistry &registry)
{
	// Marks the window behind a leased DC as changed so the next message retrieval presents it.
	const auto touched = [this](const DesktopDC &dc) {
		if (dc.window && dc.leased && updated)
			drew(dc);
	};
	const auto require_dc = [this](const ApiCall &call, size_t index) -> DesktopDC & {
		auto *dc = objects.dc(call[index]);
		if (!dc)
			throw uint32_t(6);
		return *dc;
	};
	// Runs a drawing handler, translating thrown Windows errors into last-error and a zero return.
	const auto guarded = [](ApiCall &call, uint64_t failure, const std::function<void()> &body) {
		try {
			body();
		} catch (const uint32_t &error) {
			call.fail(error, failure);
		} catch (const std::bad_alloc &) {
			call.fail(8, failure);
		}
	};

	// ---- device context state ----
	registry.add("SaveDC", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			DesktopDCState state;
			state.bitmap = dc.bitmap; state.font = dc.font; state.brush = dc.brush; state.pen = dc.pen;
			state.clip = dc.clip; state.application_clip = dc.application_clip; state.meta_clip = dc.meta_clip; state.bounds = dc.bounds;
			state.text_color = dc.text_color; state.background_color = dc.background_color; state.background_mode = dc.background_mode;
			state.rop2 = dc.rop2; state.text_align = dc.text_align; state.poly_fill = dc.poly_fill;
			state.origin_x = dc.origin_x; state.origin_y = dc.origin_y; state.position_x = dc.position_x; state.position_y = dc.position_y;
			state.brush_org_x = dc.brush_org_x; state.brush_org_y = dc.brush_org_y; state.window_org_x = dc.window_org_x;
			state.window_org_y = dc.window_org_y; state.viewport_org_x = dc.viewport_org_x; state.viewport_org_y = dc.viewport_org_y;
			state.graphics_mode = dc.graphics_mode; state.stretch_mode = dc.stretch_mode; state.arc_direction = dc.arc_direction; state.coordinates = dc.coordinates; state.world = dc.world;
			state.spacing = dc.spacing; state.miter_limit = dc.miter_limit;
			state.mapping = dc.mapping; state.mapped = dc.mapped; state.user_dx = dc.user_dx; state.user_dy = dc.user_dy;
			dc.saved.push_back(std::move(state));
			call.ret(dc.saved.size());
		});
	});
	registry.add("RestoreDC", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const int32_t requested = call.i32(1);
			const int64_t index = requested < 0 ? int64_t(dc.saved.size()) + requested : int64_t(requested) - 1;
			if (index < 0 || index >= int64_t(dc.saved.size()))
				throw uint32_t(87);
			const auto state = dc.saved[size_t(index)];
			dc.saved.resize(size_t(index));
			// Objects deleted while saved cannot be reselected; the DC keeps what it has.
			if (objects.font(state.font)) objects.select_font(call[0], state.font);
			if (objects.brush(state.brush)) objects.select_brush(call[0], state.brush);
			if (objects.pen(state.pen)) objects.select_pen(call[0], state.pen);
			dc.clip = state.clip; dc.application_clip = state.application_clip; dc.meta_clip = state.meta_clip; dc.bounds = state.bounds;
			dc.text_color = state.text_color; dc.background_color = state.background_color; dc.background_mode = state.background_mode;
			dc.rop2 = state.rop2; dc.text_align = state.text_align; dc.poly_fill = state.poly_fill;
			dc.origin_x = state.origin_x; dc.origin_y = state.origin_y; dc.position_x = state.position_x; dc.position_y = state.position_y;
			dc.brush_org_x = state.brush_org_x; dc.brush_org_y = state.brush_org_y; dc.window_org_x = state.window_org_x;
			dc.window_org_y = state.window_org_y; dc.viewport_org_x = state.viewport_org_x; dc.viewport_org_y = state.viewport_org_y;
			dc.graphics_mode = state.graphics_mode; dc.stretch_mode = state.stretch_mode; dc.arc_direction = state.arc_direction; dc.coordinates = state.coordinates; dc.world = state.world;
			dc.spacing = state.spacing; dc.miter_limit = state.miter_limit;
			move_path(dc, state.user_dx, state.user_dy);
			dc.mapping = state.mapping; dc.mapped = state.mapped; dc.user_dx = state.user_dx; dc.user_dy = state.user_dy;
			call.ret(1);
		});
	});
	registry.add("SetGraphicsMode", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const uint32_t mode = call.u32(1);
			if (mode != 1 && mode != 2)
				throw uint32_t(87);
			// Leaving the advanced mode drops a world transform that is not the identity, as Windows refuses to keep one.
			if (mode == 1 && dc.world != std::array<float, 6>{1, 0, 0, 1, 0, 0})
				throw uint32_t(87);
			const auto previous = dc.graphics_mode;
			dc.graphics_mode = mode;
			call.ret(previous);
		});
	});
	// Whether coordinates count from the last point: kept, and like Windows used by nothing.
	registry.add("GetRelAbs", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] { call.ret(require_dc(call, 0).coordinates); });
	});
	registry.add("SetRelAbs", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] { call.ret(std::exchange(require_dc(call, 0).coordinates, call.u32(1))); });
	});
	registry.add("GetGraphicsMode", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] { call.ret(require_dc(call, 0).graphics_mode); });
	});
	registry.add("SetTextAlign", 2, [=, this](ApiCall &call) {
		guarded(call, clr_invalid, [&] {
			auto &dc = require_dc(call, 0);
			const auto previous = dc.text_align;
			dc.text_align = call.u32(1);
			call.ret(previous);
		});
	});
	registry.add("GetTextAlign", 1, [=, this](ApiCall &call) {
		guarded(call, clr_invalid, [&] { call.ret(require_dc(call, 0).text_align); });
	});
	registry.add("SetPolyFillMode", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			if (call.u32(1) != 1 && call.u32(1) != 2)
				throw uint32_t(87);
			const auto previous = dc.poly_fill;
			dc.poly_fill = call.u32(1);
			call.ret(previous);
		});
	});
	registry.add("GetPolyFillMode", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] { call.ret(require_dc(call, 0).poly_fill); });
	});
	registry.add("GetROP2", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] { call.ret(require_dc(call, 0).rop2); });
	});
	// BLACKONWHITE, WHITEONBLACK, COLORONCOLOR or HALFTONE; the previous mode comes back.
	registry.add("SetStretchBltMode", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const uint32_t mode = call.u32(1);
			if (mode < 1 || mode > 4)
				throw uint32_t(87);
			call.ret(std::exchange(dc.stretch_mode, mode));
		});
	});
	registry.add("GetStretchBltMode", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] { call.ret(require_dc(call, 0).stretch_mode); });
	});
	registry.add("SetBrushOrgEx", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			write_point(call, call[3], dc.brush_org_x, dc.brush_org_y);
			dc.brush_org_x = call.i32(1);
			dc.brush_org_y = call.i32(2);
			call.ret(1);
		});
	});
	registry.add("GetBrushOrgEx", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			write_point(call, call[1], dc.brush_org_x, dc.brush_org_y);
			call.ret(1);
		});
	});
	registry.add("GetNearestColor", 2, [=, this](ApiCall &call) {
		guarded(call, clr_invalid, [&] {
			require_dc(call, 0);
			call.ret(call.u32(1) & 0xffffff);
		});
	});
	// LOGPALETTE: the version and the count as words, then red, green, blue and flags for each entry.
	registry.add("CreatePalette", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const uint32_t count = call.load<uint16_t>(call[0] + 2);
			if (!count || call.load<uint16_t>(call[0]) != 0x300)
				throw uint32_t(87);
			DesktopPalette palette;
			palette.entries.resize(count);
			for (uint32_t i = 0; i < count; ++i)
				palette.entries[i] = call.load<uint32_t>(call[0] + 4 + uint64_t(i) * 4) & 0xffffff;
			const auto handle = objects.add(std::move(palette));
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		});
	});
	// The 256 colours GDI halftones to: the ten fixed colours at each end, a 6x6x6 cube and a grey ramp between them.
	registry.add("CreateHalftonePalette", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			static constexpr uint32_t first[10] = {0x000000, 0x000080, 0x008000, 0x008080, 0x800000, 0x800080, 0x808000, 0xc0c0c0, 0xc0dcc0, 0xf0caa6};
			static constexpr uint32_t last[10] = {0xf0fbff, 0xa4a0a0, 0x808080, 0x0000ff, 0x00ff00, 0x00ffff, 0xff0000, 0xff00ff, 0xffff00, 0xffffff};
			DesktopPalette palette;
			palette.entries.assign(first, first + 10);
			for (uint32_t b = 0; b < 6; ++b)
				for (uint32_t g = 0; g < 6; ++g)
					for (uint32_t r = 0; r < 6; ++r)
						palette.entries.push_back(r * 51 | g * 51 << 8 | b * 51 << 16);
			for (uint32_t i = 1; i <= 20; ++i) {
				const uint32_t grey = i * 255 / 21;
				palette.entries.push_back(grey | grey << 8 | grey << 16);
			}
			palette.entries.insert(palette.entries.end(), last, last + 10);
			const auto handle = objects.add(std::move(palette));
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		});
	});
	registry.add("GetPaletteEntries", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto *palette = objects.palette(call[0]);
			if (!palette)
				throw uint32_t(6);
			const size_t total = palette->entries.size(), start = call.u32(1);
			if (!call[3]) {
				call.ret(total);
				return;
			}
			const size_t take = start < total ? std::min<size_t>(call.u32(2), total - start) : 0;
			for (size_t i = 0; i < take; ++i)
				call.store<uint32_t>(call[3] + i * 4, palette->entries[start + i]);
			call.ret(take);
		});
	});
	registry.add("GetNearestPaletteIndex", 2, [=, this](ApiCall &call) {
		guarded(call, clr_invalid, [&] {
			const auto *palette = objects.palette(call[0]);
			if (!palette)
				throw uint32_t(6);
			const uint32_t wanted = call.u32(1);
			size_t best = 0;
			int64_t closest = INT64_MAX;
			for (size_t i = 0; i < palette->entries.size(); ++i) {
				const uint32_t have = palette->entries[i];
				const int64_t r = int64_t(have & 255) - int64_t(wanted & 255), g = int64_t((have >> 8) & 255) - int64_t((wanted >> 8) & 255), b = int64_t((have >> 16) & 255) - int64_t((wanted >> 16) & 255);
				const int64_t distance = r * r + g * g + b * b;
				if (distance < closest) {
					closest = distance;
					best = i;
				}
			}
			call.ret(best);
		});
	});
	registry.add("RealizePalette", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			require_dc(call, 0);
			call.ret(0);
		});
	});
	registry.add("SelectPalette", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			require_dc(call, 0);
			call.ret(0);
		});
	});
	registry.add("GetPixel", 3, [=, this](ApiCall &call) {
		guarded(call, clr_invalid, [&] {
			auto &dc = require_dc(call, 0);
			Painter painter(objects, dc);
			const int64_t x = int64_t(call.i32(1)) + dc.origin_x, y = int64_t(call.i32(2)) + dc.origin_y;
			call.ret(painter.visible(x, y) ? painter.read(x, y) : clr_invalid);
		});
	});
	registry.add("SetPixel", 4, [=, this](ApiCall &call) {
		guarded(call, clr_invalid, [&] {
			auto &dc = require_dc(call, 0);
			const auto at = DeviceMap(dc).point(call.i32(1), call.i32(2));
			const int64_t x = int64_t(at[0]) + dc.origin_x, y = int64_t(at[1]) + dc.origin_y;
			Painter painter(objects, dc);
			if (!painter.plot(x, y, call.u32(3) & 0xffffff))
				throw uint32_t(87);
			touched(dc);
			// The colour the surface could hold of the one asked for.
			call.ret(painter.read(x, y));
		});
	});

	// ---- stock objects ----
	registry.add("GetStockObject", 1, [=, this](ApiCall &call) {
		const uint32_t index = call.u32(0);
		if (index < 6) call.ret(desktop_stock_brush + index);
		else if (index <= 8) call.ret(desktop_stock_pen + index - 6);
		else if (index == 18) call.ret(desktop_stock_brush + 6);
		else if (index == 19) call.ret(desktop_stock_pen + 3);
		else if (index == 10 || index == 11 || index == 16) call.ret(desktop_fixed_font);
		else if (index == 12 || index == 17 || index == 14) call.ret(desktop_gui_font);
		else if (index == 13) call.ret(desktop_system_font);
		else if (index == 15) call.ret(0x7fff0001);
		else if (index == 20) call.ret(0x7fff0002);
		else call.fail(87);
	});
	registry.add("SetDCBrushColor", 2, [=, this](ApiCall &call) {
		guarded(call, clr_invalid, [&] {
			require_dc(call, 0);
			call.ret(objects.set_dc_brush_color(call.u32(1) & 0xffffff));
		});
	});
	registry.add("SetDCPenColor", 2, [=, this](ApiCall &call) {
		guarded(call, clr_invalid, [&] {
			require_dc(call, 0);
			call.ret(objects.set_dc_pen_color(call.u32(1) & 0xffffff));
		});
	});

	// ---- brushes and pens ----
	// LOGBRUSH: style, color, then a hatch index or bitmap handle that is as wide as the program's pointers.
	registry.add("CreateBrushIndirect", 1, [=, this, &registry](ApiCall &call) {
		guarded(call, 0, [&] {
			if (!call[0])
				throw uint32_t(87);
			const auto style = call.load<uint32_t>(call[0]);
			const auto color = call.load<uint32_t>(call[0] + 4) & 0xffffff;
			const uint64_t detail = call.process.mode() == NativeMode::x86 ? call.load<uint32_t>(call[0] + 8) : call.load<uint64_t>(call[0] + 8);
			DesktopBrush brush;
			switch (style) {
			case 0:
				brush.color = color;
				break;
			case 1:
				brush.hollow = true;
				break;
			case 2:
				if (detail > 5)
					throw uint32_t(87);
				brush.color = color;
				brush.style = 2;
				brush.hatch = uint32_t(detail);
				break;
			case 3: {
				// A pattern brush takes the bitmap named by the third member.
				const auto entry = registry.find("CreatePatternBrush");
				if (!entry)
					throw uint32_t(120);
				ApiCall inner(call.process, call.environment, {detail});
				entry->second(inner);
				call.ret(inner.result);
				return;
			}
			default:
				throw uint32_t(120);
			}
			const auto handle = objects.add(brush);
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		});
	});
	registry.add("CreateHatchBrush", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			if (call.u32(0) > 5)
				throw uint32_t(87);
			DesktopBrush brush;
			brush.color = call.u32(1) & 0xffffff;
			brush.style = 2;
			brush.hatch = call.u32(0);
			const auto handle = objects.add(brush);
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		});
	});
	registry.add("CreatePatternBrush", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto *bitmap = objects.bitmap(call[0]);
			if (!bitmap)
				throw uint32_t(6);
			DesktopBrush brush;
			brush.style = 3;
			brush.pattern_width = bitmap->width;
			brush.pattern_height = bitmap->height;
			brush.pattern_mono = bitmap->depth == 1;
			brush.pattern.assign(size_t(bitmap->width) * bitmap->height, 0);
			const auto pixels = bitmap->pixels();
			for (uint32_t y = 0; y < bitmap->height; ++y)
				for (uint32_t x = 0; x < bitmap->width; ++x) {
					const size_t row = bitmap->top_down ? y : bitmap->height - 1 - y;
					uint32_t value;
					if (bitmap->depth == 1) {
						const size_t stride = ((size_t(bitmap->width) + 15) / 16) * 2;
						value = (pixels[row * stride + x / 8] >> (7 - x % 8)) & 1;
					} else {
						const auto *p = &pixels[(row * bitmap->width + x) * 4];
						value = uint32_t(p[2]) | uint32_t(p[1]) << 8 | uint32_t(p[0]) << 16;
					}
					brush.pattern[size_t(y) * bitmap->width + x] = value;
				}
			const auto handle = objects.add(std::move(brush));
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		});
	});
	const auto make_pen = [this](uint32_t style, int32_t width, uint32_t color, bool geometric) {
		DesktopPen pen;
		pen.color = color & 0xffffff;
		pen.style = style;
		pen.hollow = style == 5;
		pen.width = width;
		pen.geometric = geometric;
		const auto handle = objects.add(pen);
		if (!handle)
			throw uint32_t(8);
		return handle;
	};
	registry.add("CreatePen", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			if ((call.u32(0) & 0xff) > 6 || call.i32(1) < 0)
				throw uint32_t(87);
			call.ret(make_pen(call.u32(0) & 0xff, call.i32(1), call.u32(2), false));
		});
	});
	registry.add("CreatePenIndirect", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto style = call.load<uint32_t>(call[0]);
			if ((style & 0xff) > 6)
				throw uint32_t(87);
			call.ret(make_pen(style & 0xff, call.load<int32_t>(call[0] + 4), call.load<uint32_t>(call[0] + 12), false));
		});
	});
	registry.add("ExtCreatePen", 5, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto style = call.u32(0);
			const bool geometric = (style & 0xf0000) == 0x10000;
			if ((style & 0xff) > 7 || !call[2])
				throw uint32_t(87);
			call.ret(make_pen(std::min<uint32_t>(style & 0xff, 6), int32_t(call.u32(1)), call.load<uint32_t>(call[2] + 4), geometric));
		});
	});

	// ---- bitmaps ----
	registry.add("CreateBitmap", 5, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const int32_t width = call.i32(0), height = call.i32(1);
			const uint32_t planes = call.u32(2), bits_per_pixel = call.u32(3);
			if (width <= 0 || height <= 0 || width > 16384 || height > 16384 || planes != 1 ||
				!(bits_per_pixel == 1 || bits_per_pixel == 4 || bits_per_pixel == 8 || bits_per_pixel == 16 || bits_per_pixel == 24 || bits_per_pixel == 32))
				throw uint32_t(87);
			const auto handle = allocate_bitmap(uint32_t(width), uint32_t(height), bits_per_pixel == 1 ? 1 : 32, false, true);
			if (!handle)
				return;
			auto *bitmap = objects.bitmap(handle);
			if (call[4]) {
				// DDB bits are word-aligned rows, top row first.
				const size_t stride = ((size_t(width) * bits_per_pixel + 15) / 16) * 2;
				const auto source = call.read(call[4], stride * size_t(height));
				auto destination = bitmap->pixels();
				// Monochrome rows are kept as they come, the bits behind the last pixel too.
				if (bits_per_pixel == 1)
					std::copy_n(source.begin(), std::min(source.size(), destination.size()), destination.begin());
				for (int32_t y = 0; y < height && bits_per_pixel != 1; ++y)
					for (int32_t x = 0; x < width; ++x) {
						const uint8_t *line = source.data() + size_t(y) * stride;
						uint8_t blue = 0, green = 0, red = 0;
						switch (bits_per_pixel) {
						case 32: blue = line[x * 4]; green = line[x * 4 + 1]; red = line[x * 4 + 2]; break;
						case 24: blue = line[x * 3]; green = line[x * 3 + 1]; red = line[x * 3 + 2]; break;
						case 16: {
							const uint32_t word = line[x * 2] | (uint32_t(line[x * 2 + 1]) << 8);
							const uint32_t color = color_of_word(word, false);
							red = uint8_t(color_red(color)); green = uint8_t(color_green(color)); blue = uint8_t(color_blue(color));
							break;
						}
						default: {
							const uint32_t shift = bits_per_pixel == 8 ? 0 : (x % 2 ? 0 : 4);
							const uint32_t index = bits_per_pixel == 8 ? line[x] : (line[x / 2] >> shift) & 15;
							blue = green = red = uint8_t(index * 255 / (bits_per_pixel == 8 ? 255 : 15));
						}
						}
						auto *p = &destination[(size_t(y) * width + x) * 4];
						p[0] = blue; p[1] = green; p[2] = red; p[3] = 0;
					}
			} else if (bitmap->depth == 1) {
				// Uninitialized monochrome bitmaps start black.
			}
			call.ret(handle);
		});
	});
	registry.add("SetBitmapDimensionEx", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto *bitmap = objects.bitmap(call[0]);
			if (!bitmap)
				throw uint32_t(6);
			if (call[3]) {
				call.store<int32_t>(call[3], bitmap->dimension_x);
				call.store<int32_t>(call[3] + 4, bitmap->dimension_y);
			}
			bitmap->dimension_x = call.i32(1);
			bitmap->dimension_y = call.i32(2);
			call.ret(1);
		});
	});
	registry.add("GetBitmapDimensionEx", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto *bitmap = objects.bitmap(call[0]);
			if (!bitmap || !call[1])
				throw uint32_t(bitmap ? 87 : 6);
			call.store<int32_t>(call[1], bitmap->dimension_x);
			call.store<int32_t>(call[1] + 4, bitmap->dimension_y);
			call.ret(1);
		});
	});
	registry.add("SetBitmapBits", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto *bitmap = objects.bitmap(call[0]);
			if (!bitmap)
				throw uint32_t(6);
			auto pixels = bitmap->pixels();
			const size_t size = std::min<size_t>(call.u32(1), pixels.size());
			const auto data = call.read(call[2], size);
			if (bitmap->top_down || bitmap->depth == 1) {
				std::copy(data.begin(), data.end(), pixels.begin());
			} else {
				const size_t stride = size_t(bitmap->width) * 4;
				for (size_t offset = 0; offset < size; ++offset) {
					const size_t row = offset / stride;
					pixels[(bitmap->height - 1 - row) * stride + offset % stride] = data[offset];
				}
			}
			call.ret(size);
		});
	});

	// ---- regions ----
	const auto box_region = [](int32_t left, int32_t top, int32_t right, int32_t bottom) {
		DesktopRegion region;
		if (right > left && bottom > top)
			region.add({left, top, right, bottom});
		return region;
	};
	const auto adopt = [this](DesktopRegion region, ApiCall &call) {
		const auto handle = objects.add(std::move(region));
		if (!handle)
			throw uint32_t(8);
		call.ret(handle);
	};
	registry.add("CreateRectRgnIndirect", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto rect = read_rect(call, call[0]);
			adopt(box_region(std::min(rect.left, rect.right), std::min(rect.top, rect.bottom), std::max(rect.left, rect.right), std::max(rect.top, rect.bottom)), call);
		});
	});
	const auto rounded_region = [](int64_t left, int64_t top, int64_t right, int64_t bottom, int32_t corner_x, int32_t corner_y) {
		if (right <= left || bottom <= top || right - left > 16384 || bottom - top > 16384)
			throw uint32_t(87);
		DesktopRegion region;
		const double rx = std::min<double>(std::abs(corner_x), double(right - left)) / 2.0, ry = std::min<double>(std::abs(corner_y), double(bottom - top)) / 2.0;
		for (int64_t y = top; y < bottom; ++y) {
			const double row = double(y - top) + 0.5;
			double inset = 0;
			const double height = double(bottom - top);
			double dy = row < ry ? ry - row : row > height - ry ? row - (height - ry) : 0;
			if (dy > 0 && ry > 0)
				inset = rx - rx * std::sqrt(std::max(0.0, 1.0 - (dy / ry) * (dy / ry)));
			region.add({int32_t(left + std::floor(inset + 0.5)), int32_t(y), int32_t(right - std::floor(inset + 0.5)), int32_t(y + 1)});
		}
		return region;
	};
	// An ellipse is a rounded rectangle whose corners take the whole box.
	registry.add("CreateEllipticRgn", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const int64_t left = call.i32(0), top = call.i32(1), right = call.i32(2), bottom = call.i32(3);
			adopt(rounded_region(std::min(left, right), std::min(top, bottom), std::max(left, right), std::max(top, bottom), INT32_MAX, INT32_MAX), call);
		});
	});
	registry.add("CreateEllipticRgnIndirect", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto rect = read_rect(call, call[0]);
			adopt(rounded_region(std::min(rect.left, rect.right), std::min(rect.top, rect.bottom), std::max(rect.left, rect.right), std::max(rect.top, rect.bottom), INT32_MAX, INT32_MAX), call);
		});
	});
	registry.add("OffsetClipRgn", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			// Without a clipping region there is nothing to move, and the answer is the plain rectangle of the whole surface.
			if (!dc.application_clip) {
				call.ret(2);
				return;
			}
			auto moved = *dc.application_clip;
			moved.offset(call.i32(1), call.i32(2));
			const auto kind = moved.complexity();
			if (!objects.select_clip(call[0], std::move(moved)))
				throw uint32_t(8);
			call.ret(kind);
		});
	});
	registry.add("CreateRoundRectRgn", 6, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto region = rounded_region(call.i32(0), call.i32(1), call.i32(2), call.i32(3), call.i32(4), call.i32(5));
			adopt(std::move(region), call);
		});
	});
	registry.add("CreatePolygonRgn", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const int32_t count = call.i32(1);
			if (count < 3 || count > 65536)
				throw uint32_t(87);
			std::vector<std::array<double, 2>> points;
			for (int32_t i = 0; i < count; ++i) {
				const auto point = read_point(call, call[0] + uint64_t(i) * 8);
				points.push_back({double(point.x), double(point.y)});
			}
			adopt(polygon_region({points}, call.u32(2) != 2), call);
		});
	});
	// ---- paths ----
	// BeginPath opens a bracket in which PolyDraw records figures instead of drawing; EndPath closes it, AbortPath drops it.
	registry.add("BeginPath", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			require_dc(call, 0).path = DesktopDC::Path{};
			call.ret(1);
		});
	});
	registry.add("EndPath", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			if (!dc.path || !dc.path->open)
				throw uint32_t(1003);
			dc.path->open = false;
			call.ret(1);
		});
	});
	registry.add("AbortPath", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			require_dc(call, 0).path.reset();
			call.ret(1);
		});
	});
	registry.add("CloseFigure", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			if (!dc.path || !dc.path->open || dc.path->figures.empty())
				throw uint32_t(1003);
			auto &figure = dc.path->figures.back();
			if (!figure.empty()) {
				figure.push_back(figure.front());
				// The next point starts a figure of its own.
				dc.path->figures.push_back({});
			}
			call.ret(1);
		});
	});
	// PolyDraw(dc, points, types, count): PT_MOVETO (6) starts a figure, PT_LINETO (2) and three PT_BEZIERTO (4) points extend it, and
	// PT_CLOSEFIGURE (1) on a point closes it. Inside a path bracket the figures are recorded; outside they are stroked with the pen.
	registry.add("PolyDraw", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const int32_t count = call.i32(3);
			if (count < 0 || count > 65536 || (count && (!call[1] || !call[2])))
				throw uint32_t(87);
			const auto types = call.read(call[2], size_t(count));
			std::vector<std::vector<std::array<double, 2>>> figures;
			std::array<double, 2> current{double(dc.position_x), double(dc.position_y)};
			bool closed = true;
			const auto point_at = [&](int32_t index) {
				const auto point = read_point(call, call[1] + uint64_t(index) * 8);
				return std::array<double, 2>{double(point.x), double(point.y)};
			};
			const auto extend = [&](const std::array<double, 2> &point) {
				if (closed)
					figures.push_back({current});
				closed = false;
				figures.back().push_back(point);
				current = point;
			};
			for (int32_t index = 0; index < count; ++index) {
				const uint8_t type = types[size_t(index)] & ~1;
				if (type == 6) {
					current = point_at(index);
					closed = true;
				} else if (type == 2) {
					extend(point_at(index));
				} else if (type == 4 && index + 2 < count && (types[size_t(index) + 1] & ~1) == 4 && (types[size_t(index) + 2] & ~1) == 4) {
					// A cubic Bezier from the current point, flattened into short lines.
					const auto start = current, first = point_at(index), second = point_at(index + 1), end = point_at(index + 2);
					for (int step = 1; step <= 16; ++step) {
						const double t = step / 16.0, u = 1 - t;
						extend({u * u * u * start[0] + 3 * u * u * t * first[0] + 3 * u * t * t * second[0] + t * t * t * end[0],
							u * u * u * start[1] + 3 * u * u * t * first[1] + 3 * u * t * t * second[1] + t * t * t * end[1]});
					}
					index += 2;
				} else {
					throw uint32_t(87);
				}
				if ((types[size_t(index)] & 1) && !closed && !figures.empty()) {
					current = figures.back().front();
					figures.back().push_back(current);
					closed = true;
				}
			}
			dc.position_x = int32_t(std::lround(current[0]));
			dc.position_y = int32_t(std::lround(current[1]));
			if (dc.path && dc.path->open) {
				for (auto &figure : figures)
					if (figure.size() > 2 && figure.front() == figure.back()) {
						figure.pop_back();
						record_figure(dc, std::move(figure), true);
					} else {
						record_figure(dc, std::move(figure), false);
					}
				call.ret(1);
				return;
			}
			Painter painter(objects, dc);
			for (const auto &figure : figures) {
				std::vector<std::pair<int32_t, int32_t>> points;
				for (const auto &point : figure)
					points.push_back({int32_t(std::lround(point[0])), int32_t(std::lround(point[1]))});
				painter.polyline(points, selected_pen(objects, dc), false);
			}
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	// FillPath, StrokePath and StrokeAndFillPath(dc): the finished path filled with the brush as the polygon fill mode says, its figures
	// outlined with the pen, or both, which closes them; the path is used up.
	const auto draw_path = [=, this](ApiCall &call, bool fill, bool stroke) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			if (!dc.path || dc.path->open)
				throw uint32_t(1003);
			const auto figures = std::move(dc.path->figures);
			dc.path.reset();
			Painter painter(objects, dc);
			if (fill) {
				const auto &brush = selected_brush(objects, dc);
				for (const auto &box : polygon_region(figures, dc.poly_fill != 2).rectangles())
					painter.fill(box.left, box.top, box.right, box.bottom, brush);
			}
			if (stroke)
				for (const auto &figure : figures) {
					std::vector<std::pair<int32_t, int32_t>> points;
					for (const auto &point : figure)
						points.push_back({int32_t(std::lround(point[0])), int32_t(std::lround(point[1]))});
					if (points.size() > 1)
						painter.polyline(points, selected_pen(objects, dc), fill);
				}
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	};
	registry.add("FillPath", 1, [draw_path](ApiCall &call) { draw_path(call, true, false); });
	registry.add("StrokePath", 1, [draw_path](ApiCall &call) { draw_path(call, false, true); });
	registry.add("StrokeAndFillPath", 1, [draw_path](ApiCall &call) { draw_path(call, true, true); });
	// PathToRegion(dc): the region the closed path covers in device coordinates, filled as the polygon fill mode says; the path is used up.
	registry.add("PathToRegion", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			if (!dc.path || dc.path->open)
				throw uint32_t(1003);
			auto figures = std::move(dc.path->figures);
			dc.path.reset();
			const double dx = dc.user_dx, dy = dc.user_dy;
			for (auto &figure : figures)
				for (auto &point : figure) {
					point[0] += dx;
					point[1] += dy;
				}
			adopt(polygon_region(figures, dc.poly_fill != 2), call);
		});
	});
	// SelectClipPath(dc, mode): the closed path becomes the clipping region, combined with the clipping the program set as
	// ExtSelectClipRgn combines; the path is used up.
	registry.add("SelectClipPath", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto mode = call.u32(1);
			if (mode < 1 || mode > 5)
				throw uint32_t(87);
			if (!dc.path || dc.path->open)
				throw uint32_t(1003);
			auto figures = std::move(dc.path->figures);
			dc.path.reset();
			const double dx = dc.user_dx, dy = dc.user_dy;
			for (auto &figure : figures)
				for (auto &point : figure) {
					point[0] += dx;
					point[1] += dy;
				}
			auto region = polygon_region(figures, dc.poly_fill != 2);
			std::optional<DesktopRegion> value;
			if (mode == 5 || !dc.application_clip) {
				value = std::move(region);
			} else {
				DesktopRegion next;
				next.combine(*dc.application_clip, region, mode);
				value = std::move(next);
			}
			if (!objects.select_clip(call[0], std::move(value)))
				throw uint32_t(8);
			call.ret(1);
		});
	});
	registry.add("ExtCreateRegion", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			if (call.u32(1) < 32 || !call[2])
				throw uint32_t(87);
			// RGNDATA: RGNDATAHEADER (dwSize, iType, nCount, nRgnSize, rcBound) then RECTs.
			const auto header_size = call.load<uint32_t>(call[2]);
			const auto count = call.load<uint32_t>(call[2] + 8);
			if (header_size != 32 || count > 100000 || call.u32(1) < 32 + count * 16)
				throw uint32_t(87);
			DesktopRegion region;
			for (uint32_t i = 0; i < count; ++i) {
				const auto rect = read_rect(call, call[2] + 32 + uint64_t(i) * 16);
				if (rect.right > rect.left && rect.bottom > rect.top)
					region.add(rect);
			}
			adopt(std::move(region), call);
		});
	});
	registry.add("FillRgn", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto *region = objects.region(call[1]);
			const auto *brush = objects.brush(call[2]);
			if (!region || !brush)
				throw uint32_t(6);
			Painter painter(objects, dc);
			const auto bounds = region->bounds();
			for (int32_t y = bounds.top; y < bounds.bottom; ++y)
				for (int32_t x = bounds.left; x < bounds.right; ++x)
					if (region->contains(x, y))
						painter.fill(x, y, x + 1, y + 1, *brush);
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	registry.add("FrameRgn", 5, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto *region = objects.region(call[1]);
			const auto *brush = objects.brush(call[2]);
			if (!region || !brush)
				throw uint32_t(6);
			Painter painter(objects, dc);
			const int32_t w = std::max(1, call.i32(3)), h = std::max(1, call.i32(4));
			const auto bounds = region->bounds();
			for (int32_t y = bounds.top; y < bounds.bottom; ++y)
				for (int32_t x = bounds.left; x < bounds.right; ++x) {
					if (!region->contains(x, y))
						continue;
					const bool edge = !region->contains(x - w, y) || !region->contains(x + w, y) || !region->contains(x, y - h) || !region->contains(x, y + h);
					if (edge)
						painter.fill(x, y, x + 1, y + 1, *brush);
				}
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	registry.add("RectVisible", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto rect = read_rect(call, call[1]);
			Painter painter(objects, dc);
			bool any = false;
			for (int32_t y = rect.top; y < rect.bottom && !any; ++y)
				for (int32_t x = rect.left; x < rect.right && !any; ++x)
					any = painter.visible(int64_t(x) + dc.origin_x, int64_t(y) + dc.origin_y);
			call.ret(any);
		});
	});

	// ---- shapes ----
	// Inside a path bracket a shape is recorded as a figure of the path and nothing is drawn.
	const auto recording = [](const DesktopDC &dc) { return dc.path && dc.path->open; };
	registry.add("Rectangle", 5, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			int64_t left = call.i32(1), top = call.i32(2), right = call.i32(3), bottom = call.i32(4);
			if (right < left) std::swap(left, right);
			if (bottom < top) std::swap(top, bottom);
			const double x0 = double(left), y0 = double(top), x1 = double(right - 1), y1 = double(bottom - 1);
			if (recording(dc) && record_figure(dc, {{x1, y0}, {x0, y0}, {x0, y1}, {x1, y1}}, true)) {
				call.ret(1);
				return;
			}
			Painter painter(objects, dc);
			const auto &brush = selected_brush(objects, dc);
			const auto &pen = selected_pen(objects, dc);
			if (right > left && bottom > top) {
				if (!brush.hollow)
					painter.fill(left + (pen.hollow ? 0 : 1), top + (pen.hollow ? 0 : 1), right - (pen.hollow ? 0 : 1), bottom - (pen.hollow ? 0 : 1), brush);
				if (!pen.hollow) {
					const std::pair<int32_t, int32_t> corners[4] = {{int32_t(left), int32_t(top)}, {int32_t(right - 1), int32_t(top)},
						{int32_t(right - 1), int32_t(bottom - 1)}, {int32_t(left), int32_t(bottom - 1)}};
					painter.polyline(corners, pen, true);
				}
			}
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	registry.add("RoundRect", 7, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			if (recording(dc) && record_figure(dc, rounded_figure(call.i32(1), call.i32(2), call.i32(3), call.i32(4), std::abs(call.i32(5)), std::abs(call.i32(6))), true)) {
				call.ret(1);
				return;
			}
			Painter painter(objects, dc);
			painter.ellipse(call.i32(1), call.i32(2), call.i32(3), call.i32(4), std::abs(call.i32(5)), std::abs(call.i32(6)), true);
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	registry.add("Ellipse", 5, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			if (recording(dc) && record_figure(dc, rounded_figure(call.i32(1), call.i32(2), call.i32(3), call.i32(4), call.i32(3) - call.i32(1), call.i32(4) - call.i32(2)), true)) {
				call.ret(1);
				return;
			}
			Painter painter(objects, dc);
			painter.ellipse(call.i32(1), call.i32(2), call.i32(3), call.i32(4), 0, 0, false);
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	const auto read_points = [](const ApiCall &call, uint64_t address, int32_t count) {
		if (count < 0 || count > 65536)
			throw uint32_t(87);
		std::vector<std::pair<int32_t, int32_t>> points;
		points.reserve(size_t(count));
		const auto bytes = call.read(address, size_t(count) * 8);
		for (int32_t i = 0; i < count; ++i) {
			int32_t x, y;
			std::memcpy(&x, bytes.data() + size_t(i) * 8, 4);
			std::memcpy(&y, bytes.data() + size_t(i) * 8 + 4, 4);
			points.emplace_back(x, y);
		}
		return points;
	};
	const auto figure_of = [](std::span<const std::pair<int32_t, int32_t>> points) {
		Figure figure;
		for (const auto &[x, y] : points)
			figure.push_back({double(x), double(y)});
		return figure;
	};
	registry.add("Polygon", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto points = read_points(call, call[1], call.i32(2));
			if (points.size() < 2)
				throw uint32_t(87);
			if (recording(dc) && record_figure(dc, figure_of(points), true)) {
				call.ret(1);
				return;
			}
			Painter painter(objects, dc);
			painter.polygon(points);
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	registry.add("Polyline", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto points = read_points(call, call[1], call.i32(2));
			if (points.size() < 2)
				throw uint32_t(87);
			if (recording(dc) && record_figure(dc, figure_of(points), false)) {
				call.ret(1);
				return;
			}
			Painter painter(objects, dc);
			painter.polyline(points, selected_pen(objects, dc), false);
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	registry.add("PolylineTo", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			auto points = read_points(call, call[1], call.i32(2));
			if (points.empty())
				throw uint32_t(87);
			points.insert(points.begin(), {dc.position_x, dc.position_y});
			if (!recording(dc) || !record_figure(dc, figure_of(points), false)) {
				Painter painter(objects, dc);
				painter.polyline(points, selected_pen(objects, dc), false);
				if (painter.changed())
					touched(dc);
			}
			dc.position_x = points.back().first;
			dc.position_y = points.back().second;
			call.ret(1);
		});
	});
	registry.add("PolyPolyline", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const uint32_t polylines = call.u32(3);
			if (polylines > 4096)
				throw uint32_t(87);
			const auto counts = call.read(call[2], size_t(polylines) * 4);
			Painter painter(objects, dc);
			uint64_t cursor = call[1];
			for (uint32_t i = 0; i < polylines; ++i) {
				uint32_t count;
				std::memcpy(&count, counts.data() + size_t(i) * 4, 4);
				const auto points = read_points(call, cursor, int32_t(count));
				if (recording(dc) && !points.empty() && record_figure(dc, figure_of(points), false)) {
					cursor += uint64_t(count) * 8;
					continue;
				}
				painter.polyline(points, selected_pen(objects, dc), false);
				cursor += uint64_t(count) * 8;
			}
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	const auto store_position = [](ApiCall &call, uint64_t address, const DesktopDC &dc) {
		call.store<int32_t>(address, dc.position_x);
		call.store<int32_t>(address + 4, dc.position_y);
	};
	registry.add("GetCurrentPositionEx", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			store_position(call, call[1], require_dc(call, 0));
			call.ret(1);
		});
	});
	registry.add("MoveToEx", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			if (call[3])
				store_position(call, call[3], dc);
			dc.position_x = call.i32(1);
			dc.position_y = call.i32(2);
			call.ret(1);
		});
	});
	registry.add("LineTo", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const std::pair<int32_t, int32_t> ends[2] = {{dc.position_x, dc.position_y}, {call.i32(1), call.i32(2)}};
			if (!recording(dc) || !record_figure(dc, figure_of(ends), false)) {
				Painter painter(objects, dc);
				Painter::Stroke stroke;
				painter.line(ends[0].first, ends[0].second, ends[1].first, ends[1].second, selected_pen(objects, dc), false, stroke);
				if (painter.changed())
					touched(dc);
			}
			dc.position_x = call.i32(1);
			dc.position_y = call.i32(2);
			call.ret(1);
		});
	});

	// ---- block transfer ----
	const auto blit_to=[=, this](DesktopDC &destination, int32_t dx, int32_t dy, int32_t dw, int32_t dh, DesktopDC *source_dc,
		int32_t sx, int32_t sy, int32_t sw, int32_t sh, uint32_t rop) {
		if (blit(objects, destination, dx, dy, dw, dh, source_dc, sx, sy, sw, sh, rop))
			touched(destination);
	};
	registry.add("BitBlt", 9, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &destination = require_dc(call, 0);
			const uint32_t rop = call.u32(8);
			DesktopDC *source = call[5] ? objects.dc(call[5]) : nullptr;
			if (call[5] && !source)
				throw uint32_t(6);
			blit_to(destination, call.i32(1), call.i32(2), call.i32(3), call.i32(4), source, call.i32(6), call.i32(7), call.i32(3), call.i32(4), rop);
			call.ret(1);
		});
	});
	registry.add("StretchBlt", 11, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &destination = require_dc(call, 0);
			DesktopDC *source = call[5] ? objects.dc(call[5]) : nullptr;
			if (call[5] && !source)
				throw uint32_t(6);
			blit_to(destination, call.i32(1), call.i32(2), call.i32(3), call.i32(4), source, call.i32(6), call.i32(7), call.i32(8), call.i32(9), call.u32(10));
			call.ret(1);
		});
	});
	// msimg32's AlphaBlend is gdi32's GdiAlphaBlend under its older name.
	registry.add("AlphaBlend", 11, [&registry](ApiCall &call) { registry.handler("GdiAlphaBlend")(call); });
	registry.add("PatBlt", 6, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &destination = require_dc(call, 0);
			blit_to(destination, call.i32(1), call.i32(2), call.i32(3), call.i32(4), nullptr, 0, 0, call.i32(3), call.i32(4), call.u32(5));
			call.ret(1);
		});
	});
	registry.add("FillRect", 3, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto rect = read_rect(call, call[1]);
			const auto &brush = fill_brush(objects, call[2]);
			Painter painter(objects, dc);
			painter.fill(rect.left, rect.top, rect.right, rect.bottom, brush);
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	// GradientFill(dc, vertices, vertex count, mesh, mesh count, mode): rectangles blend from the first vertex's color to the second's along one axis.
	registry.add("GradientFill", 6, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const uint32_t mode = call.u32(5), vertex_count = call.u32(2), mesh_count = call.u32(4);
			if (mode > 2 || !call[1] || !call[3] || vertex_count > 262144 || mesh_count > 131072)
				throw uint32_t(87);
			// TRIVERTEX: x, y, then red, green, blue and alpha as 16-bit values.
			const auto vertices = call.read(call[1], size_t(vertex_count) * 16);
			const auto mesh = call.read(call[3], size_t(mesh_count) * (mode == 2 ? 12 : 8));
			const auto word = [](const std::vector<uint8_t> &bytes, size_t at, size_t width) {
				uint32_t value = 0;
				std::memcpy(&value, bytes.data() + at, width);
				return value;
			};
			Painter painter(objects, dc);
			// A triangle mixes the colors of its three vertices, each weighing the more the nearer the pixel is.
			for (uint32_t index = 0; mode == 2 && index < mesh_count; ++index) {
				std::array<uint32_t, 3> corner;
				Figure figure;
				for (size_t i = 0; i < 3; ++i) {
					corner[i] = word(mesh, index * 12 + i * 4, 4);
					if (corner[i] >= vertex_count)
						throw uint32_t(87);
					figure.push_back({double(int32_t(word(vertices, corner[i] * 16, 4))), double(int32_t(word(vertices, corner[i] * 16 + 4, 4)))});
				}
				const auto &a = figure[0], &b = figure[1], &c = figure[2];
				const double area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);
				if (area == 0)
					continue;
				for (const auto &run : polygon_region({figure}, true).rectangles())
					for (int32_t y = run.top; y < run.bottom; ++y)
						for (int32_t x = run.left; x < run.right; ++x) {
							const double px = x + 0.5, py = y + 0.5;
							const double second = ((px - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (py - a[1])) / area;
							const double third = ((b[0] - a[0]) * (py - a[1]) - (px - a[0]) * (b[1] - a[1])) / area;
							const auto channel = [&](size_t field) {
								const double value = word(vertices, corner[0] * 16 + field, 2) * (1 - second - third) +
									word(vertices, corner[1] * 16 + field, 2) * second + word(vertices, corner[2] * 16 + field, 2) * third;
								return uint32_t(std::clamp(value, 0.0, 65535.0)) >> 8;
							};
							painter.plot(int64_t(x) + dc.origin_x, int64_t(y) + dc.origin_y, channel(8) | channel(10) << 8 | channel(12) << 16);
						}
			}
			for (uint32_t index = 0; mode != 2 && index < mesh_count; ++index) {
				const uint32_t first = word(mesh, index * 8, 4), second = word(mesh, index * 8 + 4, 4);
				if (first >= vertex_count || second >= vertex_count)
					throw uint32_t(87);
				const auto at = [&](uint32_t vertex, size_t field, size_t width) { return word(vertices, vertex * 16 + field, width); };
				const int32_t left = std::min<int32_t>(int32_t(at(first, 0, 4)), int32_t(at(second, 0, 4))), right = std::max<int32_t>(int32_t(at(first, 0, 4)), int32_t(at(second, 0, 4)));
				const int32_t top = std::min<int32_t>(int32_t(at(first, 4, 4)), int32_t(at(second, 4, 4))), bottom = std::max<int32_t>(int32_t(at(first, 4, 4)), int32_t(at(second, 4, 4)));
				const int32_t steps = mode == 0 ? right - left : bottom - top;
				for (int32_t step = 0; step < steps; ++step) {
					const auto channel = [&](size_t field) {
						const double from = at(first, field, 2) >> 8, to = at(second, field, 2) >> 8;
						return uint32_t(from + (to - from) * (steps > 1 ? double(step) / (steps - 1) : 0.0) + 0.5);
					};
					DesktopBrush brush;
					brush.color = channel(8) | channel(10) << 8 | channel(12) << 16;
					if (mode == 0)
						painter.fill(left + step, top, left + step + 1, bottom, brush);
					else
						painter.fill(left, top + step, right, top + step + 1, brush);
				}
			}
			if (painter.changed())
				touched(dc);
			call.ret(1);
		});
	});
	registry.add("FrameRect", 3, [=, this](ApiCall &call) {
		auto *dc = objects.dc(call[0]);
		const auto *brush = objects.brush(call[2]);
		if (!dc || !brush) {
			call.ret(0);
			return;
		}
		guarded(call, 0, [&] {
			const auto rect = read_rect(call, call[1]);
			if (rect.right <= rect.left || rect.bottom <= rect.top) {
				call.ret(0);
				return;
			}
			Painter painter(objects, *dc);
			painter.fill(rect.left, rect.top, rect.right, rect.top + 1, *brush);
			painter.fill(rect.left, rect.bottom - 1, rect.right, rect.bottom, *brush);
			painter.fill(rect.left, rect.top + 1, rect.left + 1, rect.bottom - 1, *brush);
			painter.fill(rect.right - 1, rect.top + 1, rect.right, rect.bottom - 1, *brush);
			if (painter.changed())
				touched(*dc);
			call.ret(1);
		});
	});
	registry.add("GdiAlphaBlend", 11, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &destination = require_dc(call, 0);
			auto &source_dc = require_dc(call, 5);
			Painter painter(objects, destination);
			auto *source = objects.bitmap(source_dc.bitmap);
			if (!source || source->depth != 32)
				throw uint32_t(120);
			const uint32_t blend = call.u32(10);
			const uint32_t constant = (blend >> 16) & 0xff, format = (blend >> 24) & 0xff;
			const int32_t dx = call.i32(1), dy = call.i32(2), dw = call.i32(3), dh = call.i32(4);
			const int64_t sx = int64_t(call.i32(6)) + source_dc.origin_x, sy = int64_t(call.i32(7)) + source_dc.origin_y;
			const int32_t sw = call.i32(8), sh = call.i32(9);
			if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
				throw uint32_t(87);
			const auto pixels = source->pixels();
			if (painter.bitmap.depth == 32) {
				// The usual case, a surface of 32 bits: the rectangles the clip leaves are blended row by row, straight between the two
				// surfaces. Windows redraw themselves through this call many times a second.
				const int64_t left = int64_t(dx) + destination.origin_x, top = int64_t(dy) + destination.origin_y;
				const int64_t x0 = std::max<int64_t>(left, 0), y0 = std::max<int64_t>(top, 0);
				const int64_t x1 = std::min<int64_t>(left + dw, painter.bitmap.width), y1 = std::min<int64_t>(top + dh, painter.bitmap.height);
				const bool per_pixel = format & 1;
				bool drawn = false;
				if (x0 < x1 && y0 < y1)
					for (const auto &area : destination.paintable(x0, y0, x1, y1))
						for (int64_t device_y = area.top; device_y < area.bottom; ++device_y) {
							const int64_t source_y = sy + (device_y - top) * sh / dh;
							if (source_y < 0 || source_y >= source->height)
								continue;
							const size_t row = source->top_down ? size_t(source_y) : source->height - 1 - size_t(source_y);
							const uint8_t *from = &pixels[row * source->width * 4];
							uint8_t *to = painter.pixel_pointer(area.left, device_y);
							for (int64_t device_x = area.left; device_x < area.right; ++device_x, to += 4) {
								const int64_t source_x = sw == dw ? sx + (device_x - left) : sx + (device_x - left) * sw / dw;
								if (source_x < 0 || source_x >= source->width)
									continue;
								const uint8_t *p = from + size_t(source_x) * 4;
								if (per_pixel) {
									// Premultiplied source: scaled by the constant alpha, then composed with the pixel's own alpha.
									const uint32_t keep = 255 - p[3] * constant / 255;
									to[0] = uint8_t(std::min(p[0] * constant / 255 + to[0] * keep / 255, 255u));
									to[1] = uint8_t(std::min(p[1] * constant / 255 + to[1] * keep / 255, 255u));
									to[2] = uint8_t(std::min(p[2] * constant / 255 + to[2] * keep / 255, 255u));
									to[3] = uint8_t(std::min(p[3] * constant / 255 + to[3] * keep / 255, 255u));
								} else {
									to[0] = uint8_t((p[0] * constant + to[0] * (255 - constant)) / 255);
									to[1] = uint8_t((p[1] * constant + to[1] * (255 - constant)) / 255);
									to[2] = uint8_t((p[2] * constant + to[2] * (255 - constant)) / 255);
									to[3] = uint8_t((p[3] * constant + to[3] * (255 - constant)) / 255);
								}
								drawn = true;
							}
						}
				if (drawn) {
					painter.mark(x0, y0, x1, y1);
					touched(destination);
				}
				call.ret(1);
				return;
			}
			for (int32_t y = 0; y < dh; ++y)
				for (int32_t x = 0; x < dw; ++x) {
					const int64_t device_x = int64_t(dx) + x + destination.origin_x, device_y = int64_t(dy) + y + destination.origin_y;
					if (!painter.visible(device_x, device_y))
						continue;
					const int64_t source_x = sx + int64_t(x) * sw / dw, source_y = sy + int64_t(y) * sh / dh;
					if (source_x < 0 || source_y < 0 || source_x >= source->width || source_y >= source->height)
						continue;
					const size_t row = source->top_down ? size_t(source_y) : source->height - 1 - size_t(source_y);
					const auto *p = &pixels[(row * source->width + size_t(source_x)) * 4];
					uint32_t alpha = constant;
					uint32_t blue = p[0], green = p[1], red = p[2];
					if (format & 1) {
						// Premultiplied source: scale by the constant alpha, then composite with the pixel's own alpha.
						const uint32_t pixel_alpha = p[3];
						blue = blue * constant / 255; green = green * constant / 255; red = red * constant / 255;
						alpha = pixel_alpha * constant / 255;
						const uint32_t destination_color = painter.read(device_x, device_y);
						const uint32_t keep = 255 - alpha;
						const uint32_t out_blue = blue + color_blue(destination_color) * keep / 255;
						const uint32_t out_green = green + color_green(destination_color) * keep / 255;
						const uint32_t out_red = red + color_red(destination_color) * keep / 255;
						painter.plot(device_x, device_y, std::min(out_red, 255u) | std::min(out_green, 255u) << 8 | std::min(out_blue, 255u) << 16, 13);
						continue;
					}
					const uint32_t destination_color = painter.read(device_x, device_y);
					const uint32_t out_blue = (blue * alpha + color_blue(destination_color) * (255 - alpha)) / 255;
					const uint32_t out_green = (green * alpha + color_green(destination_color) * (255 - alpha)) / 255;
					const uint32_t out_red = (red * alpha + color_red(destination_color) * (255 - alpha)) / 255;
					painter.plot(device_x, device_y, out_red | out_green << 8 | out_blue << 16, 13);
				}
			if (painter.changed())
				touched(destination);
			call.ret(1);
		});
	});

	// ---- device-independent bitmaps ----
	// SetDIBitsToDevice(dc, x, y, width, height, source x, source y, first row, rows, bits, info, usage): only the corner is a logical
	// point, and the image keeps its size in pixels. The rows given are a part of the image, counted as they are stored.
	registry.add("SetDIBitsToDevice", 12, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const auto corner = DeviceMap(dc).point(call.i32(1), call.i32(2));
			const uint32_t width = call.u32(3), height = call.u32(4), first = call.u32(7), rows = call.u32(8);
			const int64_t source_x = call.i32(5), source_y = call.i32(6);
			if (width > 16384 || height > 16384)
				throw uint32_t(120);
			if (!rows) {
				call.ret(0);
				return;
			}
			const auto image = decode_dib(call, call[10], call[9], call.u32(11), rows, nullptr, first);
			const bool top_down = call.load<int32_t>(call[10] + 8) < 0;
			Painter painter(objects, dc);
			if (painter.bitmap.depth == 32) {
				const int64_t x = int64_t(corner[0]) + dc.origin_x, y = int64_t(corner[1]) + dc.origin_y;
				const int64_t top = y - (top_down ? source_y : image.height - source_y - int64_t(height));
				const int64_t given = std::min(int64_t(rows), int64_t(image.height) - first);
				const int64_t given_top = top + (top_down ? int64_t(first) : image.height - first - given);
				place_image(painter, rows_of(image), x - source_x, top, x, std::max(y, given_top), x + width, std::min(y + height, given_top + given));
				if (painter.changed())
					touched(dc);
				call.ret(uint64_t(given));
				return;
			}
			for (int64_t row = 0; row < height; ++row) {
				// A bottom-up image counts its rows from the lowest.
				const int64_t stored = source_y + (top_down ? row : int64_t(height) - 1 - row);
				if (stored < first || stored >= int64_t(first) + rows || stored >= image.height)
					continue;
				const int64_t line = top_down ? stored : image.height - 1 - stored, y = corner[1] + row + dc.origin_y;
				for (int64_t column = std::max<int64_t>(0, -source_x); column < width && source_x + column < image.width; ++column) {
					const uint32_t pixel = image.pixels[size_t(line) * image.width + size_t(source_x + column)];
					const int64_t x = corner[0] + column + dc.origin_x;
					if (!painter.plot(x, y, colorref(pixel & 0xffffff)))
						continue;
					if (painter.bitmap.dib_section && painter.bitmap.depth == 32 && image.has_alpha)
						if (auto *target = painter.pixel_pointer(x, y))
							target[3] = uint8_t(pixel >> 24);
				}
			}
			if (painter.changed())
				touched(dc);
			call.ret(std::min(rows, uint32_t(image.height) - first));
		});
	});
	registry.add("StretchDIBits", 13, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto &dc = require_dc(call, 0);
			const int32_t dx = call.i32(1), dy = call.i32(2), dw = call.i32(3), dh = call.i32(4);
			const int32_t sx = call.i32(5), sy = call.i32(6), sw = call.i32(7), sh = call.i32(8);
			const auto image = decode_dib(call, call[10], call[9], call.u32(11));
			Painter painter(objects, dc);
			if (!dw || !dh || !sw || !sh) {
				call.ret(0);
				return;
			}
			const int64_t abs_dw = std::abs(int64_t(dw)), abs_dh = std::abs(int64_t(dh)), abs_sw = std::abs(int64_t(sw)), abs_sh = std::abs(int64_t(sh));
			const bool flip_x = (dw < 0) != (sw < 0), flip_y = (dh < 0) != (sh < 0);
			const int64_t dest_left = dw < 0 ? int64_t(dx) + dw + 1 : dx, dest_top = dh < 0 ? int64_t(dy) + dh + 1 : dy;
			// DIB source rows count from the bottom: the origin is the lower-left corner for bottom-up images.
			const bool top_down = call.load<int32_t>(call[10] + 8) < 0;
			constexpr uint32_t srccopy = 0xcc0020;
			const uint32_t rop = call.u32(12);
			const uint32_t table = rop >> 16 & 0xff;
			const DesktopBrush *brush = (table ^ table >> 4) & 0x0f ? &selected_brush(objects, dc) : nullptr;
			const int64_t brush_x = int64_t(dc.origin_x) - dc.user_dx + dc.brush_org_x, brush_y = int64_t(dc.origin_y) - dc.user_dy + dc.brush_org_y;
			if (rop == srccopy && painter.bitmap.depth == 32 && abs_dw == abs_sw && abs_dh == abs_sh && !flip_x && !flip_y) {
				const int64_t x = dest_left + dc.origin_x, y = dest_top + dc.origin_y;
				place_image(painter, rows_of(image), x - sx, y - (top_down ? int64_t(sy) : image.height - sy - abs_sh), x, y, x + abs_dw, y + abs_dh);
				if (painter.changed())
					touched(dc);
				call.ret(uint64_t(abs_dh));
				return;
			}
			for (int64_t row = 0; row < abs_dh; ++row)
				for (int64_t column = 0; column < abs_dw; ++column) {
					const int64_t device_x = dest_left + column + dc.origin_x, device_y = dest_top + row + dc.origin_y;
					if (!painter.visible(device_x, device_y))
						continue;
					const int64_t scaled_x = abs_dw == abs_sw ? column : column * abs_sw / abs_dw;
					const int64_t scaled_y = abs_dh == abs_sh ? row : row * abs_sh / abs_dh;
					const int64_t image_x = sx + (flip_x ? abs_sw - 1 - scaled_x : scaled_x);
					int64_t image_row = flip_y ? abs_sh - 1 - scaled_y : scaled_y;
					// Rows of a top-down DIB use sy as the first line; rows of a bottom-up DIB count up from the bottom.
					const int64_t image_y = top_down ? sy + image_row : image.height - 1 - (sy + (abs_sh - 1 - image_row));
					if (image_x < 0 || image_x >= image.width || image_y < 0 || image_y >= image.height)
						continue;
					const uint32_t source_pixel = image.pixels[size_t(image_y) * image.width + size_t(image_x)];
					if (rop != srccopy) {
						// Other raster operations combine the image with what is there; a surface with an alpha byte combines that too.
						uint32_t color = 0;
						if (brush) {
							const auto pattern = brush_color_at(*brush, dc, device_x - brush_x, device_y - brush_y);
							color = pattern.second ? pattern.first : painter.read(device_x, device_y);
						}
						const uint32_t present = painter.read(device_x, device_y), source_color = colorref(source_pixel & 0xffffff);
						uint32_t result = 0;
						for (int shift = 0; shift < 24; shift += 8)
							result |= uint32_t(combine_ternary(rop, uint8_t(color >> shift), uint8_t(source_color >> shift), uint8_t(present >> shift))) << shift;
						auto *target = painter.bitmap.depth == 32 && image.has_alpha ? painter.pixel_pointer(device_x, device_y) : nullptr;
						const uint8_t alpha = target ? combine_ternary(rop, 0, uint8_t(source_pixel >> 24), target[3]) : 0;
						painter.plot(device_x, device_y, result, 13);
						if (target)
							target[3] = alpha;
						continue;
					}
					painter.plot(device_x, device_y, colorref(source_pixel & 0xffffff), 13);
					// A DIB section keeps the alpha channel of what is copied into it.
					if (painter.bitmap.dib_section && painter.bitmap.depth == 32 && image.has_alpha)
						if (auto *target = painter.pixel_pointer(device_x, device_y))
							target[3] = uint8_t(source_pixel >> 24);
				}
			if (painter.changed())
				touched(dc);
			call.ret(uint64_t(abs_dh));
		});
	});
	// CreateDIBitmap: a device bitmap of the header's size, filled from the bits when CBM_INIT asks for it.
	registry.add("CreateDIBitmap", 6, [&registry, this](ApiCall &call) {
		if (!call[1]) {
			call.fail(87);
			return;
		}
		const int32_t width = call.load<int32_t>(call[1] + 4), height = call.load<int32_t>(call[1] + 8);
		if (width <= 0 || !height) {
			call.fail(87);
			return;
		}
		const uint32_t rows = uint32_t(height < 0 ? -height : height);
		const uint64_t bitmap = allocate_bitmap(uint32_t(width), rows, 32, false, true);
		if (!bitmap) {
			call.fail(8);
			return;
		}
		if ((call.u32(2) & 4) && call[3] && call[4]) {
			ApiCall fill(call.process, call.environment, {call[0], bitmap, 0, rows, call[3], call[4], call[5]});
			registry.handler("SetDIBits")(fill);
		}
		call.ret(bitmap);
	});
	registry.add("SetDIBits", 7, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto *bitmap = objects.bitmap(call[1]);
			if (!bitmap || bitmap->depth != 32)
				throw uint32_t(6);
			const uint32_t start = call.u32(2), lines = call.u32(3);
			int32_t rows = 0;
			const auto image = decode_dib(call, call[5], call[4], call.u32(6), lines, &rows);
			auto pixels = bitmap->pixels();
			const bool top_down = call.load<int32_t>(call[5] + 8) < 0;
			uint32_t done = 0;
			for (uint32_t row = 0; row < lines && row + start < uint32_t(rows) && row + start < bitmap->height; ++row, ++done) {
				// Storage line start+row of the DIB lands on the bitmap row with the same top-to-bottom position.
				const uint32_t image_row = top_down ? start + row : uint32_t(rows) - 1 - (start + row);
				const size_t memory_row = bitmap->top_down ? image_row : size_t(bitmap->height) - 1 - image_row;
				if (image_row >= uint32_t(image.height) || image_row >= bitmap->height)
					continue;
				for (int32_t x = 0; x < std::min<int32_t>(image.width, int32_t(bitmap->width)); ++x) {
					auto *p = &pixels[(memory_row * bitmap->width + size_t(x)) * 4];
					const uint32_t value = image.pixels[size_t(image_row) * image.width + size_t(x)];
					p[0] = uint8_t(value); p[1] = uint8_t(value >> 8); p[2] = uint8_t(value >> 16); p[3] = uint8_t(value >> 24);
				}
			}
			call.ret(done);
		});
	});
	registry.add("GetDIBits", 7, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto *bitmap = objects.bitmap(call[1]);
			if (!bitmap)
				throw uint32_t(6);
			const auto header_size = call.load<uint32_t>(call[5]);
			if (header_size < 40)
				throw uint32_t(87);
			auto bit_count = call.load<uint16_t>(call[5] + 14);
			if (!bit_count) {
				// A query fills in the format: width, height, planes and bit count of the selected bitmap.
				call.store<int32_t>(call[5] + 4, int32_t(bitmap->width));
				call.store<int32_t>(call[5] + 8, int32_t(bitmap->height));
				call.store<uint16_t>(call[5] + 12, 1);
				// A DIB section answers with the format its creator asked for.
				const uint32_t format = bitmap->depth == 1 || bitmap->dib_section ? bitmap->depth : 32;
				call.store<uint16_t>(call[5] + 14, uint16_t(format));
				call.store<uint32_t>(call[5] + 16, 0);
				call.store<uint32_t>(call[5] + 20, uint32_t(((size_t(bitmap->width) * format + 31) / 32) * 4 * bitmap->height));
				call.ret(1);
				return;
			}
			if (!call[4]) {
				call.ret(1);
				return;
			}
			// An indexed request of the bitmap's own depth is answered with its own indices and colours.
			const bool same_indexed = bit_count <= 8 && bit_count == bitmap->depth && !bitmap->palette.empty();
			if (bit_count != 32 && bit_count != 24 && bit_count != 16 && bit_count != 8 && bit_count != 1 && !same_indexed)
				throw uint32_t(120);
			const uint32_t start = call.u32(2), lines = call.u32(3);
			const int32_t height_field = call.load<int32_t>(call[5] + 8);
			const bool top_down = height_field < 0;
			const size_t stride = ((size_t(bitmap->width) * bit_count + 31) / 32) * 4;
			if (start > bitmap->height)
				throw uint32_t(87);
			const uint32_t take = std::min<uint32_t>(lines, bitmap->height - start);
			std::vector<uint8_t> output(stride * take, 0);
			const auto pixels = bitmap->pixels();
			for (uint32_t row = 0; row < take; ++row) {
				const uint32_t image_row = start + row;
				const size_t memory_row = bitmap->top_down ? image_row : bitmap->height - 1 - image_row;
				// A bottom-up DIB stores the image's last row first.
				const size_t out_row = top_down ? row : take - 1 - row;
				const uint8_t *line = pixels.data() + memory_row * bitmap_row_bytes(*bitmap);
				if (same_indexed) {
					std::copy_n(line, (size_t(bitmap->width) * bit_count + 7) / 8, &output[out_row * stride]);
					continue;
				}
				for (uint32_t x = 0; x < bitmap->width; ++x) {
					const uint32_t color = bitmap_color(*bitmap, line, x), alpha = bitmap->depth == 32 ? line[x * 4 + 3] : 0;
					auto *target = &output[out_row * stride];
					if (bit_count == 32) {
						// A bitmap that carries an alpha channel hands it back, which image lists use to tell ARGB images from plain ones.
						target[x * 4] = uint8_t(color >> 16); target[x * 4 + 1] = uint8_t(color >> 8); target[x * 4 + 2] = uint8_t(color); target[x * 4 + 3] = uint8_t(alpha);
					} else if (bit_count == 24) {
						target[x * 3] = uint8_t(color >> 16); target[x * 3 + 1] = uint8_t(color >> 8); target[x * 3 + 2] = uint8_t(color);
					} else if (bit_count == 16) {
						const uint32_t word = (color_red(color) >> 3) << 10 | (color_green(color) >> 3) << 5 | color_blue(color) >> 3;
						target[x * 2] = uint8_t(word); target[x * 2 + 1] = uint8_t(word >> 8);
					} else if (bit_count == 8) {
						target[x] = uint8_t((color_red(color) * 30 + color_green(color) * 59 + color_blue(color) * 11) / 100);
					} else {
						target[x / 8] = uint8_t(target[x / 8] | ((color_red(color) + color_green(color) + color_blue(color) >= 384) ? (0x80 >> (x % 8)) : 0));
					}
				}
			}
			call.write(call[4], output);
			// The colour table of an indexed result is part of the answer: black and white, or the grey ramp the indices stand for.
			if (bit_count <= 8) {
				const uint32_t entries = 1u << bit_count;
				std::vector<uint8_t> table(entries * 4);
				for (uint32_t entry = 0; entry < entries; ++entry) {
					if (same_indexed) {
						const uint32_t color = entry < bitmap->palette.size() ? bitmap->palette[entry] : 0;
						table[entry * 4] = uint8_t(color_blue(color)); table[entry * 4 + 1] = uint8_t(color_green(color)); table[entry * 4 + 2] = uint8_t(color_red(color));
						continue;
					}
					const uint8_t level = bit_count == 1 ? (entry ? 255 : 0) : uint8_t(entry);
					table[entry * 4] = table[entry * 4 + 1] = table[entry * 4 + 2] = level;
				}
				call.write(call[5] + header_size, table);
			}
			call.ret(take);
		});
	});
	// The colour table of the section selected in the context: RGBQUAD to the program, COLORREF here.
	registry.add("GetDIBColorTable", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const auto *bitmap = objects.bitmap(require_dc(call, 0).bitmap);
			const size_t total = bitmap ? bitmap->palette.size() : 0, start = call.u32(1);
			const size_t take = start < total ? std::min<size_t>(call.u32(2), total - start) : 0;
			for (size_t i = 0; i < take; ++i) {
				const uint32_t color = bitmap->palette[start + i];
				call.store<uint32_t>(call[3] + i * 4, color_red(color) << 16 | color_green(color) << 8 | color_blue(color));
			}
			call.ret(take);
		});
	});
	registry.add("SetDIBColorTable", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto *bitmap = objects.bitmap(require_dc(call, 0).bitmap);
			const size_t total = bitmap ? bitmap->palette.size() : 0, start = call.u32(1);
			const size_t take = start < total ? std::min<size_t>(call.u32(2), total - start) : 0;
			for (size_t i = 0; i < take; ++i) {
				const uint32_t quad = call.load<uint32_t>(call[3] + i * 4);
				bitmap->palette[start + i] = (quad >> 16 & 255) | (quad & 0xff00) | (quad & 255) << 16;
			}
			call.ret(take);
		});
	});
	// ---- printers: the prefix's "printer NAME<tab>TARGET" lines ----
	// Each printer passes what a program writes to it (WritePrinter, a RAW job, as receipt printers take) unchanged to its target:
	// "file:/folder" saves each job as a file there, "cups:QUEUE" hands it to that Linux queue as raw data (lp -o raw). With no lines
	// there are no printers, and programs carry on without printing, as on a machine with no printer installed.
	// What is drawn on a printer's device context reaches the same target as a PDF file (printer_api.cpp).
	for (const auto *name : {"GetDefaultPrinterA", "GetDefaultPrinterW"}) {
		const bool wide = name[std::strlen(name) - 1] == 'W';
		registry.add(name, 2, [wide](ApiCall &call) {
			const auto list = sandbox().printers();
			if (list.empty())
				return call.fail(1801, 0);  // ERROR_INVALID_PRINTER_NAME: no default printer
			const auto capacity = call[1] ? call.load<uint32_t>(call[1]) : 0;
			const auto needed = (wide ? from_utf8(list.front().name).size() : list.front().name.size()) + 1;
			if (call[1])
				call.store<uint32_t>(call[1], uint32_t(needed));
			if (!call[0] || capacity < needed)
				return call.fail(122, 0);  // ERROR_INSUFFICIENT_BUFFER
			if (wide)
				call.put_wide(call[0], from_utf8(list.front().name), capacity);
			else
				call.put_narrow(call[0], list.front().name, capacity);
			call.ret(1);
		});
	}
	// EnumPrinters(Flags, Name, Level, pPrinterEnum, cbBuf, pcbNeeded, pcReturned): levels 1, 2, 4 and 5, strings after the records.
	for (const auto *name : {"EnumPrintersA", "EnumPrintersW"}) {
		const bool wide = name[std::strlen(name) - 1] == 'W';
		registry.add(name, 7, [wide](ApiCall &call) {
			const auto list = sandbox().printers();
			const auto level = call.u32(2);
			const size_t pw = call.pointer_width();
			const auto align = [pw](size_t n) { return (n + pw - 1) / pw * pw; };
			size_t record = 0;
			switch (level) {
			case 1: record = align(4) + 3 * pw; break;
			case 2: record = 13 * pw + 8 * 4; break;
			case 4: record = align(2 * pw + 4); break;
			case 5: record = align(2 * pw + 12); break;
			default: return call.fail(1804, 0);  // ERROR_INVALID_LEVEL
			}
			record = align(record);
			const auto text_size = [wide](const std::string &text) {
				return wide ? (from_utf8(text).size() + 1) * 2 : text.size() + 1;
			};
			const std::string port = "USB001:", driver = "Generic / Text Only", processor = "winprint", datatype = "RAW";
			size_t needed = record * list.size();
			for (const auto &printer : list) {
				needed += 2 * text_size(printer.name);
				if (level == 2)
					needed += text_size(port) + text_size(driver) + text_size(processor) + text_size(datatype);
				if (level == 5)
					needed += text_size(port);
			}
			if (call[5])
				call.store<uint32_t>(call[5], uint32_t(needed));
			if (call[6])
				call.store<uint32_t>(call[6], 0);
			if (list.empty())
				return call.ret(1);
			if (!call[3] || call.u32(4) < needed)
				return call.fail(122, 0);  // ERROR_INSUFFICIENT_BUFFER
			const uint64_t base = call[3];
			std::vector<uint8_t> zero(needed, 0);
			call.write(base, zero);
			uint64_t text = base + record * list.size();
			const auto put = [&](const std::string &value) {
				const auto at = text;
				if (wide) {
					const auto converted = from_utf8(value);
					call.put_wide(at, converted, converted.size() + 1);
				}
				else
					call.put_narrow(at, value, value.size() + 1);
				text += text_size(value);
				return at;
			};
			const uint32_t local = 0x40;  // PRINTER_ATTRIBUTE_LOCAL
			for (size_t index = 0; index < list.size(); index++) {
				const auto at = base + record * index;
				const auto &printer = list[index];
				switch (level) {
				case 1:
					call.store<uint32_t>(at, 0x00800000);  // PRINTER_ENUM_ICON8
					call.store_pointer(at + align(4), put(printer.name));             // pDescription
					call.store_pointer(at + align(4) + pw, put(printer.name));        // pName
					break;
				case 2:
					call.store_pointer(at + 1 * pw, put(printer.name));               // pPrinterName
					call.store_pointer(at + 2 * pw, put(printer.name));               // pShareName
					call.store_pointer(at + 3 * pw, put(port));                       // pPortName
					call.store_pointer(at + 4 * pw, put(driver));                     // pDriverName
					call.store_pointer(at + 9 * pw, put(processor));                  // pPrintProcessor
					call.store_pointer(at + 10 * pw, put(datatype));                  // pDatatype
					call.store<uint32_t>(at + 13 * pw, local);                        // Attributes
					call.store<uint32_t>(at + 13 * pw + 4, 1);                        // Priority
					break;
				case 4:
					call.store_pointer(at, put(printer.name));                        // pPrinterName
					text += text_size(printer.name);                                  // (pServerName stays null)
					call.store<uint32_t>(at + 2 * pw, local);
					break;
				case 5:
					call.store_pointer(at, put(printer.name));
					text += text_size(printer.name);
					call.store_pointer(at + pw, put(port));
					call.store<uint32_t>(at + 2 * pw, local);
					call.store<uint32_t>(at + 2 * pw + 4, 15000);
					call.store<uint32_t>(at + 2 * pw + 8, 45000);
					break;
				}
			}
			if (call[6])
				call.store<uint32_t>(call[6], uint32_t(list.size()));
			call.ret(1);
		});
	}
	for (const auto *name : {"OpenPrinterA", "OpenPrinterW", "OpenPrinter2A", "OpenPrinter2W"}) {
		const bool wide = name[std::strlen(name) - 1] == 'W';
		registry.add(name, std::strncmp(name, "OpenPrinter2", 12) ? 3 : 4, [wide](ApiCall &call) {
			if (call[1])
				call.store_pointer(call[1], 0);
			if (!call[1])
				return call.fail(87, 0);
			if (!call[0]) {
				call.store_pointer(call[1], printer_jobs().open({}));
				return call.ret(1);
			}
			const auto wanted = wide ? call.wide(call[0]) : from_utf8(call.narrow(call[0]));
			for (const auto &printer : sandbox().printers())
				if (equal_fold(from_utf8(printer.name), wanted)) {
					call.store_pointer(call[1], printer_jobs().open(printer));
					return call.ret(1);
				}
			call.fail(1801, 0);  // ERROR_INVALID_PRINTER_NAME
		});
	}
	registry.add("ClosePrinter", 1, [](ApiCall &call) {
		if (!printer_jobs().close(call[0]))
			return call.fail(6, 0);
		call.ret(1);
	});
	// StartDocPrinter(hPrinter, Level, pDocInfo): DOC_INFO_1 { pDocName, pOutputFile, pDatatype }; returns the job's number.
	for (const auto *name : {"StartDocPrinterA", "StartDocPrinterW"})
		registry.add(name, 3, [](ApiCall &call) {
			const auto job = printer_jobs().start(call[0]);
			if (!job)
				return call.fail(6, 0);
			call.ret(job);
		});
	for (const auto *name : {"StartPagePrinter", "EndPagePrinter"})
		registry.add(name, 1, [](ApiCall &call) {
			if (!printer_jobs().known(call[0]))
				return call.fail(6, 0);
			call.ret(1);
		});
	// WritePrinter(hPrinter, pBuf, cbBuf, pcWritten)
	registry.add("WritePrinter", 4, [](ApiCall &call) {
		const auto size = call.u32(2);
		if (call[3])
			call.store<uint32_t>(call[3], 0);
		if (!printer_jobs().known(call[0]))
			return call.fail(6, 0);
		if (size && !call[1])
			return call.fail(87, 0);
		if (!printer_jobs().write(call[0], size ? call.read(call[1], size) : std::vector<uint8_t>()))
			return call.fail(6, 0);
		if (call[3])
			call.store<uint32_t>(call[3], size);
		call.ret(1);
	});
	registry.add("EndDocPrinter", 1, [](ApiCall &call) {
		if (!printer_jobs().finish(call[0]))
			return call.fail(6, 0);
		call.ret(1);
	});
	registry.add("AbortPrinter", 1, [](ApiCall &call) {
		if (!printer_jobs().abandon(call[0]))
			return call.fail(6, 0);
		call.ret(1);
	});
	registry.add("GdiGetCodePage", 1, [](ApiCall &call) { call.ret(system_ansi_page()); });
}


void NativeDesktop::register_image_api(ApiRegistry &registry)
{
	register_cursors(registry);
	// CreateIconFromResource(bits, size, icon, version): the image at its own size.
	registry.add("CreateIconFromResource", 4, [this](ApiCall &call) {
		const uint64_t words[] = {call[0], call[1], call[2], call[3], 0, 0, 0};
		call.ret(create(words));
	});
	const auto guarded = [](ApiCall &call, uint64_t failure, const std::function<void()> &body) {
		try {
			body();
		} catch (const uint32_t &error) {
			call.fail(error, failure);
		} catch (const std::bad_alloc &) {
			call.fail(8, failure);
		}
	};
	// A persistent guest page for names and small buffers that must be passed to resource lookups.
	const auto page = [this] { return scratch_pages() + 4096; };
	const auto wide_name = [this](ApiCall &call, uint64_t name, bool ansi) { return resource_name(call, name, ansi); };
	const auto make_bitmap = [this](const ApiCall &call, uint64_t info, uint64_t bits, bool keep_alpha) -> uint64_t {
		const auto image = decode_dib(call, info, bits, 0);
		const auto handle = allocate_bitmap(uint32_t(image.width), uint32_t(image.height), 32, false, true);
		if (!handle)
			throw uint32_t(8);
		auto *bitmap = objects.bitmap(handle);
		auto pixels = bitmap->pixels();
		for (size_t i = 0; i < image.pixels.size(); ++i) {
			const uint32_t value = image.pixels[i];
			pixels[i * 4] = uint8_t(value); pixels[i * 4 + 1] = uint8_t(value >> 8); pixels[i * 4 + 2] = uint8_t(value >> 16);
			pixels[i * 4 + 3] = keep_alpha && image.has_alpha ? uint8_t(value >> 24) : 0;
		}
		return handle;
	};
	// Locates the pixel data of a packed DIB (header, optional masks, palette, then bits).
	const auto dib_bits = [](const ApiCall &call, uint64_t info) -> uint64_t {
		const auto header = call.load<uint32_t>(info);
		const auto bit_count = call.load<uint16_t>(info + 14);
		const auto compression = call.load<uint32_t>(info + 16);
		auto colors = call.load<uint32_t>(info + 32);
		if (bit_count <= 8 && (!colors || colors > (1U << bit_count)))
			colors = 1U << bit_count;
		return info + header + (bit_count <= 8 ? uint64_t(colors) * 4 : 0) + (compression == 3 && header == 40 ? 12 : 0);
	};
	const auto bitmap_resource = [=, this](ApiCall &call, uint64_t instance, uint64_t name, bool keep_alpha) -> uint64_t {
		if (!instance && name >= 32700 && name < 32800)
			instance = oem_module;
		const auto view = resources.view(instance, 2, name);
		if (!view)
			throw uint32_t(1814);
		return make_bitmap(call, view->address, dib_bits(call, view->address), keep_alpha);
	};
	const auto host_file = [=, this](const ApiCall &call, uint64_t name, bool ansi) -> std::vector<uint8_t> {
		const auto path = ansi ? from_ansi(call.narrow(name, 1024), system_ansi_page()) : call.wide(name, 1024);
		if (!read_host_file)
			throw uint32_t(2);
		const auto bytes = read_host_file(path);
		if (!bytes)
			throw uint32_t(2);
		return *bytes;
	};
	const auto icon_resource = [=, this](ApiCall &call, uint64_t instance, uint64_t name, uint32_t cx, uint32_t cy) -> uint64_t {
		const auto output = scratch_pages();
		const uint64_t forwarded[] = {instance, name, cx, cy, output};
		const auto status = load_icon(forwarded);
		if (status) {
			throw uint32_t((status & 0xffff0000U) == 0x80070000U ? status & 0xffffU : 1814);
		}
		return call.load<uint64_t>(output);
	};
	// ICO file: directory of images, each a DIB (without file header) or PNG.
	const auto icon_file = [=, this](const std::vector<uint8_t> &bytes, uint32_t cx, uint32_t cy) -> uint64_t {
		if (bytes.size() < 22 || bytes[2] != 1)
			throw uint32_t(13);
		const unsigned count = bytes[4] | bytes[5] << 8;
		size_t best = 0;
		uint32_t best_distance = UINT32_MAX;
		for (unsigned i = 0; i < count && 6 + (i + 1) * 16 <= bytes.size(); ++i) {
			const uint32_t width = bytes[6 + i * 16] ? bytes[6 + i * 16] : 256, height = bytes[7 + i * 16] ? bytes[7 + i * 16] : 256;
			const uint32_t distance = cx ? uint32_t(std::abs(int(width) - int(cx)) + std::abs(int(height) - int(cy))) : 1000 - width;
			if (distance < best_distance) {
				best_distance = distance;
				best = i;
			}
		}
		const uint32_t size = bytes[6 + best * 16 + 8] | bytes[6 + best * 16 + 9] << 8 | bytes[6 + best * 16 + 10] << 16 | uint32_t(bytes[6 + best * 16 + 11]) << 24;
		const uint32_t offset = bytes[6 + best * 16 + 12] | bytes[6 + best * 16 + 13] << 8 | bytes[6 + best * 16 + 14] << 16 | uint32_t(bytes[6 + best * 16 + 15]) << 24;
		if (offset > bytes.size() || size > bytes.size() - offset)
			throw uint32_t(13);
		const auto handle = create_icon(std::span<const uint8_t>(bytes.data() + offset, size), cx, cy, 0);
		if (!handle)
			throw uint32_t(environment.last_error());
		return handle;
	};
	const auto load_image = [=, this](ApiCall &call, bool ansi) {
		guarded(call, 0, [&] {
			const uint32_t type = call.u32(2), flags = call.u32(5);
			uint32_t cx = call.u32(3), cy = call.u32(4);
			if (flags & 0x40)
				cx = cy = 0;
			if (flags & 0x10) {
				const auto bytes = host_file(call, call[1], ansi);
				if (type == 0) {
					if (bytes.size() < 54 || bytes[0] != 'B')
						throw uint32_t(13);
					const auto buffer = process.map_memory((bytes.size() + 4095) & ~size_t(4095), PROT_READ | PROT_WRITE);
					uint64_t handle = 0;
					try {
						process.write_memory(buffer, bytes);
						handle = make_bitmap(call, buffer + 14, buffer + 14 + (dib_bits(call, buffer + 14) - (buffer + 14)), (flags & 0x2000) != 0);
					} catch (...) {
						process.unmap_memory(buffer);
						throw;
					}
					process.unmap_memory(buffer);
					call.ret(handle);
				} else if (type == 1) {
					call.ret(icon_file(bytes, cx, cy));
				} else {
					const uint32_t usual = flags & 0x40 ? 32 : 0;
					const auto handle = cursor_from_file(bytes, call.u32(3) ? call.u32(3) : usual, call.u32(4) ? call.u32(4) : usual, false);
					if (!handle)
						throw uint32_t(environment.last_error());
					call.ret(handle);
				}
				return;
			}
			const auto name = wide_name(call, call[1], ansi);
			if (type == 0)
				call.ret(bitmap_resource(call, call[0], name, (flags & 0x2000) != 0));
			else if (type == 1)
				call.ret(icon_resource(call, call[0], name, cx, cy));
			else {
				// Without a size, LR_DEFAULTSIZE asks for the system's and its absence for the picture's own.
				const uint32_t usual = flags & 0x40 ? 32 : 0;
				const auto handle = load_cursor(call[0], name, call.u32(3) ? call.u32(3) : usual, call.u32(4) ? call.u32(4) : usual, (flags & 0x8000) != 0);
				if (!handle)
					throw uint32_t(environment.last_error());
				call.ret(handle);
			}
		});
	};
	registry.add("LoadImageW", 6, [=](ApiCall &call) { load_image(call, false); });
	registry.add("LoadImageA", 6, [=](ApiCall &call) { load_image(call, true); });
	const auto load_bitmap = [=, this](ApiCall &call, bool ansi) {
		guarded(call, 0, [&] { call.ret(bitmap_resource(call, call[0], wide_name(call, call[1], ansi), false)); });
	};
	registry.add("LoadBitmapW", 2, [=](ApiCall &call) { load_bitmap(call, false); });
	registry.add("LoadBitmapA", 2, [=](ApiCall &call) { load_bitmap(call, true); });
	const auto load_accelerators = [=, this](ApiCall &call, bool ansi) {
		guarded(call, 0, [&] {
			const auto view = resources.view(call[0], 9, wide_name(call, call[1], ansi));
			if (!view)
				throw uint32_t(1814);
			if (view->size < 8 || view->size > 8192)
				throw uint32_t(13);
			const auto bytes = call.read(view->address, view->size);
			std::vector<DesktopAccelerator> table;
			// ACCELTABLEENTRY: flags word, key word, command word, padding word; bit 0x80 ends the table.
			for (size_t at = 0; at + 8 <= bytes.size(); at += 8) {
				table.push_back({uint8_t(bytes[at] & 0x7f), uint16_t(bytes[at + 2] | bytes[at + 3] << 8), uint16_t(bytes[at + 4] | bytes[at + 5] << 8)});
				if (bytes[at] & 0x80)
					break;
			}
			const auto handle = objects.add_accelerators(std::move(table));
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		});
	};
	registry.add("LoadAcceleratorsW", 2, [=](ApiCall &call) { load_accelerators(call, false); });
	registry.add("LoadAcceleratorsA", 2, [=](ApiCall &call) { load_accelerators(call, true); });
	registry.add("LoadIconA", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			if (!call[0])
				throw uint32_t(120);
			const auto display = objects.display();
			call.ret(icon_resource(call, call[0], wide_name(call, call[1], true), uint32_t(display.width), uint32_t(display.height)));
		});
	});
	registry.add("LoadStringA", 4, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const int32_t capacity = call.i32(3);
			if (capacity > 0)
				call.store<uint8_t>(call[2], 0);
			const auto found = string_resource(call[0], uint16_t(call[1]));
			// Only a string that is there tells that a room of nothing is no room.
			if (found && !capacity) {
				call.ret(UINT32_MAX);
				return;
			}
			if (!found || capacity < 0) {
				call.ret(0);
				return;
			}
			auto narrow = to_ansi(call.counted(found->first, found->second), system_ansi_page());
			// A character of two bytes that does not fit whole is left out.
			for (auto text = call.counted(found->first, found->second); narrow.size() >= size_t(capacity); narrow = to_ansi(text, system_ansi_page()))
				text.resize(std::min<size_t>(text.size() - 1, size_t(capacity) - 1));
			call.put_narrow(call[2], narrow, size_t(capacity));
			call.ret(narrow.size());
		});
	});
	registry.add("LoadMenuA", 2, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			if (call[1] >= 0x10000)
				throw uint32_t(120);
			call.ret(menu_resource(call[0], call[1]));
		});
	});
	// An icon or cursor from its planes: a monochrome mask whose rows are padded to words, and the color image in the same top-down rows,
	// at 32 bits per pixel or as a second monochrome plane.
	const auto from_planes = [](ApiCall &call, uint32_t width, uint32_t height, uint32_t depth, uint64_t and_address, uint64_t xor_address) {
		if (!width || !height || width > 1024 || height > 1024 || !and_address || !xor_address || (depth != 1 && depth != 32))
			throw uint32_t(87);
		const size_t mask_stride = ((size_t(width) + 15) / 16) * 2;
		const auto and_bits = call.read(and_address, mask_stride * height);
		const auto xor_bits = call.read(xor_address, depth == 32 ? size_t(width) * height * 4 : mask_stride * height);
		DesktopIcon icon{};
		icon.monochrome = depth == 1;
		icon.shared = false;
		auto &image = icon.image;
		image.color.width = width;
		image.color.height = height;
		image.color.rgba.assign(size_t(width) * height * 4, 0);
		image.and_mask.assign(size_t(width) * height, 0);
		bool any_alpha = false;
		for (uint32_t y = 0; y < height; ++y)
			for (uint32_t x = 0; x < width; ++x) {
				const bool transparent = (and_bits[y * mask_stride + x / 8] >> (7 - x % 8)) & 1;
				const size_t at = (size_t(y) * width + x) * 4;
				if (depth == 32) {
					const auto *p = &xor_bits[at];
					image.color.rgba[at] = p[2];
					image.color.rgba[at + 1] = p[1];
					image.color.rgba[at + 2] = p[0];
					image.color.rgba[at + 3] = p[3];
					any_alpha = any_alpha || p[3];
				} else {
					const uint8_t level = ((xor_bits[y * mask_stride + x / 8] >> (7 - x % 8)) & 1) ? 255 : 0;
					image.color.rgba[at] = image.color.rgba[at + 1] = image.color.rgba[at + 2] = level;
				}
				image.and_mask[size_t(y) * width + x] = transparent;
			}
		image.has_alpha = any_alpha;
		if (!any_alpha)
			for (size_t i = 0; i < image.and_mask.size(); ++i)
				image.color.rgba[i * 4 + 3] = image.and_mask[i] ? 0 : 255;
		return icon;
	};
	// CreateIcon(instance, width, height, planes, bits per pixel, AND bits, XOR bits).
	registry.add("CreateIcon", 7, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			const uint32_t depth = uint32_t(uint8_t(call.u32(3))) * uint32_t(uint8_t(call.u32(4)));
			const auto handle = objects.add(from_planes(call, call.u32(1), call.u32(2), depth, call[5], call[6]));
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		});
	});
	// CreateCursor(instance, hot spot x, hot spot y, width, height, AND bits, XOR bits): a monochrome cursor. A video player makes one with
	// the AND plane all set and the XOR plane clear, which shows nothing over its picture.
	registry.add("CreateCursor", 7, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			auto cursor = from_planes(call, call.u32(3), call.u32(4), 1, call[5], call[6]);
			cursor.cursor = true;
			cursor.hotspot_x = call.u32(1);
			cursor.hotspot_y = call.u32(2);
			const auto handle = objects.add(std::move(cursor));
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		});
	});
	registry.add("CreateIconIndirect", 1, [=, this](ApiCall &call) {
		guarded(call, 0, [&] {
			// ICONINFO: fIcon, the cursor hotspot, then the mask and color bitmaps at the program's pointer width.
			const auto is_icon = call.load<uint32_t>(call[0]);
			const size_t width = call.pointer_width();
			const auto mask_handle = call.load_pointer(call[0] + (width == 8 ? 16 : 12)), color_handle = call.load_pointer(call[0] + (width == 8 ? 24 : 16));
			const auto *mask = objects.bitmap(mask_handle);
			const auto *color = color_handle ? objects.bitmap(color_handle) : nullptr;
			if (!mask || (color_handle && !color) || mask->depth != 1 || (color && color->depth != 1 && color->depth != 8 && color->depth != 24 && color->depth != 32))
				throw uint32_t(120);
			// Without a colour bitmap the mask holds two pictures, the AND half over the XOR half.
			const uint32_t width_px = mask->width, height_px = color ? color->height : mask->height / 2;
			const auto row_of = [](const DesktopBitmap &bitmap, uint32_t y) { return size_t(bitmap.top_down ? y : bitmap.height - 1 - y); };
			const auto bit_at = [&](const DesktopBitmap &bitmap, uint32_t x, uint32_t y) {
				const size_t stride = bitmap.stride ? bitmap.stride : ((size_t(bitmap.width) + 15) / 16) * 2;
				return x < bitmap.width && y < bitmap.height && ((bitmap.pixels()[row_of(bitmap, y) * stride + x / 8] >> (7 - x % 8)) & 1);
			};
			// BGRA of one pixel of the colour bitmap; an indexed depth goes through its table when it has one.
			const auto color_at = [&](uint32_t x, uint32_t y) {
				std::array<uint8_t, 4> pixel{0, 0, 0, 0};
				const auto from = color->pixels();
				const size_t row = row_of(*color, y);
				if (color->depth == 32) {
					std::copy_n(&from[(row * color->width + x) * 4], 4, pixel.begin());
				} else if (color->depth == 24) {
					std::copy_n(&from[row * color->stride + size_t(x) * 3], 3, pixel.begin());
				} else {
					const uint32_t entry = color->depth == 1 ? bit_at(*color, x, y) : from[row * color->stride + x];
					const uint32_t value = entry < color->palette.size() ? color->palette[entry] : entry ? 0xffffff : 0;
					pixel = {uint8_t(color_blue(value)), uint8_t(color_green(value)), uint8_t(color_red(value)), 0};
				}
				return pixel;
			};
			DesktopIcon icon{};
			icon.monochrome = false;
			icon.shared = false;
			icon.cursor = !is_icon;
			icon.hotspot_x = int32_t(call.load<uint32_t>(call[0] + 4));
			icon.hotspot_y = int32_t(call.load<uint32_t>(call[0] + 8));
			auto &image = icon.image;
			image.color.width = color ? color->width : width_px;
			image.color.height = height_px;
			image.color.rgba.assign(size_t(image.color.width) * height_px * 4, 0);
			image.and_mask.assign(size_t(image.color.width) * height_px, 0);
			image.xor_mask.clear();
			bool any_alpha = false;
			for (uint32_t y = 0; y < height_px; ++y)
				for (uint32_t x = 0; x < image.color.width; ++x) {
					std::array<uint8_t, 4> pixel{};
					if (color) {
						pixel = color_at(x, y);
					} else if (bit_at(*mask, x, y + height_px)) {
						pixel = {255, 255, 255, 0};
					}
					const size_t at = (size_t(y) * image.color.width + x) * 4;
					image.color.rgba[at] = pixel[2]; image.color.rgba[at + 1] = pixel[1]; image.color.rgba[at + 2] = pixel[0];
					image.color.rgba[at + 3] = pixel[3];
					any_alpha = any_alpha || pixel[3];
					image.and_mask[size_t(y) * image.color.width + x] = bit_at(*mask, x, y);
				}
			if (!color) {
				icon.monochrome = true;
				image.xor_mask.resize(image.and_mask.size());
				for (uint32_t y = 0; y < height_px; ++y)
					for (uint32_t x = 0; x < width_px; ++x)
						image.xor_mask[size_t(y) * width_px + x] = bit_at(*mask, x, y + height_px);
			}
			image.has_alpha = any_alpha;
			if (!any_alpha)
				for (size_t i = 0; i < image.and_mask.size(); ++i)
					image.color.rgba[i * 4 + 3] = image.and_mask[i] ? 0 : 255;
			const auto handle = objects.add(std::move(icon));
			if (!handle)
				throw uint32_t(8);
			call.ret(handle);
		});
	});
}
}
