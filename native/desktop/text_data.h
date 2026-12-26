#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace raven {

// What Uniscribe knows of one of the scripts it numbers.
struct TextScript {
	enum : uint16_t {
		numeric = 1, complex = 2, needs_words = 4, needs_caret = 8, control = 16, private_use = 32, justify_characters = 64,
		invalid_glyph = 128, invalid_breaks = 256, marks = 512, ambiguous_charset = 1024, varying_clusters = 2048, rejects_invalid = 4096
	};
	uint16_t language;
	uint8_t charset;
	uint16_t flags;
};

std::span<const TextScript> text_scripts();
uint16_t text_script_of(char32_t character);

// The directions of the bidirectional algorithm; the isolates count as letters written from the left, as in Uniscribe.
enum class TextDirection : uint8_t {
	left, right, arabic, european_number, european_separator, european_terminator, arabic_number, common_separator, mark, boundary, paragraph,
	segment, blank, neutral, left_embedding, left_override, right_embedding, right_override, embedding_end
};
TextDirection text_direction_of(char32_t character);

// The character at a place of a text, and how many units it takes; a lone half of a pair is itself.
struct TextCharacter {
	char32_t code;
	size_t length;
};
TextCharacter text_character(std::u16string_view text, size_t at);

// The character that stands in the place of one written from the right, as brackets do; itself when there is none.
char32_t mirrored_character(char32_t character);

// The forms of a letter alone, at the end, at the start and in the middle of a word; 0 for those it lacks, and none for other characters.
struct LetterForms {
	char16_t letter;
	std::array<char16_t, 4> forms;
};
const LetterForms *letter_forms_of(char16_t letter);
// Two letters drawn as one, alone and at the end of a word.
struct JoinedLetters {
	char16_t first, second, alone, end;
};
const JoinedLetters *joined_letters_of(char16_t first, char16_t second);
// The other bracket of a pair, or 0; and whether a bracket begins one.
char32_t paired_bracket(char32_t character);
bool opens_pair(char32_t character);
// The character that is a letter with a mark, or 0.
char16_t marked_letter(char16_t letter, char16_t mark);

// SCRIPT_LOGATTR as Uniscribe gives it to a character alone, before another of its kind, after one, and after a blank; and whether a line
// may end behind the character.
struct BreakKind {
	enum : uint8_t { soft_break = 1, blank = 2, stop = 4, word = 8, invalid = 16 };
	uint8_t alone, begins, follows, after_blank;
	bool ends_line;
};
const BreakKind &break_kind_of(char32_t character);

// Whether ScriptIsComplex finds a character complex, or of no script.
bool complex_character(char16_t character);
bool neutral_character(char16_t character);

}
