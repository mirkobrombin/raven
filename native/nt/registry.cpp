#include "registry.h"

#include "apps.h"
#include "device_tree.h"

#include <csignal>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include "desktop/system_parameters.h"
#include "nls.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>

namespace raven {

namespace {

constexpr uint32_t file_not_found = 2, bad_handle = 6, invalid_parameter = 87, key_deleted = 1018;

// A predefined key handle is a 32-bit value; a 64-bit program passes it sign-extended.
// The root of the private hives' names, as shown and folded. It has no backslash, so that no key a program names is one of them.
// The name is its own folded form, which is in upper case.
constexpr std::u16string_view private_name = u"REGISTRY/A/", private_root = private_name;

bool predefined(uint64_t key)
{
	if ((key >> 32) == 0xffffffffULL)
		key &= 0xffffffffULL;
	return key >= 0x80000000ULL && key <= 0x80000003ULL;
}

std::u16string fold(std::u16string_view text)
{
	std::u16string result(text);
	for (auto &character : result)
		if (character >= u'a' && character <= u'z')
			character = char16_t(character - (u'a' - u'A'));
	return result;
}

std::u16string decode_utf8(std::string_view text)
{
	std::u16string result;
	result.reserve(text.size());
	for (size_t index = 0; index < text.size();) {
		const auto lead = static_cast<unsigned char>(text[index]);
		const size_t extra = lead < 0x80 ? 0 : lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
		if (extra && index + extra >= text.size())
			throw std::runtime_error("registry hive contains truncated UTF-8");
		uint32_t value = extra == 0 ? lead : lead & (0x3fU >> extra);
		for (size_t part = 1; part <= extra; ++part)
			value = (value << 6) | (static_cast<unsigned char>(text[index + part]) & 0x3fU);
		index += extra + 1;
		if (value >= 0x10000) {
			value -= 0x10000;
			result.push_back(char16_t(0xd800 + (value >> 10)));
			result.push_back(char16_t(0xdc00 + (value & 0x3ff)));
		} else {
			result.push_back(char16_t(value));
		}
	}
	return result;
}

std::string hex(std::span<const uint8_t> bytes)
{
	static constexpr char digits[] = "0123456789abcdef";
	std::string result;
	for (const auto byte : bytes) {
		result.push_back(digits[byte >> 4]);
		result.push_back(digits[byte & 15]);
	}
	return result;
}

std::vector<uint8_t> unhex(std::string_view text)
{
	if (text.size() % 2)
		throw std::runtime_error("registry hive contains odd hexadecimal data");
	const auto nibble = [](char c) -> uint8_t {
		if (c >= '0' && c <= '9') return uint8_t(c - '0');
		if (c >= 'a' && c <= 'f') return uint8_t(c - 'a' + 10);
		throw std::runtime_error("registry hive contains invalid hexadecimal data");
	};
	std::vector<uint8_t> result(text.size() / 2);
	for (size_t index = 0; index < text.size(); index += 2)
		result[index / 2] = uint8_t(nibble(text[index]) << 4 | nibble(text[index + 1]));
	return result;
}

std::string escape(std::u16string_view text)
{
	std::string result;
	for (const char character : encode_utf8(text)) {
		if (character == '\\' || character == '\t' || character == '\n' || character == '\r') {
			result.push_back('\\');
			result.push_back(character == '\\' ? '\\' : character == '\t' ? 't' : character == '\n' ? 'n' : 'r');
		} else {
			result.push_back(character);
		}
	}
	return result;
}

std::string unescape(std::string_view text)
{
	std::string result;
	result.reserve(text.size());
	for (size_t index = 0; index < text.size(); ++index) {
		if (text[index] != '\\') {
			result.push_back(text[index]);
			continue;
		}
		if (++index >= text.size())
			throw std::runtime_error("registry hive ends inside an escape");
		result.push_back(text[index] == 't' ? '\t' : text[index] == 'n' ? '\n' : text[index] == 'r' ? '\r' : text[index]);
	}
	return result;
}

// What a file holds from an offset on; nothing for one that cannot be read.
std::string read_from(const std::filesystem::path &path, long long from)
{
	std::ifstream input(path, std::ios::binary | std::ios::ate);
	const long long end = input ? (long long)input.tellg() : 0;
	std::string bytes(size_t(std::max(end - from, 0LL)), '\0');
	input.seekg(from);
	input.read(bytes.data(), std::streamsize(bytes.size()));
	bytes.resize(size_t(std::max<std::streamsize>(input.gcount(), 0)));
	return bytes;
}

// A field of a record as text: unescaped and decoded at once when it is plain ASCII, as almost every one is.
std::u16string field_text(std::string_view text)
{
	std::u16string result(text.size(), u'\0');
	size_t size = 0;
	for (size_t index = 0; index < text.size(); ++index) {
		char character = text[index];
		if (static_cast<unsigned char>(character) >= 0x80 || (character == '\\' && index + 1 >= text.size()))
			return decode_utf8(unescape(text));
		if (character == '\\') {
			character = text[++index];
			if (static_cast<unsigned char>(character) >= 0x80)
				return decode_utf8(unescape(text));
			character = character == 't' ? '\t' : character == 'n' ? '\n' : character == 'r' ? '\r' : character;
		}
		result[size++] = char16_t(character);
	}
	result.resize(size);
	return result;
}

}

NativeRegistry::NativeRegistry(std::filesystem::path file) : file(std::move(file))
{
	load();
	stamp = current_stamp();
	seed();
	register_runtime_classes();
	register_event_logs();
	register_system_environment();
	// The hive of the prefix an installed program runs in: what the program changes outside its own keys goes to its layer.
	const auto &layer = app_layer();
	if (layer.active() && std::filesystem::absolute(this->file).lexically_normal() == layer.prefix_root() / "registry.dat")
		set_layer(layer.registry(), [&layer](std::u16string_view folded) { return layer.owns_key(folded); },
			[&layer](std::u16string_view folded) { layer.claim_key(folded); });
}

// The transforms the runtime brings, which programs find through MFTEnumEx: the audio resampler, an audio effect that takes and makes
// PCM and floating-point sound, and the encoders that make H.264 and HEVC from pictures. A type is the bytes of its major type and of its
// subtype, and those differ from each other in the first four.
void NativeRegistry::register_media_transforms(const std::function<void(uint64_t, const char16_t *, std::u16string_view)> &store)
{
	const auto types = [](std::string_view major, std::initializer_list<std::string_view> subtypes) {
		std::vector<uint8_t> bytes;
		for (const auto subtype : subtypes)
			for (const auto first : {major, subtype}) {
				bytes.insert(bytes.end(), first.begin(), first.end());
				bytes.insert(bytes.end(), {0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71});
			}
		return bytes;
	};
	const std::string_view pcm("\1\0\0\0", 4), floats("\3\0\0\0", 4);
	const auto sound = types("auds", {pcm, floats}), pictures = types("vids", {"IYUV", "YV12", "NV12", "YUY2", "I420"});
	const std::u16string effect = u"11064c48-3648-4ed0-932e-05ce8ac811b7", encoder = u"f79eac7d-e545-4387-bdee-d647d7bde42a";
	const struct {
		std::u16string id, category;
		std::u16string_view name;
		std::vector<uint8_t> takes, makes;
	} transforms[] = {
		{u"f447b69e-1884-4a7e-8055-346f74d6edb3", effect, u"Resampler MFT", sound, sound},
		{u"6ca50344-051a-4ded-9779-a43305165e35", encoder, u"H264 Encoder MFT", pictures, types("vids", {"H264"})},
		{u"f2f84074-8bca-40bd-9159-e880f673dd3b", encoder, u"HEVC Encoder MFT", pictures, types("vids", {"HEVC"})},
	};
	for (const std::u16string view : {u"", u"Wow6432Node\\"})
		for (const auto &transform : transforms) {
			const auto root = view + u"MediaFoundation\\Transforms\\";
			uint64_t key = 0;
			uint32_t disposition = 0;
			if (keys.contains(fold(u"HKEY_CLASSES_ROOT\\" + root + transform.id)) ||
				create(0x80000000ULL, root + u"Categories\\" + transform.category + u"\\" + transform.id, key, disposition))
				continue;
			close(key);
			if (create(0x80000000ULL, root + transform.id, key, disposition))
				continue;
			store(key, u"", transform.name);
			set(key, u"InputTypes", 3, transform.takes);
			set(key, u"OutputTypes", 3, transform.makes);
			close(key);
		}
}

// The classes Windows registers in both registry views whose libraries the runtime brings: the .NET runtime's metadata dispensers, runtime
// hosts, meta host and strong names in mscoree, which programs and the Framework's own libraries create through COM, and the Task
// Scheduler, which installers use to start a program once they finish, the accessibility annotation services of oleacc, which
// programs create for their windows' controls, the MSXML 6.0 classes, which the XML component serves beside its own, the network list,
// which programs ask whether they are online, the package manager of the Windows Runtime, the factories of the packaging API, which
// package managers read .appx and .msix packages with, the background transfer manager of each BITS version, which bootstrappers
// download through, the locator and object path parser of management instrumentation, which System.Management asks what the
// machine is made of through, the WebBrowser control, which Windows Forms and WPF programs embed, the marshaler of interfaces a
// type library describes, which their ProxyStubClsid32 names, and the audio device enumerator and the DirectSound classes programs
// play sound through. A hive that lacks them, a new one or one made before they were registered, gets them.
void NativeRegistry::register_runtime_classes()
{
	static constexpr std::pair<const char16_t *, const char16_t *> classes[] = {{u"{E5CB7A31-7512-11D2-89CE-0080C792E5D8}", u"mscoree.dll"},
		{u"{1EC2DE53-75CC-11D2-9775-00A0C9B4D50C}", u"mscoree.dll"}, {u"{CB2F6723-AB3A-11D2-9C40-00C04FA30A3E}", u"mscoree.dll"},
		{u"{90F1A06E-7712-4762-86B5-7A5EBA6BDB02}", u"mscoree.dll"}, {u"{9280188D-0E8E-4867-B30C-7FA83884E8DE}", u"mscoree.dll"},
		{u"{B79B0ACD-F5CD-409B-B5A5-A16244610B92}", u"mscoree.dll"}, {u"{0F87369F-A4E5-4CFC-BD3E-73E6154572DD}", u"taskschd.dll"},
		{u"{148BD520-A2AB-11CE-B11F-00AA00530503}", u"mstask.dll"}, {u"{148BD52A-A2AB-11CE-B11F-00AA00530503}", u"mstask.dll"},
		{u"{B5F8350B-0548-48B1-A6EE-88BD00B4A5E7}", u"raven-accprop.dll"}, {u"{88D96A05-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"},
		{u"{88D96A06-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"}, {u"{88D96A07-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"},
		{u"{88D96A08-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"}, {u"{88D96A0A-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"},
		{u"{88D96A0B-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"}, {u"{88D96A0C-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"},
		{u"{88D96A0E-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"}, {u"{88D96A0F-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"},
		{u"{88D96A11-F192-11D4-A65F-0040963251E5}", u"msxml3.dll"}, {u"{DCB00C01-570F-4A9B-8D69-199FDBA5723B}", u"raven-netlist.dll"},
		{u"{5842A140-FF9F-4166-8F5C-62F5B7B0C781}", u"raven-appx.dll"}, {u"{378E0446-5384-43B7-8877-E7DBDD883446}", u"raven-appx.dll"},
		{u"{4991D34B-80A1-4291-83B6-3328366B9097}", u"raven-bits.dll"}, {u"{F087771F-D74F-4C1A-BB8A-E16ACA9124EA}", u"raven-bits.dll"},
		{u"{6D18AD12-BDE3-4393-B311-099C346E6DF9}", u"raven-bits.dll"}, {u"{03CA98D6-FF5D-49B8-ABC6-03DD84127020}", u"raven-bits.dll"},
		{u"{659CDEA7-489E-11D9-A9CD-000D56965251}", u"raven-bits.dll"}, {u"{4590F811-1D3A-11D0-891F-00AA004B2E24}", u"raven-wmi.dll"},
		{u"{CF4CC405-E2C5-4DDD-B3CE-5E7582D8C9FA}", u"raven-wmi.dll"},
		{u"{49BD2028-1523-11D1-AD79-00C04FD8FDFF}", u"raven-wmi.dll"}, {u"{2735412E-7F64-5B0F-8F00-5D77AFBE261E}", u"imapi2.dll"}, {u"{8856F961-340A-11D0-A96B-00C04FD705A2}", u"raven-ieframe.dll"},
		{u"{B54F3741-5B07-11CF-A4B0-00AA004A55E8}", u"vbscript.dll"}, {u"{3F4DACA4-160D-11D2-A8E9-00104B365C9F}", u"vbscript.dll"},
		{u"{EE09B103-97E0-11CF-978F-00A02463E06F}", u"scrrun.dll"}, {u"{0D43FE01-F093-11CF-8940-00A0C9054228}", u"scrrun.dll"},
		{u"{72C24DD5-D70A-438B-8A42-98424B88AFB8}", u"wshom.ocx"}, {u"{093FF999-1EA0-4079-9525-9614C3504B74}", u"wshom.ocx"},
		{u"{0E59F1D5-1FBE-11D0-8FF2-00A0D10038BC}", u"msscript.ocx"}, {u"{F935DC22-1CF0-11D0-ADB9-00C04FD58A0B}", u"wshom.ocx"}, {u"{F935DC26-1CF0-11D0-ADB9-00C04FD58A0B}", u"wshom.ocx"},
		{u"{F414C260-6AC0-11CF-B6D1-00AA00BBBB58}", u"jscript.dll"}, {u"{00020424-0000-0000-C000-000000000046}", u"oleaut32.dll"},
		{u"{BCDE0395-E52F-467C-8E3D-C4579291692E}", u"mmdevapi.dll"}, {u"{B44392DA-499B-446B-A4CB-005FEAD0E6D5}", u"mfmediaengine.dll"},
		{u"{6CA50344-051A-4DED-9779-A43305165E35}", u"mfh264enc.dll"}, {u"{F2F84074-8BCA-40BD-9159-E880F673DD3B}", u"mfh264enc.dll"},
		{u"{F447B69E-1884-4A7E-8055-346F74D6EDB3}", u"resampledmo.dll"},
		{u"{47D4D946-62E8-11CF-93BC-444553540000}", u"dsound.dll"},
		{u"{3901CC3F-84B5-4FA4-BA35-AA8172B8A09B}", u"dsound.dll"}, {u"{B0210780-89CD-11D0-AF08-00A0C925CD16}", u"dsound.dll"},
		{u"{11AB3EC0-25EC-11D1-A4D8-00C04FC28ACA}", u"dsound.dll"}, {u"{E4BCAC13-7F99-4908-9A8E-74E3BF24B6E1}", u"dsound.dll"}, {u"{FEA4300C-7959-4147-B26A-2377B9E7A91D}", u"dsound.dll"},
		{u"{E436EBB3-524F-11CE-9F53-0020AF0BA770}", u"quartz.dll"}, {u"{E436EBB8-524F-11CE-9F53-0020AF0BA770}", u"quartz.dll"},
		{u"{E436EBB5-524F-11CE-9F53-0020AF0BA770}", u"quartz.dll"}, {u"{1B544C20-FD0B-11CE-8C63-00AA0044B51E}", u"quartz.dll"},
		{u"{336475D0-942A-11CE-A870-00AA002FEAB5}", u"quartz.dll"}, {u"{79376820-07D0-11CF-A24D-0020AFD79767}", u"quartz.dll"},
		{u"{E30629D1-27E5-11CE-875D-00608CB78066}", u"quartz.dll"}, {u"{70E102B0-5556-11CE-97C0-00AA0055595A}", u"quartz.dll"},
		{u"{6BC1CFFA-8FC1-4261-AC22-CFB4CC38DB50}", u"quartz.dll"}, {u"{B87BEB7B-8D29-423F-AE4D-6582C10175AC}", u"quartz.dll"},
		{u"{51B4ABF3-748F-4E3B-A276-C828330E926A}", u"quartz.dll"}, {u"{E436EBB1-524F-11CE-9F53-0020AF0BA770}", u"quartz.dll"},
		{u"{1E651CC0-B199-11D0-8212-00C04FC32C45}", u"quartz.dll"}, {u"{CDA42200-BD88-11D0-BD4E-00A0C911CE86}", u"quartz.dll"},
		// quartz.dll: the older mapper, seeking for a program's own renderers, and the filters that turn sound, video and colours into others.
		{u"{E436EBB2-524F-11CE-9F53-0020AF0BA770}", u"quartz.dll"}, {u"{060AF76C-68DD-11D0-8FC1-00C04FD9189D}", u"quartz.dll"},
		{u"{6A08CF80-0E18-11CF-A24D-0020AFD79767}", u"quartz.dll"}, {u"{CF49D4E0-1115-11CE-B03A-0020AF0BA770}", u"quartz.dll"},
		{u"{1643E180-90F5-11CE-97D5-00AA0055595A}", u"quartz.dll"},
		{u"{62BE5D10-60EB-11D0-BD3B-00A0C911CE86}", u"devenum.dll"}, {u"{4315D437-5B8C-11D0-BD3B-00A0C911CE86}", u"devenum.dll"},
		{u"{C1F400A0-3F08-11D3-9F0B-006008039E37}", u"qedit.dll"}, {u"{C1F400A4-3F08-11D3-9F0B-006008039E37}", u"qedit.dll"},
		{u"{65BD0711-24D2-4FF7-9324-ED2E5D3ABAFA}", u"qedit.dll"},
		// qcap.dll: both builders of graphs, the two filters that copy a stream, the one that writes a file, the one that makes AVI and the one
		// that packs pictures with an installed codec; mp3dmod.dll.
		{u"{BF87B6E0-8C27-11D0-B3F0-00AA003761C5}", u"qcap.dll"}, {u"{BF87B6E1-8C27-11D0-B3F0-00AA003761C5}", u"qcap.dll"},
		{u"{F8388A40-D5BB-11D0-BE5A-0080C706568E}", u"qcap.dll"}, {u"{CC58E280-8AA1-11D1-B3F1-00AA003761C5}", u"qcap.dll"},
		{u"{8596E5F0-0DA5-11D0-BD21-00A0C911CE86}", u"qcap.dll"}, {u"{E2510970-F137-11CE-8B67-00AA00A3F1A6}", u"qcap.dll"},
		{u"{D76E2820-1563-11CF-AC98-00AA004C0FA9}", u"qcap.dll"},
		{u"{BBEEA841-0A63-4F52-A7AB-A9B3A84ED38A}", u"mp3dmod.dll"},
		// dsdmo.dll: the effects of DirectSound.
		{u"{DAFD8210-5711-4B91-9FE3-F75B7AE279BF}", u"dsdmo.dll"}, {u"{EFE6629C-81F7-4281-BD91-C9D604A95AF6}", u"dsdmo.dll"},
		{u"{EFCA3D92-DFD8-4672-A603-7420894BAD98}", u"dsdmo.dll"}, {u"{EF3E932C-D40B-4F51-8CCF-3F98F1B29D5D}", u"dsdmo.dll"},
		{u"{EF114C90-CD1D-484E-96E5-09CFAF912A21}", u"dsdmo.dll"}, {u"{EF011F79-4000-406D-87AF-BFFB3FC39D57}", u"dsdmo.dll"},
		{u"{120CED89-3BF4-4173-A132-3CB406CF3231}", u"dsdmo.dll"}, {u"{EF985E71-D5C7-42D4-BA4D-2D073E2E96F4}", u"dsdmo.dll"},
		{u"{87FC0268-9A55-4360-95AA-004A1D9DE26C}", u"dsdmo.dll"},
		// The registrar that reads the registration scripts of ATL.
		{u"{44EC053A-400F-11D0-9DCD-00A0C90391D3}", u"atl.dll"},
		// ddraw.dll: DirectDraw, DirectDraw7 and DirectDrawClipper.
		{u"{D7B70EE0-4340-11CF-B063-0020AFC2CD35}", u"ddraw.dll"}, {u"{3C305196-50DB-11D3-9CFE-00C04FD930C5}", u"ddraw.dll"},
		{u"{593817A0-7DB3-11CF-A2DE-00AA00B93356}", u"ddraw.dll"},
		// amstream.dll: AMMultiMediaStream, AMDirectDrawStream, AMAudioStream, AMAudioData and MediaStreamFilter.
		{u"{49C47CE5-9BA4-11D0-8212-00C04FC32C45}", u"amstream.dll"}, {u"{49C47CE4-9BA4-11D0-8212-00C04FC32C45}", u"amstream.dll"},
		{u"{8496E040-AF4C-11D0-8212-00C04FC32C45}", u"amstream.dll"}, {u"{F2468580-AF8A-11D0-8212-00C04FC32C45}", u"amstream.dll"},
		{u"{49C47CE0-9BA4-11D0-8212-00C04FC32C45}", u"amstream.dll"},
		{u"{636B9F10-0C7D-11D1-95B2-0020AFDC7421}", u"dmusic.dll"}, {u"{480FF4B0-28B2-11D1-BEF7-00C04FBF8FEF}", u"dmusic.dll"},
		{u"{D2AC2892-B39B-11D1-8704-00600893B1BD}", u"dmloader.dll"}, {u"{9301E380-1F22-11D3-8226-D2FA76255D47}", u"dmloader.dll"},
		{u"{D2AC2881-B39B-11D1-8704-00600893B1BD}", u"dmime.dll"}, {u"{D2AC2882-B39B-11D1-8704-00600893B1BD}", u"dmime.dll"},
		{u"{D2AC2884-B39B-11D1-8704-00600893B1BD}", u"dmime.dll"}, {u"{EE0B9CA0-A81E-11D3-9BD1-0080C7150A74}", u"dmime.dll"},
		{u"{D2AC2885-B39B-11D1-8704-00600893B1BD}", u"dmime.dll"}, {u"{D2AC2886-B39B-11D1-8704-00600893B1BD}", u"dmime.dll"},
		{u"{D2AC2887-B39B-11D1-8704-00600893B1BD}", u"dmime.dll"}, {u"{D2AC2888-B39B-11D1-8704-00600893B1BD}", u"dmime.dll"},
		{u"{995C1CF5-54FF-11D3-8BDA-00600893B1B6}", u"dmime.dll"}, {u"{55A8FD00-4288-11D3-9BD1-8A0D61C88835}", u"dmime.dll"},
		{u"{BAE4D665-4EA1-11D3-8BDA-00600893B1B6}", u"dmime.dll"}, {u"{EED36461-9EA5-11D3-9BD1-0080C7150A74}", u"dmime.dll"},
		{u"{79BA9E00-B6EE-11D1-86BE-00C04FBF8FEF}", u"dmband.dll"}, {u"{D2AC2894-B39B-11D1-8704-00600893B1BD}", u"dmband.dll"},
		{u"{D2AC288A-B39B-11D1-8704-00600893B1BD}", u"dmstyle.dll"}, {u"{D2AC288D-B39B-11D1-8704-00600893B1BD}", u"dmstyle.dll"},
		{u"{D2AC288B-B39B-11D1-8704-00600893B1BD}", u"dmstyle.dll"}, {u"{D2AC288C-B39B-11D1-8704-00600893B1BD}", u"dmstyle.dll"},
		{u"{D2AC2898-B39B-11D1-8704-00600893B1BD}", u"dmstyle.dll"}, {u"{D2AC288F-B39B-11D1-8704-00600893B1BD}", u"dmcompos.dll"},
		{u"{8A667154-F9CB-11D2-AD8A-0060B0575ABC}", u"dswave.dll"},
		{u"{D1EB6D20-8923-11D0-9D97-00A0C90A43CB}", u"dplayx.dll"}, {u"{2FE8F810-B2A5-11D0-A787-0000F803ABFC}", u"dplayx.dll"},
		{u"{286F484D-375E-4458-A272-B138E2F80A6A}", u"dpnet.dll"}, {u"{743F1DC6-5ABA-429F-8BDF-C54D03253DC2}", u"dpnet.dll"},
		{u"{DA825E1B-6830-43D7-835D-0B5AD82956A2}", u"dpnet.dll"}, {u"{FC47060E-6153-4B34-B975-8E4121EB7F3C}", u"dpnet.dll"},
		{u"{934A9523-A3CA-4BC5-ADA0-D6D95D979421}", u"dpnet.dll"}, {u"{667955AD-6B3B-43CA-B949-BC69B5BAFF7F}", u"dpnet.dll"},
		{u"{3B2B6775-70B6-45AF-8DEA-A209C69559F3}", u"dpnet.dll"},
		{u"{25E609E0-B259-11CF-BFC7-444553540000}", u"dinput.dll"}, {u"{25E609E1-B259-11CF-BFC7-444553540000}", u"dinput.dll"},
		{u"{25E609E4-B259-11CF-BFC7-444553540000}", u"dinput8.dll"}, {u"{25E609E5-B259-11CF-BFC7-444553540000}", u"dinput8.dll"}};
	register_animation_classes();
	const auto store = [&](uint64_t key, const char16_t *name, std::u16string_view value) {
		std::vector<uint8_t> data;
		for (const auto character : value) {
			data.push_back(uint8_t(character));
			data.push_back(uint8_t(character >> 8));
		}
		data.insert(data.end(), {0, 0});
		set(key, name, 1, data);
	};
	for (const bool wow : {false, true})
		for (const auto &[clsid, library] : classes) {
			const std::u16string path = std::u16string(wow ? u"Wow6432Node\\CLSID\\" : u"CLSID\\") + clsid + u"\\InprocServer32";
			if (keys.contains(fold(u"HKEY_CLASSES_ROOT\\" + path)))
				continue;
			uint64_t key = 0;
			uint32_t disposition = 0;
			if (create(0x80000000ULL, path, key, disposition))
				continue;
			store(key, u"", std::u16string(wow ? u"C:\\Windows\\SysWOW64\\" : u"C:\\Windows\\System32\\") + library);
			store(key, u"ThreadingModel", u"Both");
			close(key);
		}
	// The transfer manager is a local service on Windows, and what receives the management instrumentation's calls a program of its own.
	// Programs ask for both as local servers: their classes name an application, and the application names a service, which tells COM to
	// serve them in the process.
	struct Application { const char16_t *id, *service; std::u16string_view library, only; };
	static constexpr Application applications[] = {{u"{69AD4AEE-51BE-439B-A92C-86AE490E8B30}", u"BITS", u"raven-bits.dll", u""},
		{u"{49BD2028-1523-11D1-AD79-00C04FD8FDFF}", u"winmgmt", u"raven-wmi.dll", u"{49BD2028-1523-11D1-AD79-00C04FD8FDFF}"}};
	for (const auto &[id, service, served, only] : applications) {
		const std::u16string application = std::u16string(u"AppID\\") + id;
		if (keys.contains(fold(u"HKEY_CLASSES_ROOT\\" + application)))
			continue;
		for (const bool wow : {false, true})
			for (const auto &[clsid, library] : classes) {
				uint64_t key = 0;
				uint32_t disposition = 0;
				if (library != served || (!only.empty() && clsid != only) ||
					create(0x80000000ULL, std::u16string(wow ? u"Wow6432Node\\CLSID\\" : u"CLSID\\") + clsid, key, disposition))
					continue;
				store(key, u"AppID", id);
				close(key);
			}
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (!create(0x80000000ULL, application, key, disposition)) {
			store(key, u"LocalService", service);
			close(key);
		}
	}
	register_media_transforms(store);
	register_data_access(store);
	register_web_classes(store);
	register_shell_classes(store);
	register_network_classes(store);
	register_update_classes(store);
	register_management_classes(store);
	// Scripts create the scheduler, programs the MSXML 6.0 classes and script hosts the VBScript and JScript engines, by name.
	static constexpr std::pair<const char16_t *, const char16_t *> names[] = {{u"Schedule.Service", u"{0F87369F-A4E5-4CFC-BD3E-73E6154572DD}"},
		{u"VBScript", u"{B54F3741-5B07-11CF-A4B0-00AA004A55E8}"}, {u"VBScript.RegExp", u"{3F4DACA4-160D-11D2-A8E9-00104B365C9F}"},
		{u"JScript", u"{F414C260-6AC0-11CF-B6D1-00AA00BBBB58}"}, {u"JavaScript", u"{F414C260-6AC0-11CF-B6D1-00AA00BBBB58}"},
		{u"ECMAScript", u"{F414C260-6AC0-11CF-B6D1-00AA00BBBB58}"},
		{u"Scripting.Dictionary", u"{EE09B103-97E0-11CF-978F-00A02463E06F}"}, {u"Scripting.FileSystemObject", u"{0D43FE01-F093-11CF-8940-00A0C9054228}"},
		{u"WScript.Shell", u"{72C24DD5-D70A-438B-8A42-98424B88AFB8}"}, {u"WScript.Shell.1", u"{72C24DD5-D70A-438B-8A42-98424B88AFB8}"},
		{u"MSScriptControl.ScriptControl", u"{0E59F1D5-1FBE-11D0-8FF2-00A0D10038BC}"}, {u"MSScriptControl.ScriptControl.1", u"{0E59F1D5-1FBE-11D0-8FF2-00A0D10038BC}"},
		{u"WScript.Network", u"{093FF999-1EA0-4079-9525-9614C3504B74}"}, {u"WScript.Network.1", u"{093FF999-1EA0-4079-9525-9614C3504B74}"},
		{u"Msxml2.DOMDocument.6.0", u"{88D96A05-F192-11D4-A65F-0040963251E5}"}, {u"Msxml2.FreeThreadedDOMDocument.6.0", u"{88D96A06-F192-11D4-A65F-0040963251E5}"},
		{u"Msxml2.XMLSchemaCache.6.0", u"{88D96A07-F192-11D4-A65F-0040963251E5}"}, {u"Msxml2.XSLTemplate.6.0", u"{88D96A08-F192-11D4-A65F-0040963251E5}"},
		{u"Msxml2.XMLHTTP.6.0", u"{88D96A0A-F192-11D4-A65F-0040963251E5}"}, {u"Msxml2.ServerXMLHTTP.6.0", u"{88D96A0B-F192-11D4-A65F-0040963251E5}"},
		{u"Msxml2.SAXXMLReader.6.0", u"{88D96A0C-F192-11D4-A65F-0040963251E5}"}, {u"Msxml2.SAXAttributes.6.0", u"{88D96A0E-F192-11D4-A65F-0040963251E5}"},
		{u"Msxml2.MXXMLWriter.6.0", u"{88D96A0F-F192-11D4-A65F-0040963251E5}"}, {u"Msxml2.MXNamespaceManager.6.0", u"{88D96A11-F192-11D4-A65F-0040963251E5}"},
		{u"device", u"{4315D437-5B8C-11D0-BD3B-00A0C911CE86}"}};
	for (const auto &[name, clsid] : names) {
		const std::u16string path = std::u16string(name) + u"\\CLSID";
		if (keys.contains(fold(u"HKEY_CLASSES_ROOT\\" + path)))
			continue;
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (!create(0x80000000ULL, path, key, disposition)) {
			store(key, u"", clsid);
			close(key);
		}
	}
	// The Windows Runtime classes the runtime brings, in-process (activation type 0) and callable from any apartment (threading 0):
	// installers ask the package manager whether a packaged version of what they install is present, and Office asks the UI settings
	// for the theme's colours and the text scale while it starts, along with the network, the device's profile, the system's accounts
	// and the application model; programs ask the analytics information which Windows they run on and make HTTP requests to the URIs they go to,
	// and post work to the dispatcher queue of a thread.
	static constexpr std::pair<const char16_t *, const char16_t *> runtime_classes[] = {
		{u"Windows.System.DispatcherQueue", u"coremessaging.dll"}, {u"Windows.System.DispatcherQueueController", u"coremessaging.dll"},
		{u"Microsoft.UI.Dispatching.DispatcherQueue", u"CoreMessagingXP.dll"},
		{u"Microsoft.UI.Dispatching.DispatcherQueueController", u"CoreMessagingXP.dll"},
		{u"Microsoft.UI.Dispatching.DispatcherExitDeferral", u"CoreMessagingXP.dll"},
		{u"Microsoft.UI.Composition.Compositor", u"dcompi.dll"},
		{u"Windows.Management.Deployment.PackageManager", u"raven-deployment.dll"},
		{u"Windows.UI.ViewManagement.UISettings", u"raven-uisettings.dll"},
		{u"Windows.UI.Composition.Compositor", u"dcomp.dll"},
		{u"Windows.UI.Composition.Core.CompositorController", u"dcomp.dll"},
		{u"Windows.Globalization.Language", u"raven-twinapi.dll"}, {u"Windows.UI.Internal.Input.InputSite", u"raven-twinapi.dll"},
		{u"Windows.UI.Internal.Input.ActivationConfigurationInputObject", u"raven-twinapi.dll"},
		{u"Windows.Globalization.ApplicationLanguages", u"raven-twinapi.dll"},
		{u"Windows.System.Profile.RetailInfo", u"raven-twinapi.dll"}, {u"Windows.System.Profile.SharedModeSettings", u"raven-twinapi.dll"},
		{u"Windows.System.Profile.AnalyticsInfo", u"raven-twinapi.dll"},
		{u"Windows.Networking.Connectivity.NetworkInformation", u"raven-twinapi.dll"},
		{u"Windows.Security.Authentication.OnlineId.OnlineIdSystemAuthenticator", u"raven-twinapi.dll"},
		{u"Windows.Security.Authentication.OnlineId.OnlineIdServiceTicketRequest", u"raven-twinapi.dll"},
		{u"Windows.Security.Authentication.Web.Core.WebAuthenticationCoreManager", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.Core.CoreApplication", u"raven-twinapi.dll"}, {u"Windows.ApplicationModel.DesignMode", u"raven-twinapi.dll"}, {u"Windows.Media.Devices.MediaDevice", u"raven-twinapi.dll"},
		{u"Windows.Media.Core.MediaSource", u"raven-twinapi.dll"}, {u"Windows.Media.Playback.MediaPlaybackItem", u"raven-twinapi.dll"},
		{u"Windows.Media.Playback.MediaPlayer", u"raven-twinapi.dll"},
		{u"Windows.Media.Streaming.Adaptive.AdaptiveMediaSource", u"raven-twinapi.dll"},
		{u"Windows.UI.Core.CoreWindow", u"raven-twinapi.dll"}, {u"Windows.UI.Core.CoreCursor", u"raven-twinapi.dll"},
		{u"Windows.UI.Core.SystemNavigationManager", u"raven-twinapi.dll"},
		{u"Windows.Graphics.Display.DisplayInformation", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.Package", u"raven-twinapi.dll"}, {u"Windows.ApplicationModel.PackageCatalog", u"raven-twinapi.dll"},
		{u"Windows.Storage.ApplicationData", u"raven-twinapi.dll"},
		{u"Windows.Foundation.Metadata.ApiInformation", u"raven-twinapi.dll"}, {u"Windows.Foundation.PropertyValue", u"raven-twinapi.dll"},
		{u"Windows.Foundation.Collections.PropertySet", u"raven-twinapi.dll"},
		{u"Windows.Storage.ApplicationDataCompositeValue", u"raven-twinapi.dll"},
		{u"Windows.Storage.StorageFile", u"raven-twinapi.dll"}, {u"Windows.Storage.StorageFolder", u"raven-twinapi.dll"},
		{u"Windows.Storage.FileIO", u"raven-twinapi.dll"}, {u"Windows.Storage.Streams.Buffer", u"raven-twinapi.dll"},
		{u"Windows.Storage.Streams.DataReader", u"raven-twinapi.dll"}, {u"Windows.Storage.Streams.DataWriter", u"raven-twinapi.dll"},
		{u"Windows.Data.Json.JsonValue", u"raven-twinapi.dll"}, {u"Windows.Data.Json.JsonObject", u"raven-twinapi.dll"},
		{u"Windows.Data.Json.JsonArray", u"raven-twinapi.dll"}, {u"Windows.Data.Json.JsonError", u"raven-twinapi.dll"},
		{u"Windows.Data.Xml.Dom.XmlDocument", u"raven-twinapi.dll"}, {u"Windows.Data.Xml.Dom.XmlLoadSettings", u"raven-twinapi.dll"},
		{u"Windows.Storage.Streams.InMemoryRandomAccessStream", u"raven-twinapi.dll"},
		{u"Windows.Storage.Streams.RandomAccessStream", u"raven-twinapi.dll"},
		{u"Windows.Storage.Streams.RandomAccessStreamReference", u"raven-twinapi.dll"},
		{u"Windows.Storage.KnownFolders", u"raven-twinapi.dll"},
		{u"Windows.Storage.Pickers.FileOpenPicker", u"raven-twinapi.dll"},
		{u"Windows.Storage.Pickers.FileSavePicker", u"raven-twinapi.dll"},
		{u"Windows.Storage.Pickers.FolderPicker", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.DataTransfer.Clipboard", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.DataTransfer.ClipboardContentOptions", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.DataTransfer.DataPackage", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.DataTransfer.HtmlFormatHelper", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.DataTransfer.StandardDataFormats", u"raven-twinapi.dll"},
		{u"Windows.System.Launcher", u"raven-twinapi.dll"}, {u"Windows.System.LauncherOptions", u"raven-twinapi.dll"},
		{u"Windows.UI.Notifications.ToastNotification", u"raven-twinapi.dll"},
		{u"Windows.UI.Notifications.ToastNotificationManager", u"raven-twinapi.dll"},
		{u"Windows.UI.Popups.MessageDialog", u"raven-twinapi.dll"},
		{u"Windows.UI.Popups.PopupMenu", u"raven-twinapi.dll"},
		{u"Windows.UI.Popups.UICommand", u"raven-twinapi.dll"},
		{u"Windows.UI.Popups.UICommandSeparator", u"raven-twinapi.dll"},
		{u"Windows.UI.ViewManagement.ApplicationView", u"raven-twinapi.dll"},
		{u"Windows.Security.Cryptography.CryptographicBuffer", u"raven-twinapi.dll"},
		{u"Windows.Security.Cryptography.Core.HashAlgorithmProvider", u"raven-twinapi.dll"},
		{u"Windows.Security.Cryptography.Core.HashAlgorithmNames", u"raven-twinapi.dll"},
		{u"Windows.Security.Cryptography.Core.MacAlgorithmProvider", u"raven-twinapi.dll"},
		{u"Windows.Security.Cryptography.Core.MacAlgorithmNames", u"raven-twinapi.dll"},
		{u"Windows.Security.Cryptography.Core.CryptographicEngine", u"raven-twinapi.dll"},
		{u"Windows.Security.Cryptography.Core.SymmetricKeyAlgorithmProvider", u"raven-twinapi.dll"},
		{u"Windows.Security.Cryptography.Core.SymmetricAlgorithmNames", u"raven-twinapi.dll"},
		{u"Windows.System.Threading.ThreadPool", u"raven-twinapi.dll"},
		{u"Windows.System.Threading.ThreadPoolTimer", u"raven-twinapi.dll"},
		{u"Windows.System.UserProfile.GlobalizationPreferences", u"raven-twinapi.dll"},
		{u"Windows.Storage.AccessCache.StorageApplicationPermissions", u"raven-twinapi.dll"},
		{u"Windows.Globalization.DateTimeFormatting.DateTimeFormatter", u"raven-twinapi.dll"},
		{u"Windows.Globalization.Calendar", u"raven-twinapi.dll"},
		{u"Windows.Globalization.GeographicRegion", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.Resources.ResourceLoader", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.Resources.Core.ResourceManager", u"raven-twinapi.dll"},
		{u"Windows.ApplicationModel.Resources.Core.ResourceContext", u"raven-twinapi.dll"},
		{u"Microsoft.Windows.ApplicationModel.Resources.ResourceManager", u"raven-twinapi.dll"},
		{u"Microsoft.Windows.ApplicationModel.Resources.KnownResourceQualifierName", u"raven-twinapi.dll"},
		{u"Microsoft.Windows.ApplicationModel.Resources.ResourceLoader", u"raven-twinapi.dll"},
		{u"Windows.Foundation.Uri", u"raven-web.dll"}, {u"Windows.Foundation.WwwFormUrlDecoder", u"raven-web.dll"},
		{u"Windows.Web.Http.HttpClient", u"raven-web.dll"},
		{u"Windows.Web.Http.HttpMethod", u"raven-web.dll"}, {u"Windows.Web.Http.HttpRequestMessage", u"raven-web.dll"},
		{u"Windows.Web.Http.HttpResponseMessage", u"raven-web.dll"}, {u"Windows.Web.Http.Filters.HttpBaseProtocolFilter", u"raven-web.dll"},
		{u"Windows.Web.Http.Headers.HttpDateOrDeltaHeaderValue", u"raven-web.dll"}};
	// The classes are added as the seed is, in memory, and the hive written once if any was missing: thousands of them appended one by
	// one would cost a new prefix seconds.
	seeding = true;
	bool added = false;
	const auto add = [&](const std::u16string &name, const std::u16string &library) {
		for (const bool wow : {false, true}) {
			const std::u16string path = std::u16string(wow ? u"SOFTWARE\\Wow6432Node" : u"SOFTWARE") +
				u"\\Microsoft\\WindowsRuntime\\ActivatableClassId\\" + name;
			if (keys.contains(fold(u"HKEY_LOCAL_MACHINE\\" + path)))
				continue;
			added = true;
			uint64_t key = 0;
			uint32_t disposition = 0;
			if (create(0x80000002ULL, path, key, disposition))
				continue;
			store(key, u"DllPath", std::u16string(wow ? u"C:\\Windows\\SysWOW64\\" : u"C:\\Windows\\System32\\") + library);
			static constexpr uint8_t zero[4]{};
			for (const auto *word : {u"ActivationType", u"Threading", u"TrustLevel"})
				set(key, word, 4, zero);
			close(key);
		}
	};
	for (const auto &[name, library] : runtime_classes)
		add(name, library);
	// The classes of components whose list the build writes from metadata, as winrt-classes/<library>.classes beside the prefix's
	// registry, one class a line: Windows.UI.Xaml's hundreds.
	std::error_code error;
	for (const auto &entry : std::filesystem::directory_iterator(file.parent_path() / "winrt-classes", error)) {
		if (entry.path().extension() != ".classes")
			continue;
		const auto stem = entry.path().stem().string();
		const std::u16string library(stem.begin(), stem.end());
		std::ifstream list(entry.path());
		for (std::string line; std::getline(list, line);)
			if (!line.empty() && line.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._") == std::string::npos)
				add(std::u16string(line.begin(), line.end()), library);
	}
	seeding = false;
	if (added)
		save();
}

// The machine's environment, which installers extend (a program's folder added to Path) and the system reads when it starts a session.
// A hive that lacks the key gets the variables every installation has there.
void NativeRegistry::register_system_environment()
{
	const std::u16string path = u"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment";
	if (keys.contains(fold(u"HKEY_LOCAL_MACHINE\\" + path)))
		return;
	uint64_t key = 0;
	uint32_t disposition = 0;
	if (create(0x80000002ULL, path, key, disposition))
		return;
	static constexpr std::pair<const char16_t *, const char16_t *> values[] = {{u"ComSpec", u"%SystemRoot%\\system32\\cmd.exe"},
		{u"OS", u"Windows_NT"}, {u"Path", u"%SystemRoot%\\system32;%SystemRoot%;%SystemRoot%\\System32\\Wbem"},
		{u"PATHEXT", u".COM;.EXE;.BAT;.CMD;.VBS;.VBE;.JS;.JSE;.WSF;.WSH;.MSC"}, {u"PROCESSOR_ARCHITECTURE", u"AMD64"},
		{u"TEMP", u"%SystemRoot%\\TEMP"}, {u"TMP", u"%SystemRoot%\\TEMP"}, {u"windir", u"%SystemRoot%"}};
	for (const auto &[name, value] : values) {
		std::vector<uint8_t> data;
		for (const char16_t *at = value; *at; ++at) {
			data.push_back(uint8_t(*at));
			data.push_back(uint8_t(*at >> 8));
		}
		data.insert(data.end(), {0, 0});
		const std::u16string_view text(value);
		set(key, name, text.find(u'%') != text.npos ? 2 : 1, data);
	}
	close(key);
}

// The event logs every Windows installation keeps, under the service that writes them: programs register their event sources as subkeys
// of a log and fail when the log's key is missing. A hive that lacks them, a new one or one made before they were added, gets them.
void NativeRegistry::register_event_logs()
{
	for (const std::u16string log : {u"Application", u"Security", u"System"}) {
		const auto path = u"SYSTEM\\CurrentControlSet\\Services\\EventLog\\" + log;
		if (keys.contains(fold(u"HKEY_LOCAL_MACHINE\\" + path)))
			continue;
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (create(0x80000002ULL, path, key, disposition))
			continue;
		std::vector<uint8_t> data;
		for (const auto character : u"%SystemRoot%\\System32\\Winevt\\Logs\\" + log + u".evtx") {
			data.push_back(uint8_t(character));
			data.push_back(uint8_t(character >> 8));
		}
		data.insert(data.end(), {0, 0});
		set(key, u"File", 2, data);
		close(key);
	}
}

bool NativeRegistry::holds(const std::u16string &path) const { return keys.contains(fold(path)); }

void NativeRegistry::describe(const value_store &store, const std::u16string &path, const text_values &values)
{
	const bool classes = !path.starts_with(u"SOFTWARE\\");
	if (holds((classes ? u"HKEY_CLASSES_ROOT\\" : u"HKEY_LOCAL_MACHINE\\") + path))
		return;
	uint64_t key = 0;
	uint32_t disposition = 0;
	if (create(classes ? 0x80000000ULL : 0x80000002ULL, path, key, disposition))
		return;
	for (const auto &[name, value] : values)
		store(key, name, value);
	close(key);
}

// The Windows Animation classes of UIAnimation.dll (the manager, the transition library, the transition factory and the timer), which the runtime's own component
// serves to programs of both widths.
void NativeRegistry::register_animation_classes()
{
	static constexpr const char16_t *classes[] = {u"{4C1FC63A-695C-47E8-A339-1A194BE3D0B8}", u"{1D6322AD-AA85-4EF5-A828-86D71067D145}",
		u"{BFCD4A0C-06B6-4384-B768-0DAA792C380E}", u"{8A9B1CDD-FCD7-419C-8B44-42FD17DB1887}"};
	for (const bool wow : {false, true}) for (const auto *clsid : classes) {
		const std::u16string path = std::u16string(wow ? u"Wow6432Node\\CLSID\\" : u"CLSID\\") + clsid + u"\\InprocServer32";
		if (keys.contains(fold(u"HKEY_CLASSES_ROOT\\" + path)))
			continue;
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (create(0x80000000ULL, path, key, disposition))
			continue;
		const auto store = [&](const char16_t *name, std::u16string_view value) {
			std::vector<uint8_t> data;
			for (const auto character : value) {
				data.push_back(uint8_t(character));
				data.push_back(uint8_t(character >> 8));
			}
			data.insert(data.end(), {0, 0});
			set(key, name, 1, data);
		};
		store(u"", wow ? u"C:\\Windows\\SysWOW64\\UIAnimation.dll" : u"C:\\Windows\\System32\\UIAnimation.dll");
		store(u"ThreadingModel", u"Both");
		close(key);
	}
}

void NativeRegistry::seed()
{
	seeding = true;
	// A hive that has some of these already, such as one imported from an installation, keeps what it holds and gains only what it lacks.
	bool added = false;
	const auto fill = [&](uint64_t key, std::u16string_view name, uint32_t type, std::span<const uint8_t> data) {
		uint32_t present_type = 0;
		std::vector<uint8_t> present;
		if (query(key, name, present_type, present) == 2) {
			set(key, name, type, data);
			added = true;
		}
	};
	const auto bytes_of = [](std::u16string_view text) {
		std::vector<uint8_t> data;
		for (const auto character : text) {
			data.push_back(uint8_t(character));
			data.push_back(uint8_t(character >> 8));
		}
		data.push_back(0);
		data.push_back(0);
		return data;
	};
	const auto text = [&](const char16_t *path, const char16_t *name, std::u16string_view value) {
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (create(0x80000002ULL, path, key, disposition))
			return;
		fill(key, name, 1, bytes_of(value));
		close(key);
	};
	const auto number = [&](const char16_t *path, const char16_t *name, uint32_t value) {
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (create(0x80000002ULL, path, key, disposition))
			return;
		const uint8_t data[4] = {uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)};
		fill(key, name, 4, data);
		close(key);
	};
	// The 64-bit view of the machine hive, and the 32-bit view that 32-bit programs reach through Wow6432Node.
	for (const bool wow : {false, true}) {
		const std::u16string root = wow ? u"SOFTWARE\\Wow6432Node" : u"SOFTWARE";
		const auto files = root + u"\\Microsoft\\Windows\\CurrentVersion";
		const auto system = root + u"\\Microsoft\\Windows NT\\CurrentVersion";
		const std::u16string program = wow ? u"C:\\Program Files (x86)" : u"C:\\Program Files";
		text(files.c_str(), u"ProgramFilesDir", program);
		text(files.c_str(), u"CommonFilesDir", program + u"\\Common Files");
		text(files.c_str(), u"ProgramFilesDir (x86)", u"C:\\Program Files (x86)");
		text(files.c_str(), u"CommonFilesDir (x86)", u"C:\\Program Files (x86)\\Common Files");
		text(files.c_str(), u"ProgramW6432Dir", u"C:\\Program Files");
		text(files.c_str(), u"CommonW6432Dir", u"C:\\Program Files\\Common Files");
		text(files.c_str(), u"ProgramFilesPath", u"%ProgramFiles%");
		text(files.c_str(), u"DevicePath", u"%SystemRoot%\\inf");
		// Where a program's WebView2 loader finds the runtime's WebView2 runtime: the folder named after its version.
		text((root + u"\\Microsoft\\EdgeUpdate\\ClientState\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}").c_str(), u"EBWebView",
			u"C:\\Windows\\System32\\raven-webview\\" RAVEN_WEBVIEW_VERSION);
		text(system.c_str(), u"ProductName", u"Windows 10 Pro");
		text(system.c_str(), u"EditionID", u"Professional");
		text(system.c_str(), u"InstallationType", u"Client");
		text(system.c_str(), u"CurrentVersion", u"6.3");
		text(system.c_str(), u"CurrentBuild", u"19045");
		text(system.c_str(), u"CurrentBuildNumber", u"19045");
		text(system.c_str(), u"DisplayVersion", u"22H2");
		text(system.c_str(), u"ReleaseId", u"2009");
		text(system.c_str(), u"SystemRoot", u"C:\\Windows");
		text(system.c_str(), u"RegisteredOwner", u"User");
		text(system.c_str(), u"RegisteredOrganization", u"");
		number(system.c_str(), u"CurrentMajorVersionNumber", 10);
		number(system.c_str(), u"CurrentMinorVersionNumber", 0);
		number(system.c_str(), u"UBR", 2364);
		// Where the .NET Framework's versions live, which the system's mscoree finds the installed runtime under: each registry view names
		// the Framework of its width.
		text((root + u"\\Microsoft\\.NETFramework").c_str(), u"InstallRoot", wow ? u"C:\\Windows\\Microsoft.NET\\Framework\\" :
			u"C:\\Windows\\Microsoft.NET\\Framework64\\");
		// The codecs for video and for sound and the devices of the MCI, with the files each device plays.
		for (const auto &[code, library] : std::initializer_list<std::pair<const char16_t *, const char16_t *>>{{u"vidc.mrle", u"msrle32.dll"}, {u"vidc.msvc", u"msvidc32.dll"},
			{u"vidc.cvid", u"iccvid.dll"}, {u"vidc.yuy2", u"msyuv.dll"}, {u"vidc.uyvy", u"msyuv.dll"}, {u"vidc.yvyu", u"msyuv.dll"}, {u"vidc.iyuv", u"iyuv_32.dll"},
			{u"vidc.i420", u"iyuv_32.dll"}, {u"vidc.yvu9", u"tsbyuv.dll"}, {u"msacm.imaadpcm", u"imaadp32.acm"}, {u"msacm.msadpcm", u"msadp32.acm"}, {u"msacm.msg711", u"msg711.acm"},
			{u"msacm.msgsm610", u"msgsm32.acm"}, {u"msacm.l3acm", u"l3codeca.acm"}})
			text((system + u"\\Drivers32").c_str(), code, library);
		for (const auto &[device, library] : std::initializer_list<std::pair<const char16_t *, const char16_t *>>{{u"AVIVideo", u"mciavi32.dll"}, {u"CDAudio", u"mcicda.dll"},
			{u"MPEGVideo", u"mciqtz32.dll"}, {u"Sequencer", u"mciseq.dll"}, {u"WaveAudio", u"mciwave.dll"}})
			text((system + u"\\MCI32").c_str(), device, library);
		const auto extensions = system + u"\\MCI Extensions";
		text(extensions.c_str(), u"avi", u"avivideo");
		text(extensions.c_str(), u"cda", u"CDAudio");
		text(extensions.c_str(), u"Mid", u"Sequencer");
		text(extensions.c_str(), u"rmi", u"Sequencer");
		text(extensions.c_str(), u"Wav", u"WaveAudio");
		for (const char16_t *const extension : {u"aif", u"aifc", u"aiff", u"asf", u"asx", u"au", u"m1v", u"m3u", u"mov", u"mp2", u"mp3", u"mp4", u"mpa", u"mpe", u"mpeg", u"mpg", u"snd",
			u"wax", u"wm", u"wma", u"wmv", u"wmx", u"wvx"})
			text(extensions.c_str(), extension, u"MPEGVideo");
		// DirectX 9.0c, which Windows 10 reports as its DirectX version and the DirectX redistributable checks before it installs.
		const auto directx = root + u"\\Microsoft\\DirectX";
		text(directx.c_str(), u"Version", u"4.09.00.0904");
		// Internet Explorer 11, a part of Windows 10 whose version installers read as a requirement.
		const auto explorer = root + u"\\Microsoft\\Internet Explorer";
		text(explorer.c_str(), u"Version", u"9.11.19041.2364");
		text(explorer.c_str(), u"svcVersion", u"11.0.19041.2364");
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (!create(0x80000002ULL, directx, key, disposition)) {
			const uint8_t installed[8] = {0, 0, 0, 9, 0, 0, 0, 0};
			fill(key, u"InstalledVersion", 3, installed);
			close(key);
		}
	}
	// The services every Windows installation has: the Windows Installer, started on demand, which installers stop and start.
	{
		const auto service = u"SYSTEM\\CurrentControlSet\\Services\\msiserver";
		text(service, u"DisplayName", u"Windows Installer");
		text(service, u"Description", u"Adds, modifies, and removes applications provided as a Windows Installer (*.msi, *.msp) package.");
		text(service, u"ObjectName", u"LocalSystem");
		number(service, u"Type", 0x10);
		number(service, u"Start", 3);
		number(service, u"ErrorControl", 1);
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (!create(0x80000002ULL, service, key, disposition)) {
			fill(key, u"ImagePath", 2, bytes_of(u"%systemroot%\\system32\\msiexec.exe /V"));
			close(key);
		}
	}
	// Services that every Windows has and that installers look for; nothing runs them here, so starting one fails as a missing file does.
	for (const auto &[name, display, image] : std::initializer_list<std::tuple<std::u16string, std::u16string, std::u16string>>{
		{u"wuauserv", u"Windows Update", u"%systemroot%\\system32\\svchost.exe -k netsvcs -p"},
		{u"TrustedInstaller", u"Windows Modules Installer", u"%SystemRoot%\\servicing\\TrustedInstaller.exe"},
		{u"BITS", u"Background Intelligent Transfer Service", u"%SystemRoot%\\System32\\svchost.exe -k netsvcs -p"}}) {
		const auto service = u"SYSTEM\\CurrentControlSet\\Services\\" + name;
		text(service.c_str(), u"DisplayName", display);
		text(service.c_str(), u"ObjectName", u"LocalSystem");
		number(service.c_str(), u"Type", 0x20);
		number(service.c_str(), u"Start", 3);
		number(service.c_str(), u"ErrorControl", 1);
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (!create(0x80000002ULL, service, key, disposition)) {
			fill(key, u"ImagePath", 2, bytes_of(image));
			close(key);
		}
	}
	// The classes of devices and of the interfaces to them, which programs and setup files look up by their GUIDs.
	for (const auto &setup : setup_classes()) {
		const auto path = u"SYSTEM\\CurrentControlSet\\Control\\Class\\" + guid_text(setup.guid);
		text(path.c_str(), u"", setup.label);
		text(path.c_str(), u"Class", setup.name);
	}
	for (const auto &group : {hid_interface, display_interface, disk_interface}) {
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (!create(0x80000002ULL, u"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\" + guid_text(group), key, disposition))
			close(key);
	}
	// The hardware profile Windows makes as it is installed, the current one: GetCurrentHwProfile reports its GUID, which programs keep as
	// a mark of the machine, so it is made once for the prefix at random and kept.
	{
		const auto profile = u"SYSTEM\\CurrentControlSet\\Control\\IDConfigDB\\Hardware Profiles\\0001";
		number(u"SYSTEM\\CurrentControlSet\\Control\\IDConfigDB", u"CurrentConfig", 1);
		text(profile, u"FriendlyName", u"Profile 1");
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (!create(0x80000002ULL, profile, key, disposition)) {
			uint32_t type = 0;
			std::vector<uint8_t> present;
			if (query(key, u"HwProfileGuid", type, present) == 2) {
				std::array<uint8_t, 16> random{};
				std::ifstream source("/dev/urandom", std::ios::binary);
				source.read(reinterpret_cast<char *>(random.data()), random.size());
				// A version 4 GUID, written as Windows writes it: lower case, in braces.
				random[6] = uint8_t((random[6] & 0x0f) | 0x40);
				random[8] = uint8_t((random[8] & 0x3f) | 0x80);
				static constexpr char digits[] = "0123456789abcdef";
				std::u16string guid = u"{";
				for (size_t index = 0; index < random.size(); ++index) {
					if (index == 4 || index == 6 || index == 8 || index == 10)
						guid += u'-';
					guid += char16_t(digits[random[index] >> 4]);
					guid += char16_t(digits[random[index] & 15]);
				}
				guid += u'}';
				fill(key, u"HwProfileGuid", 1, bytes_of(guid));
			}
			close(key);
		}
	}
	// Keys every installation has, empty until a program adds to them: some programs open them to write a value and fail when they are
	// missing, as the Chrome updater's setup does with the user's Run key.
	for (const auto &[root, path] : std::initializer_list<std::pair<uint64_t, const char16_t *>>{
		{0x80000001ULL, u"Software\\Microsoft\\Windows\\CurrentVersion\\Run"}, {0x80000001ULL, u"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce"},
		{0x80000002ULL, u"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run"}, {0x80000002ULL, u"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\RunOnce"},
		{0x80000002ULL, u"SOFTWARE\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Run"},
		{0x80000002ULL, u"SOFTWARE\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\RunOnce"}}) {
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (!create(root, path, key, disposition)) {
			added = added || disposition == 1;
			close(key);
		}
	}
	// The control panel's values of a new profile, which SystemParametersInfo changes; a profile that has the last of them was given all.
	{
		constexpr uint64_t current_user = 0x80000001ULL;
		uint64_t key = 0;
		uint32_t type = 0;
		std::vector<uint8_t> present;
		bool given = false;
		if (!open(current_user, u"Control Panel\\Desktop\\WindowMetrics", key)) {
			given = !query(key, u"AppliedDPI", type, present);
			close(key);
		}
		if (!given)
			for (const auto &value : control_panel_defaults()) {
				uint32_t disposition = 0;
				if (create(current_user, u"Control Panel\\" + value.path, key, disposition))
					continue;
				fill(key, value.name, value.type, value.data);
				close(key);
			}
	}
	// Windows Installer keeps what it knows about installed products in the 64-bit view, whatever the width of the setup. Raven's
	// engine once wrote what 32-bit setups installed under Wow6432Node, where 64-bit programs never look: a hive from then has that
	// moved to the 64-bit view, what is already there kept as it is.
	const std::u16string stale = fold(u"HKEY_LOCAL_MACHINE\\SOFTWARE\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData");
	const std::u16string_view target = u"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData";
	std::vector<std::u16string> moved;
	for (auto found = keys.lower_bound(stale); found != keys.end() && found->first.starts_with(stale); ++found)
		if (found->first.size() == stale.size() || found->first[stale.size()] == u'\\')
			moved.push_back(found->first);
	if (!moved.empty()) {
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (!create(0x80000002ULL, u"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer", key, disposition))
			close(key);
		for (const auto &folded : moved) {
			const auto source = keys.find(folded);
			const std::u16string path = std::u16string(target) + source->second.path.substr(stale.size());
			auto &destination = keys.try_emplace(fold(path), Key{path, {}}).first->second;
			for (auto &[name, value] : source->second.values)
				destination.values.try_emplace(name, std::move(value));
			keys.erase(source);
		}
		added = true;
	}
	added = split_classes() || added;
	seeding = false;
	if (added)
		save();
}

// The parts of the classes each width has its own of; the rest, such as TypeLib and AppID, both share.
static bool own_of_each_width(std::u16string_view folded)
{
	const auto part = folded.substr(0, folded.find(u'\\'));
	return part == u"CLSID" || part == u"INTERFACE" || part == u"DIRECTSHOW" || part == u"MEDIA TYPE" || part == u"MEDIAFOUNDATION";
}

std::u16string NativeRegistry::narrow_classes(uint64_t parent, std::u16string path) const
{
	while (!path.empty() && path.back() == u'\\')
		path.pop_back();
	const auto upper = fold(path);
	for (size_t at = 0; at < upper.size(); at = std::min(upper.find(u'\\', at), upper.size() - 1) + 1) {
		if (!own_of_each_width(std::u16string_view(upper).substr(at)))
			continue;
		const std::lock_guard guarded(guard);
		std::u16string folded, display;
		if (resolve(parent, path, folded, display) && folded == u"HKEY_CLASSES_ROOT\\" + upper.substr(at))
			path.insert(at, u"Wow6432Node\\");
		break;
	}
	return path;
}

bool NativeRegistry::split_classes()
{
	const std::u16string marker = u"HKEY_LOCAL_MACHINE\\SOFTWARE\\RAVEN", mark = fold(u"ClassViews");
	if (const auto known = keys.find(marker); known != keys.end() && known->second.values.contains(mark))
		return false;
	uint64_t key = 0;
	uint32_t disposition = 0;
	for (const auto part : {u"CLSID", u"Interface"})
		if (!create(0x80000000ULL, std::u16string(u"Wow6432Node\\") + part, key, disposition))
			close(key);
	// What 32-bit programs once left below the software key's own 32-bit view goes where that name leads now.
	const std::u16string stale = u"HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432NODE\\CLASSES";
	std::vector<std::u16string> left;
	for (auto at = keys.lower_bound(stale); at != keys.end() && at->first.starts_with(stale); ++at)
		if (at->first.size() == stale.size() || at->first[stale.size()] == u'\\')
			left.push_back(at->first);
	for (const auto &old : left) {
		const auto source = keys.find(old);
		const auto shown = source->second.path.substr(source->second.path.find(u'\\') + 1);
		auto values = std::move(source->second.values);
		keys.erase(source);
		if (create(0x80000002ULL, shown, key, disposition))
			continue;
		auto &target = keys.at(open_keys.at(key)).values;
		for (auto &[name, value] : values)
			target.try_emplace(name, std::move(value));
		close(key);
	}
	const std::u16string root = u"HKEY_CLASSES_ROOT\\", narrow = root + u"WOW6432NODE\\";
	std::vector<std::pair<std::u16string, Key>> copies;
	std::u16string skipped;
	for (auto at = keys.lower_bound(root); at != keys.end() && at->first.starts_with(root); ++at) {
		const std::u16string_view rest = std::u16string_view(at->first).substr(root.size());
		const auto part = rest.find(u'\\');
		if (part == rest.npos || !own_of_each_width(rest))
			continue;
		// A class the 32-bit view has already stays whole as it is there.
		const std::u16string name(rest.substr(0, rest.find(u'\\', part + 1)));
		if (name == skipped)
			continue;
		if (keys.contains(narrow + name)) {
			skipped = name;
			continue;
		}
		copies.emplace_back(rest, Key{u"HKEY_CLASSES_ROOT\\Wow6432Node" + at->second.path.substr(root.size() - 1), at->second.values});
	}
	for (auto &[rest, copy] : copies) {
		const auto parent = narrow + rest.substr(0, rest.find(u'\\'));
		if (!keys.contains(parent))
			keys.emplace(parent, Key{copy.path.substr(0, parent.size()), {}});
		keys.emplace(narrow + rest, std::move(copy));
	}
	if (create(0x80000002ULL, u"SOFTWARE\\Raven", key, disposition))
		return !copies.empty();
	const std::array<uint8_t, 4> one{1};
	set(key, u"ClassViews", 4, one);
	close(key);
	return true;
}

bool NativeRegistry::resolve(uint64_t parent, std::u16string_view path, std::u16string &folded, std::u16string &display) const
{
	std::u16string base;
	std::u16string shown;
	const auto overridden = predefined(parent) ? overrides.find(uint32_t(parent)) : overrides.end();
	if (overridden != overrides.end() && keys.contains(overridden->second)) {
		base = overridden->second;
		shown = keys.at(base).path;
	} else if (predefined(parent)) {
		static const char16_t *const names[] = {u"HKEY_CLASSES_ROOT", u"HKEY_CURRENT_USER", u"HKEY_LOCAL_MACHINE", u"HKEY_USERS"};
		shown = names[uint32_t(parent) - 0x80000000U];
		base = fold(shown);
	} else {
		const auto found = open_keys.find(parent);
		if (found == open_keys.end())
			return false;
		base = found->second;
		const auto own = keys.find(base);
		if (own == keys.end())
			return false;
		shown = own->second.path;
	}
	std::u16string tail(path);
	while (!tail.empty() && tail.front() == u'\\')
		tail.erase(0, 1);
	while (!tail.empty() && tail.back() == u'\\')
		tail.pop_back();
	display = shown;
	folded = base;
	if (!tail.empty()) {
		display += u'\\';
		display += tail;
		folded += u'\\';
		folded += fold(tail);
	}
	// The classes in the 32-bit view of the machine's software are the shared ones but for the parts each width has its own of.
	static const std::u16string narrow = u"HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432NODE\\CLASSES";
	if (folded.starts_with(narrow) && (folded.size() == narrow.size() || folded[narrow.size()] == u'\\')) {
		const bool own = folded.size() > narrow.size() && own_of_each_width(std::u16string_view(folded).substr(narrow.size() + 1));
		folded = (own ? u"HKEY_CLASSES_ROOT\\WOW6432NODE" : u"HKEY_CLASSES_ROOT") + folded.substr(narrow.size());
		display = (own ? u"HKEY_CLASSES_ROOT\\Wow6432Node" : u"HKEY_CLASSES_ROOT") + display.substr(narrow.size());
	}
	// The same keys under their other names: the classes of the machine and of the user are the classes root, and the user's own
	// hive under HKEY_USERS is the current user.
	static const std::pair<std::u16string, std::u16string> aliases[] = {
		{fold(u"hkey_local_machine\\software\\classes"), u"HKEY_CLASSES_ROOT"},
		{fold(u"hkey_current_user\\software\\classes"), u"HKEY_CLASSES_ROOT"},
		{fold(u"hkey_users\\s-1-5-21-1000-1000-1000-1000_classes"), u"HKEY_CLASSES_ROOT"},
		{fold(u"hkey_users\\s-1-5-21-1000-1000-1000-1000"), u"HKEY_CURRENT_USER"}};
	for (const auto &[alias, target] : aliases) {
		if (folded.starts_with(alias) && (folded.size() == alias.size() || folded[alias.size()] == u'\\')) {
			folded = fold(target) + folded.substr(alias.size());
			display = target + display.substr(alias.size());
			break;
		}
	}
	return true;
}

uint32_t NativeRegistry::create(uint64_t parent, std::u16string_view path, uint64_t &key, uint32_t &disposition)
{
	const std::lock_guard guarded(guard);
	refresh();
	std::u16string folded, display;
	if (!resolve(parent, path, folded, display))
		return open_keys.contains(parent) ? key_deleted : bad_handle;
	if (display.find(u"\\\\") != display.npos)
		return invalid_parameter;
	if (open_keys.size() >= 10000)
		return 8;
	disposition = 2;
	show_time_zones(folded);
	// Every ancestor exists once a key does, so enumeration of parents stays consistent.
	std::string records;
	size_t end = 0;
	std::u16string made;
	while (end != folded.npos) {
		end = folded.find(u'\\', end + 1);
		const auto partial = folded.substr(0, end);
		const auto known = keys.find(partial);
		if (known != keys.end() && known->second.given && partial != folded)
			records += keep(known->second);
		if (known == keys.end()) {
			if (made.empty())
				made = partial;
			keys.emplace(partial, Key{display.substr(0, end), {}});
			records += "K\t" + escape(display.substr(0, end)) + '\n';
			if (partial == folded)
				disposition = 1;
		}
	}
	key = new_key_handle();
	if (!key)
		return 8;
	open_keys.emplace(key, folded);
	// A key made where none was belongs to the program that made it, and goes to the shared hive.
	if (!made.empty() && layer_claim && !private_hive_of(folded) && !layer_owns(made))
		layer_claim(made);
	if (!records.empty())
		journal(records, folded);
	return 0;
}

uint32_t NativeRegistry::open(uint64_t parent, std::u16string_view path, uint64_t &key)
{
	const std::lock_guard guarded(guard);
	refresh();
	std::u16string folded, display;
	if (!resolve(parent, path, folded, display))
		return open_keys.contains(parent) ? key_deleted : bad_handle;
	show_time_zones(folded);
	if (!keys.contains(folded))
		return file_not_found;
	if (open_keys.size() >= 10000)
		return 8;
	key = new_key_handle();
	if (!key)
		return 8;
	open_keys.emplace(key, folded);
	return 0;
}

uint32_t NativeRegistry::override_root(uint64_t root, uint64_t key)
{
	const std::lock_guard guarded(guard);
	if (!predefined(root))
		return bad_handle;
	if (!key) {
		overrides.erase(uint32_t(root));
		return 0;
	}
	const auto found = open_keys.find(key);
	if (found == open_keys.end())
		return bad_handle;
	overrides[uint32_t(root)] = found->second;
	return 0;
}

uint32_t NativeRegistry::close(uint64_t key)
{
	const std::lock_guard guarded(guard);
	if (predefined(key))
		return 0;
	if (!open_keys.erase(key))
		return bad_handle;
	if (release)
		release(key);
	if (!private_hives.empty())
		drop_unused_private();
	return 0;
}

uint32_t NativeRegistry::open_private(const std::u16string &name, const std::function<uint32_t(uint64_t)> &fill, std::function<void(uint64_t)> store, uint64_t &key)
{
	const std::lock_guard guarded(guard);
	const auto shown = std::u16string(private_name) + name, folded = fold(shown);
	key = new_key_handle();
	if (!key)
		return 8;
	open_keys.emplace(key, folded);
	if (private_hives.contains(folded))
		return 0;
	keys.emplace(folded, Key{shown, {}});
	private_hives.emplace(folded, PrivateHive{});
	const auto status = fill(key);
	auto &hive = private_hives.at(folded);
	hive.changed = false;
	if (status)
		close(key);
	else
		hive.store = std::move(store);
	return status;
}

NativeRegistry::PrivateHive *NativeRegistry::private_hive_of(std::u16string_view folded)
{
	if (private_hives.empty() || !folded.starts_with(private_root))
		return nullptr;
	const auto found = private_hives.find(std::u16string(folded.substr(0, folded.find(u'\\'))));
	return found == private_hives.end() ? nullptr : &found->second;
}

void NativeRegistry::store_private(const std::u16string &root, PrivateHive &hive)
{
	if (!hive.changed || !hive.store)
		return;
	// No key a program holds has this value.
	constexpr uint64_t whole = 1;
	hive.changed = false;
	open_keys.emplace(whole, root);
	hive.store(whole);
	open_keys.erase(whole);
}

void NativeRegistry::flush_private()
{
	const std::lock_guard guarded(guard);
	for (auto &[root, hive] : private_hives)
		store_private(root, hive);
}

void NativeRegistry::drop_unused_private()
{
	const auto of = [](std::u16string_view path, std::u16string_view root) {
		return path.starts_with(root) && (path.size() == root.size() || path[root.size()] == u'\\');
	};
	for (auto at = private_hives.begin(); at != private_hives.end();) {
		const auto &root = at->first;
		if (std::any_of(open_keys.begin(), open_keys.end(), [&](const auto &key) { return of(key.second, root); })) {
			++at;
			continue;
		}
		store_private(root, at->second);
		const auto first = keys.lower_bound(root);
		keys.erase(first, std::find_if(first, keys.end(), [&](const auto &item) { return !of(item.first, root); }));
		at = private_hives.erase(at);
	}
}

void NativeRegistry::clear_shared()
{
	std::vector<std::pair<std::u16string, Key>> own;
	if (!private_hives.empty())
		for (auto at = keys.lower_bound(private_root); at != keys.end() && at->first.starts_with(private_root); ++at)
			own.emplace_back(at->first, std::move(at->second));
	keys.clear();
	for (auto &[folded, key] : own)
		keys.emplace(folded, std::move(key));
}

void NativeRegistry::leave()
{
	// The space the keys' values came from may be gone by now.
	allocate = {};
	release = {};
	open_keys.clear();
	try {
		flush_private();
	} catch (const std::exception &) {
	}
}

uint32_t NativeRegistry::query(uint64_t key, std::u16string_view name, uint32_t &type, std::vector<uint8_t> &data) const
{
	const std::lock_guard guarded(guard);
	refresh();
	const auto found = open_keys.find(key);
	if (found == open_keys.end())
		return predefined(key) ? file_not_found : bad_handle;
	const auto &values = keys.at(found->second).values;
	const auto value = values.find(fold(name));
	if (value == values.end())
		return file_not_found;
	type = value->second.type;
	data = value->second.data;
	return 0;
}

uint32_t NativeRegistry::set(uint64_t key, std::u16string_view name, uint32_t type, std::span<const uint8_t> data)
{
	const std::lock_guard guarded(guard);
	refresh();
	const auto found = open_keys.find(key);
	if (found == open_keys.end())
		return predefined(key) ? 5 : bad_handle;
	if (!keys.contains(found->second))
		return key_deleted;
	if (data.size() > 1024 * 1024)
		return 234;
	auto &target = keys.at(found->second);
	target.values[fold(name)] = Value{std::u16string(name), type, std::vector<uint8_t>(data.begin(), data.end())};
	std::string records;
	for (size_t end = target.given ? found->second.find(u'\\') : found->second.npos; end != found->second.npos;) {
		end = found->second.find(u'\\', end + 1);
		if (const auto known = keys.find(found->second.substr(0, end)); known != keys.end() && known->second.given)
			records += keep(known->second);
	}
	journal(records + "V\t" + escape(target.path) + '\t' + escape(std::u16string(name)) + '\t' + std::to_string(type) + '\t' +
		hex(std::vector<uint8_t>(data.begin(), data.end())) + '\n', found->second);
	return 0;
}

std::string NativeRegistry::keep(Key &key)
{
	key.given = false;
	std::string records = "K\t" + escape(key.path) + '\n';
	for (const auto &[unused, value] : key.values)
		records += "V\t" + escape(key.path) + '\t' + escape(value.name) + '\t' + std::to_string(value.type) + '\t' + hex(value.data) + '\n';
	return records;
}

const std::vector<std::u16string> &NativeRegistry::children(const std::u16string &folded) const
{
	if (listed.changes == keys.changes && listed.folded == folded)
		return listed.names;
	listed = {folded, keys.changes, {}};
	const auto prefix = folded + u'\\';
	for (auto found = keys.lower_bound(prefix); found != keys.end() && found->first.starts_with(prefix);) {
		const auto below = found->first.find(u'\\', prefix.size());
		if (below == found->first.npos) {
			const auto &path = found->second.path;
			listed.names.push_back(path.substr(path.find_last_of(u'\\') + 1));
			++found;
		} else
			// What is below a subkey stands together: on to the first key past it.
			found = keys.lower_bound(found->first.substr(0, below) + char16_t(u'\\' + 1));
	}
	return listed.names;
}

uint32_t NativeRegistry::remove_key(uint64_t parent, std::u16string_view path)
{
	const std::lock_guard guarded(guard);
	refresh();
	std::u16string folded, display;
	if (!resolve(parent, path, folded, display))
		return open_keys.contains(parent) ? key_deleted : bad_handle;
	// No path names the open key itself, as NtDeleteKey deletes it; a predefined root is never deleted.
	if (path.empty() && predefined(parent))
		return 5;
	if (!keys.contains(folded))
		return file_not_found;
	// A key with subkeys cannot be deleted; its values go with it.
	if (!children(folded).empty())
		return 5;
	const auto shown = keys.at(folded).path;
	keys.erase(folded);
	for (auto &[handle, target] : open_keys)
		if (target == folded)
			target.clear();
	journal("X\t" + escape(shown) + "\t1\n", folded);
	return 0;
}

uint32_t NativeRegistry::remove_tree(uint64_t parent, std::u16string_view path)
{
	const std::lock_guard guarded(guard);
	refresh();
	std::u16string folded, display;
	if (!resolve(parent, path, folded, display))
		return open_keys.contains(parent) ? key_deleted : bad_handle;
	const auto found = keys.find(folded);
	if (found == keys.end())
		return file_not_found;
	const auto prefix = folded + u'\\';
	const auto shown = found->second.path;
	keys.erase(keys.lower_bound(prefix), std::find_if(keys.lower_bound(prefix), keys.end(), [&](const auto &item) { return !item.first.starts_with(prefix); }));
	if (path.empty())
		keys.at(folded).values.clear();
	else
		keys.erase(folded);
	for (auto &[handle, target] : open_keys)
		if ((target == folded && !path.empty()) || target.starts_with(prefix))
			target.clear();
	journal("X\t" + escape(shown) + (path.empty() ? "\t0\n" : "\t1\n"), folded);
	return 0;
}

uint32_t NativeRegistry::remove_value(uint64_t key, std::u16string_view name)
{
	const std::lock_guard guarded(guard);
	refresh();
	const auto found = open_keys.find(key);
	if (found == open_keys.end())
		return predefined(key) ? 5 : bad_handle;
	const auto entry = keys.find(found->second);
	if (entry == keys.end())
		return key_deleted;
	if (!entry->second.values.erase(fold(name)))
		return file_not_found;
	journal("Y\t" + escape(entry->second.path) + '\t' + escape(std::u16string(name)) + '\n', entry->first);
	return 0;
}

uint32_t NativeRegistry::enum_key(uint64_t key, uint32_t index, std::u16string &name) const
{
	const std::lock_guard guarded(guard);
	refresh();
	std::u16string folded;
	if (predefined(key)) {
		static const char16_t *const names[] = {u"HKEY_CLASSES_ROOT", u"HKEY_CURRENT_USER", u"HKEY_LOCAL_MACHINE", u"HKEY_USERS"};
		folded = fold(names[uint32_t(key) - 0x80000000U]);
	} else {
		const auto found = open_keys.find(key);
		if (found == open_keys.end())
			return bad_handle;
		folded = found->second;
	}
	if (!keys.contains(folded) && !predefined(key))
		return key_deleted;
	const auto &subkeys = children(folded);
	if (index >= subkeys.size())
		return 259;
	name = subkeys[index];
	return 0;
}

uint32_t NativeRegistry::enum_value(uint64_t key, uint32_t index, std::u16string &name, uint32_t &type, std::vector<uint8_t> &data) const
{
	const std::lock_guard guarded(guard);
	refresh();
	const auto found = open_keys.find(key);
	if (found == open_keys.end())
		return predefined(key) ? 259 : bad_handle;
	const auto entry = keys.find(found->second);
	if (entry == keys.end())
		return key_deleted;
	if (index >= entry->second.values.size())
		return 259;
	auto value = entry->second.values.begin();
	std::advance(value, index);
	name = value->second.name;
	type = value->second.type;
	data = value->second.data;
	return 0;
}

uint32_t NativeRegistry::info(uint64_t key, Info &result) const
{
	const std::lock_guard guarded(guard);
	refresh();
	std::u16string folded, shown;
	if (predefined(key)) {
		static const char16_t *const names[] = {u"HKEY_CLASSES_ROOT", u"HKEY_CURRENT_USER", u"HKEY_LOCAL_MACHINE", u"HKEY_USERS"};
		shown = names[uint32_t(key) - 0x80000000U];
		folded = fold(shown);
	} else {
		const auto found = open_keys.find(key);
		if (found == open_keys.end())
			return bad_handle;
		folded = found->second;
	}
	result = {};
	const auto own = keys.find(folded);
	result.path = own != keys.end() ? own->second.path : shown.empty() ? folded : shown;
	for (const auto &child : children(folded)) {
		++result.subkeys;
		result.longest_subkey = std::max<uint32_t>(result.longest_subkey, uint32_t(child.size()));
	}
	if (own != keys.end())
		for (const auto &[unused, value] : own->second.values) {
			++result.values;
			result.longest_name = std::max<uint32_t>(result.longest_name, uint32_t(value.name.size()));
			result.longest_data = std::max<uint32_t>(result.longest_data, uint32_t(value.data.size()));
		}
	return 0;
}

NativeRegistry::Stamp NativeRegistry::stamp_of(const std::filesystem::path &path)
{
	struct stat status{};
	if (path.empty() || ::stat(path.c_str(), &status))
		return {};
	return {status.st_mtim.tv_sec, status.st_mtim.tv_nsec, status.st_size, static_cast<long long>(status.st_ino)};
}

NativeRegistry::Stamp NativeRegistry::stamp_of(int descriptor)
{
	struct stat status{};
	if (::fstat(descriptor, &status))
		return {};
	return {status.st_mtim.tv_sec, status.st_mtim.tv_nsec, status.st_size, static_cast<long long>(status.st_ino)};
}

// Several processes of a prefix share the hive file: a change made by another one is read before this one looks at or changes the hive.
void NativeRegistry::refresh() const
{
	if (file.empty() || seeding)
		return;
	const auto now = current_stamp();
	const auto layer_now = stamp_of(layer_file);
	if (now == stamp && layer_now == layer_stamp)
		return;
	auto &self = const_cast<NativeRegistry &>(*this);
	// Records appended to the same file are read from where reading stopped; a file written again whole is read from its start. The
	// layer is read again whole after them, as what it holds stands over everything the shared hive says.
	if (now.inode == stamp.inode && now.size >= loaded && loaded > 0)
		self.replay(loaded);
	else {
		self.clear_shared();
		self.load();
		if (zones_shown)
			self.add_time_zones();
	}
	self.replay_layer();
	stamp = now;
	layer_stamp = layer_now;
}

void NativeRegistry::save() const
{
	if (file.empty() || seeding)
		return;
	auto temporary = file;
	temporary += "." + std::to_string(::getpid()) + ".tmp";
	{
		std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
		if (!output)
			throw std::runtime_error("cannot write the registry hive");
		for (const auto &[folded, key] : keys) {
			if (key.given || folded.starts_with(private_root))
				continue;
			output << "K\t" << escape(key.path) << '\n';
			for (const auto &[value_folded, value] : key.values)
				output << "V\t" << escape(key.path) << '\t' << escape(value.name) << '\t' << value.type << '\t' << hex(value.data) << '\n';
		}
		output.flush();
		if (!output)
			throw std::runtime_error("cannot write the registry hive");
	}
	std::filesystem::rename(temporary, file);
	stamp = current_stamp();
	loaded = compacted = stamp.size;
}

bool NativeRegistry::Log::opened(long long inode) const { return descriptor >= 0 && owner == ::getpid() && inode && file == inode; }

int NativeRegistry::Log::open(const std::filesystem::path &path, long long inode)
{
	if (opened(inode))
		return descriptor;
	close();
	descriptor = ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
	owner = ::getpid();
	file = stamp_of(descriptor).inode;
	return descriptor;
}

void NativeRegistry::Log::close()
{
	if (descriptor >= 0)
		::close(descriptor);
	descriptor = -1;
}

void NativeRegistry::journal(const std::string &records, std::u16string_view folded)
{
	if (auto *own = private_hive_of(folded)) {
		own->changed = true;
		return;
	}
	if (file.empty() || seeding)
		return;
	if (!layer_file.empty() && !layer_owns(folded)) {
		// The layer is the program's own; it is read again whole once another process of the program appended to it. Without that the keys
		// here say what it holds already.
		if (!layer_log.opened(layer_stamp.inode))
			std::filesystem::create_directories(layer_file.parent_path());
		const int descriptor = layer_log.open(layer_file, layer_stamp.inode);
		if (descriptor < 0)
			throw std::runtime_error("cannot write the registry layer");
		::flock(descriptor, LOCK_EX);
		const auto before = stamp_of(descriptor);
		const bool known = before == layer_stamp || (layer_stamp == Stamp{} && !before.size);
		size_t written = 0;
		while (written < records.size()) {
			const auto done = ::write(descriptor, records.data() + written, records.size() - written);
			if (done <= 0)
				break;
			written += size_t(done);
		}
		if (known && written == records.size())
			layer_stamp = stamp_of(descriptor);
		::flock(descriptor, LOCK_UN);
		if (written != records.size())
			throw std::runtime_error("cannot write the registry layer");
		return;
	}
	// A process that compacts the hive renames a new file over it, so the file locked must still be the one the path names.
	int descriptor = -1;
	struct stat opened{};
	for (;;) {
		descriptor = log.open(file, stamp.inode);
		if (descriptor < 0)
			throw std::runtime_error("cannot write the registry hive");
		::flock(descriptor, LOCK_EX);
		struct stat named{};
		if (!::fstat(descriptor, &opened) && !::stat(file.c_str(), &named) && opened.st_ino == named.st_ino)
			break;
		::flock(descriptor, LOCK_UN);
		log.close();
	}
	// A hive compacted since it was last read holds every change in a new order, so it is read again from its start.
	if (stamp.inode && static_cast<long long>(opened.st_ino) != stamp.inode) {
		clear_shared();
		loaded = 0;
	}
	// What the other processes appended comes first in the file and this change after it: reading their records and then these again
	// leaves the keys as every process that reads the file sees them. Without any, the keys here are that already.
	const bool known = loaded && opened.st_size == loaded;
	size_t written = 0;
	while (written < records.size()) {
		const auto done = ::write(descriptor, records.data() + written, records.size() - written);
		if (done <= 0)
			break;
		written += size_t(done);
	}
	if (known && written == records.size())
		loaded += (long long)written;
	else {
		const bool whole = !loaded;
		replay(loaded);
		if (whole && zones_shown)
			add_time_zones();
	}
	stamp = stamp_of(descriptor);
	if (written == records.size() && layer_file.empty() && stamp.size > 4 * 1024 * 1024 && stamp.size > 3 * compacted)
		save();
	::flock(descriptor, LOCK_UN);
	if (written != records.size())
		throw std::runtime_error("cannot write the registry hive");
}

void NativeRegistry::replay_layer()
{
	if (layer_file.empty())
		return;
	apply_lines(read_from(layer_file, 0));
}

void NativeRegistry::set_layer(std::filesystem::path layer, std::function<bool(std::u16string_view)> owns,
	std::function<void(std::u16string_view)> claim)
{
	const std::lock_guard guarded(guard);
	layer_file = std::move(layer);
	layer_owns = std::move(owns);
	layer_claim = std::move(claim);
	replay_layer();
	layer_stamp = stamp_of(layer_file);
}

std::unique_ptr<NativeRegistry> NativeRegistry::read(std::filesystem::path file)
{
	auto hive = std::make_unique<NativeRegistry>();
	hive->file = std::move(file);
	hive->stamp = hive->current_stamp();
	hive->load();
	return hive;
}

NativeRegistry::Changes NativeRegistry::changes_since(const NativeRegistry &earlier) const
{
	const std::scoped_lock guarded(guard, earlier.guard);
	refresh();
	Changes changes;
	auto before = earlier.keys.begin();
	for (const auto &[path, key] : keys) {
		while (before != earlier.keys.end() && PathOrder{}(before->first, path))
			++before;
		if (before == earlier.keys.end() || before->first != path)
			changes.made.push_back(path);
		else if (!std::equal(key.values.begin(), key.values.end(), before->second.values.begin(), before->second.values.end(), [](const auto &one, const auto &other) {
				return one.first == other.first && one.second.type == other.second.type && one.second.data == other.second.data;
			}))
			changes.changed.push_back(path);
	}
	return changes;
}

// A hive being read ahead. It is never freed: a process that ends without the registry leaves the thread to the system.
struct NativeRegistry::Ahead {
	NativeRegistry hive;
	Stamp stamp;
	pid_t owner = ::getpid();
	bool read = false;
	std::thread reader;
};

NativeRegistry::Ahead *NativeRegistry::ahead = nullptr;

void NativeRegistry::read_ahead(std::filesystem::path file)
{
	if (ahead)
		return;
	auto *const reading = new Ahead;
	reading->hive.file = std::move(file);
	// The runtime's signals are for the threads that expect them.
	sigset_t all, before;
	::sigfillset(&all);
	::pthread_sigmask(SIG_SETMASK, &all, &before);
	try {
		reading->reader = std::thread([reading] {
			try {
				reading->stamp = reading->hive.current_stamp();
				// The C library opens the memory of a thread other than the first by a page at a time, with a call of the system for each.
				// Blocks taken and given back at once leave it open for the keys, which take several times what their records do; each is
				// smaller than those that get a mapping of their own.
				constexpr long long block = 96 * 1024;
				std::vector<std::unique_ptr<char[]>> room;
				for (long long size = std::min(reading->stamp.size * 8, 4LL << 20); size > 0; size -= block)
					room.push_back(std::make_unique_for_overwrite<char[]>(size_t(block)));
				room.clear();
				reading->read = reading->stamp.size > 0 && reading->hive.replay(0) > 0;
			} catch (const std::exception &) {
				// The registry reads the file itself and reports what is wrong with it.
			}
		});
		ahead = reading;
	} catch (const std::system_error &) {
		delete reading;
	}
	::pthread_sigmask(SIG_SETMASK, &before, nullptr);
}

bool NativeRegistry::take_ahead()
{
	// A process forked since has no such thread.
	if (!ahead || ahead->owner != ::getpid() || ahead->hive.file != file || !ahead->reader.joinable())
		return false;
	ahead->reader.join();
	const auto now = current_stamp();
	if (!ahead->read || now.inode != ahead->stamp.inode || now.size < ahead->hive.loaded)
		return false;
	keys = std::move(ahead->hive.keys);
	loaded = ahead->hive.loaded;
	return true;
}

void NativeRegistry::load()
{
	if (file.empty() || !std::filesystem::exists(file))
		return;
	loaded = compacted = replay(take_ahead() ? loaded : 0);
}

long long NativeRegistry::replay(long long from)
{
	return loaded = from + (long long)apply_lines(read_from(file, from));
}

size_t NativeRegistry::apply_lines(std::string_view records)
{
	recent_path.clear();
	// Only whole lines count: a record another process is still writing is read the next time.
	size_t start = 0;
	for (size_t end; (end = records.find('\n', start)) != records.npos; start = end + 1)
		apply(records.substr(start, end - start));
	return start;
}

void NativeRegistry::apply(std::string_view text)
{
	// The fields of the record, without copies; a record of more fields than any kind has is unknown.
	std::array<std::string_view, 6> fields{};
	size_t count = 0;
	size_t start = 0;
	for (size_t tab; count < fields.size() - 1 && (tab = text.find('\t', start)) != text.npos; start = tab + 1)
		fields[count++] = text.substr(start, tab - start);
	fields[count++] = text.substr(start);
	const auto number = [](std::string_view digits) {
		unsigned long value = 0;
		if (std::from_chars(digits.data(), digits.data() + digits.size(), value).ec != std::errc())
			throw std::runtime_error("registry hive contains an invalid value type");
		return uint32_t(value);
	};
	if (fields[0] == "K" && count == 2) {
		auto path = field_text(fields[1]);
		auto folded = fold(path);
		// A saved hive holds its keys in order, each to be added right after the one before it.
		const auto place = recent_path.empty() || recent_key == keys.end() ? keys.end() : std::next(recent_key);
		recent_key = keys.emplace_hint(place, std::move(folded), Key{std::move(path), {}});
		recent_path = fields[1];
	} else if (fields[0] == "V" && count == 5) {
		const auto name = field_text(fields[2]);
		if (recent_path.empty() || recent_path != fields[1]) {
			recent_key = keys.find(fold(field_text(fields[1])));
			recent_path = fields[1];
		}
		const auto found = recent_key;
		// A value set by a process that had not yet read another one's deletion of the key is lost with the key, as on Windows.
		if (found != keys.end())
			found->second.values.insert_or_assign(found->second.values.end(), fold(name), Value{name, number(fields[3]), unhex(fields[4])});
	} else if (fields[0] == "Y" && count == 3) {
		// A value deleted.
		if (const auto found = keys.find(fold(field_text(fields[1]))); found != keys.end())
			found->second.values.erase(fold(field_text(fields[2])));
	} else if (fields[0] == "X" && count == 3) {
		recent_path.clear();
		// A key deleted with everything below it, or emptied ("0") when it stays.
		const auto folded = fold(field_text(fields[1]));
		const auto prefix = folded + u'\\';
		keys.erase(keys.lower_bound(prefix), std::find_if(keys.lower_bound(prefix), keys.end(), [&](const auto &item) { return !item.first.starts_with(prefix); }));
		if (fields[2] == "0") {
			if (const auto found = keys.find(folded); found != keys.end())
				found->second.values.clear();
		} else
			keys.erase(folded);
	} else if (!text.empty()) {
		throw std::runtime_error("registry hive contains an unknown record");
	}
}

std::vector<std::u16string> virtual_package_roots(NativeRegistry &registry)
{
	std::vector<std::u16string> roots;
	uint64_t key = 0;
	if (registry.open(0x80000002ULL, u"Software\\Microsoft\\AppVISV", key))
		return roots;
	std::u16string name;
	uint32_t type = 0;
	std::vector<uint8_t> data;
	for (uint32_t index = 0; !registry.enum_value(key, index, name, type, data); ++index)
		if (name.size() > 2 && name[1] == u':')
			roots.push_back(name);
	registry.close(key);
	return roots;
}

}
