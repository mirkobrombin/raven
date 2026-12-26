#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

class NativeRegistry;
struct LocaleRecord;

// A locale as programs name it: a language in a region, a language alone, which answers with the data of the region it is spoken in most,
// or the invariant one.
struct Locale {
	uint32_t id = 0;
	std::u16string name;
	const LocaleRecord *record = nullptr;
	bool neutral = false;
};

// By identifier or name, in any case; nothing for one Windows does not have. The identifiers that stand for the user's locale and for the
// system's, and the name they have, are resolved too.
std::optional<Locale> find_locale(uint32_t id);
std::optional<Locale> find_locale(std::u16string_view name);
// The name with an order of sorting of its own that an identifier's upper half asks for, such as de-DE_phoneb, and back; nothing for others.
std::u16string_view sorted_locale_name(uint32_t id);
uint32_t sorted_locale_id(std::u16string_view name);
// The identifier of the region whose data the locale answers with.
uint32_t region_of(const Locale &locale);

// The locale whose formats the user reads (LC_ALL, LC_TIME or LANG), the one of the programs from before Unicode (LC_CTYPE), whose code
// pages they get, and the one the user reads programs in (LC_MESSAGES). US English where the host says none that Windows knows.
const Locale &user_locale();
const Locale &system_locale();
const Locale &interface_locale();

// Every locale with a region, or every language alone, in the order of their identifiers.
std::vector<Locale> known_locales_list(bool neutral);

// What GetLocaleInfo says of a locale as text; nothing for a kind of information there is none of. Month names come as inside a date when
// asked for.
std::optional<std::u16string> locale_text(const Locale &locale, uint32_t type, bool genitive = false);
uint32_t locale_number(const std::u16string &text);
// The era of our time and the name of the Gregorian calendar in the locale's language.
std::u16string locale_era(const Locale &locale);
std::u16string locale_calendar_name(const Locale &locale);

// What the user changed of their own locale, kept in the registry where Windows keeps it.
class LocaleSettings {
public:
	// Writes the settings of the host's locale and its code pages to the registry first, where they are for another one or none.
	explicit LocaleSettings(NativeRegistry &hive);
	std::optional<std::u16string> changed(uint32_t type);
	bool change(uint32_t type, const std::u16string &text);
	// The user's locale with the changes, or any other.
	std::optional<std::u16string> text(const Locale &locale, uint32_t type);
	// The region the user is in, by its number.
	uint32_t region();
	void set_region(uint32_t number);
	// The last year two digits stand for.
	uint32_t last_short_year();
	void set_last_short_year(uint32_t year);

private:
	void load();
	NativeRegistry &hive;
	std::mutex guard;
	bool loaded = false;
	std::map<uint32_t, std::u16string> changes;
};

// The languages a program chose for its interface, for the whole process or for one thread, over the user's own.
class InterfaceLanguages {
public:
	void set_thread(uint32_t thread, std::vector<Locale> languages);
	void set_process(std::vector<Locale> languages);
	std::vector<Locale> of_thread(uint32_t thread);
	std::vector<Locale> of_process();
	// The first of a thread's, or of the process's.
	std::optional<Locale> chosen(uint32_t thread);

private:
	std::mutex guard;
	std::map<uint32_t, std::vector<Locale>> threads;
	std::vector<Locale> process;
};
InterfaceLanguages &interface_languages();
// The languages a thread takes the resources of a library in when it asks for none, best first: those the program chose, the locale it
// gave the thread, and the user's own.
std::vector<uint32_t> interface_order(uint32_t thread, uint32_t thread_locale);
// How well a language serves such an order, the lowest best: each language itself, without its region and in another, then a resource
// marked with no language, English, and any other.
size_t language_rank(uint32_t language, std::span<const uint32_t> order);

// What GetLocaleInfo answers for the user's locale, for the guest to read: an entry of 8 bytes for each kind below 0x80 and then for 0x1000
// to 0x100f (the offset of its text in characters, or 0xffff for a kind without one, the length without the terminator, and its number, or
// 0xffffffff for a kind that is none), then the texts, each with its terminator, the locale's name first.
constexpr uint32_t locale_table_entries = 0x90;
std::vector<uint8_t> locale_table(LocaleSettings &settings);

}
