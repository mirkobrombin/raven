#include "effect_expression.h"

#include "dxbc.h"
#include "expression_tidy.h"
#include "hlsl_codegen.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <optional>

namespace raven::shader {

namespace {

constexpr int deepest = 64;

[[noreturn]] void fail(uint32_t line, const std::string &message) { throw GenerateError{line, message}; }

const Variable *constant_global(const Program &program, const std::string &name)
{
	for (const auto &variable : program.globals)
		if (variable.is_static && variable.name == name)
			return &variable;
	return nullptr;
}

// The tables of registers a program reads and writes, by the numbers its code has for them.
enum Table : uint32_t { none = 0, literal = 1, constant = 2, output = 4, temporary = 7 };

enum Operation : uint32_t {
	op_mov = 0x100, op_neg = 0x101, op_rcp = 0x103, op_frc = 0x104, op_exp = 0x105, op_log = 0x106, op_rsq = 0x107, op_sin = 0x108, op_cos = 0x109,
	op_asin = 0x10a, op_acos = 0x10b, op_atan = 0x10c, op_min = 0x200, op_max = 0x201, op_lt = 0x202, op_ge = 0x203, op_add = 0x204, op_mul = 0x205,
	op_atan2 = 0x206, op_cmp = 0x300,
	// Direct3D 10 programs tell whole numbers from others, and have more to do with both.
	op_sqrt = 0x112, op_ineg = 0x120, op_not, op_itof = 0x130, op_utof, op_ftoi, op_ftou, op_btof, op_btoi, op_itob, op_ftob, op_round, op_floor, op_ceil,
	op_trunc, op_div = 0x208, op_flt = 0x20a, op_fge, op_feq, op_fne, op_ilt = 0x210, op_ige, op_ieq, op_ine, op_uge, op_ult, op_iadd, op_imul = 0x219,
	op_udiv, op_urem, op_imin = 0x21d, op_imax, op_umin, op_umax, op_and = 0x230, op_or, op_xor = 0x233, op_shl, op_ishr, op_ushr, op_movc = 0x301
};

// One number: a place in a table, moved by the registers another number counts.
struct Source {
	Table table = none;
	uint32_t offset = 0;
	Table index_table = none;
	uint32_t index_offset = 0;
	// What it is, and what a literal says.
	Scalar kind = Scalar::floating;
	double value = 0;
};

// The numbers of a value, a matrix's row after row.
struct Value : std::vector<Source> {
	using std::vector<Source>::vector;
	uint32_t rows = 1;
};

class Expression {
public:
	Expression(const Program &program, const FindParameter &parameter) : program(program), parameter(parameter) {}
	virtual ~Expression() = default;

	std::vector<uint8_t> build(const Expr &expr, uint32_t &width)
	{
		const Value value = generate(expr);
		width = uint32_t(value.size());
		for (uint32_t i = 0; i < width; ++i)
			emit(op_mov, {value[i]}, {output, i});
		std::vector<uint32_t> words{0x46580200};
		comment(words, "CTAB", constant_table(0x46580200, "fx"));
		std::vector<uint32_t> numbers{uint32_t((literals.size() + 3) / 4 * 4)};
		literals.resize(numbers[0]);
		for (const double number : literals) {
			const auto bits = std::bit_cast<uint64_t>(number);
			numbers.insert(numbers.end(), {uint32_t(bits), uint32_t(bits >> 32)});
		}
		comment(words, "CLIT", numbers);
		code.insert(code.begin(), instructions);
		comment(words, "FXLC", code);
		words.push_back(0xffff);
		std::vector<uint8_t> bytes(words.size() * 4);
		std::memcpy(bytes.data(), words.data(), bytes.size());
		return bytes;
	}
