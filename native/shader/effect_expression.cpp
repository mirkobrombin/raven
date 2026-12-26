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

protected:
	struct Used {
		const Variable *variable;
		uint32_t first, count;
	};

	const Program &program;
	const FindParameter &parameter;
	std::vector<double> literals;
	std::vector<uint32_t> code;
	uint32_t instructions = 0, temporaries = 0, registers = 0;
	std::vector<Used> used;
	int depth = 0;

	static void comment(std::vector<uint32_t> &words, const char *tag, const std::vector<uint32_t> &content)
	{
		uint32_t name;
		std::memcpy(&name, tag, 4);
		words.push_back(0xfffe | uint32_t(content.size() + 1) << 16);
		words.push_back(name);
		words.insert(words.end(), content.begin(), content.end());
	}

	void operand(const Source &source)
	{
		code.push_back(source.index_table ? 1 : 0);
		if (source.index_table)
			code.insert(code.end(), {source.index_table, source.index_offset});
		code.insert(code.end(), {source.table, source.offset});
	}

	void emit(Operation operation, const std::vector<Source> &inputs, const Source &to)
	{
		code.insert(code.end(), {uint32_t(operation) << 20 | 1, uint32_t(inputs.size())});
		for (const auto &input : inputs)
			operand(input);
		operand(to);
		++instructions;
	}

	Source compute(Operation operation, const std::vector<Source> &inputs)
	{
		const Source to{temporary, temporaries++};
		emit(operation, inputs, to);
		return to;
	}

	virtual Source number(double value)
	{
		for (uint32_t i = 0; i < literals.size(); ++i)
			if (std::bit_cast<uint64_t>(literals[i]) == std::bit_cast<uint64_t>(value))
				return {literal, i};
		literals.push_back(value);
		return {literal, uint32_t(literals.size() - 1)};
	}

	// ---- parameters ----

	// Part of a parameter: the registers it starts at, and what of its type is left once arrays and rows are chosen.
	struct Place {
		uint32_t first = 0;
		Type type;
		Source index;
	};

	uint32_t place_of(const Variable &variable)
	{
		for (const auto &item : used)
			if (item.variable == &variable)
				return item.first;
		uint32_t count = by_columns(variable.type) ? variable.type.columns : variable.type.rows;
		for (const auto size : variable.type.array)
			count *= size;
		used.push_back({&variable, registers, count});
		registers += count;
		return used.back().first;
	}

	// Whether the registers of a matrix hold its columns.
	virtual bool by_columns(const Type &) const { return false; }
	virtual Source register_index(const Expr &at, uint32_t step)
	{
		const Source moved = whole(one(at));
		return step > 1 ? compute(op_mul, {moved, number(step)}) : moved;
	}
	virtual Source register_sum(const Source &a, const Source &b) { return compute(op_add, {a, b}); }

	std::optional<Place> place(const Expr &expr)
	{
		if (expr.kind == Expr::Kind::name) {
			const Variable *variable = parameter(expr.text);
			if (!variable)
				return std::nullopt;
			if (variable->type.shape != Type::Shape::scalar && variable->type.shape != Type::Shape::vector && variable->type.shape != Type::Shape::matrix)
				fail(expr.line, "'" + expr.text + "' is not a number");
			return Place{place_of(*variable), variable->type, {}};
		}
		if (expr.kind != Expr::Kind::index)
			return std::nullopt;
		auto own = place(*expr.operands[0]);
		if (!own || (own->type.array.empty() && (own->type.shape != Type::Shape::matrix || by_columns(own->type))))
			return std::nullopt;
		uint32_t step = own->type.array.empty() ? 1 : by_columns(own->type) ? own->type.columns : own->type.rows;
		if (own->type.array.empty())
			own->type = Type::make_vector(own->type.scalar, own->type.columns);
		else {
			own->type.array.erase(own->type.array.begin());
			for (const auto size : own->type.array)
				step *= size;
		}
		const Expr &at = *expr.operands[1];
		if (at.kind == Expr::Kind::literal) {
			own->first += uint32_t(at.number) * step;
			return own;
		}
		const Source moved = register_index(at, step);
		own->index = own->index.table ? register_sum(own->index, moved) : moved;
		return own;
	}

	virtual Scalar kind_of(const Type &) const { return Scalar::floating; }

	Value read(const Place &from, uint32_t line) const
	{
		if (!from.type.array.empty())
			fail(line, "an array is not a value");
		Value value;
		value.rows = from.type.rows;
		const bool turned = by_columns(from.type);
		for (uint32_t row = 0; row < from.type.rows; ++row)
			for (uint32_t column = 0; column < from.type.columns; ++column)
				value.push_back({constant, (from.first + (turned ? column : row)) * 4 + (turned ? row : column), from.index.table, from.index.offset,
					kind_of(from.type)});
		return value;
	}

	// ---- expressions ----

	Source one(const Expr &expr)
	{
		const Value value = generate(expr);
		if (value.size() != 1)
			fail(expr.line, "expected one number");
		return value[0];
	}

	// The number without what follows its point.
	Source whole(const Source &from)
	{
		const Source size = compute(op_max, {from, compute(op_neg, {from})});
		const Source low = compute(op_add, {size, compute(op_neg, {compute(op_frc, {size})})});
		return compute(op_cmp, {from, low, compute(op_neg, {low})});
	}

	Source truth(const Source &from)
	{
		// 0 - (x * x) >= 0 only for zero.
		const Source square = compute(op_neg, {compute(op_mul, {from, from})});
		return compute(op_cmp, {square, number(0), number(1)});
	}

	Source inverted(const Source &from) { return compute(op_add, {number(1), compute(op_neg, {from})}); }

	virtual Source binary(const std::string &operation, const Source &a, const Source &b, uint32_t line)
	{
		if (operation == "+")
			return compute(op_add, {a, b});
		if (operation == "-")
			return compute(op_add, {a, compute(op_neg, {b})});
		if (operation == "*")
			return compute(op_mul, {a, b});
		if (operation == "/")
			return compute(op_mul, {a, compute(op_rcp, {b})});
		if (operation == "%") {
			const Source count = whole(compute(op_mul, {a, compute(op_rcp, {b})}));
			return compute(op_add, {a, compute(op_neg, {compute(op_mul, {count, b})})});
		}
		if (operation == "<")
			return compute(op_lt, {a, b});
		if (operation == ">")
			return compute(op_lt, {b, a});
		if (operation == ">=")
			return compute(op_ge, {a, b});
		if (operation == "<=")
			return compute(op_ge, {b, a});
		if (operation == "==" || operation == "!=") {
			const Source same = compute(op_mul, {compute(op_ge, {a, b}), compute(op_ge, {b, a})});
			return operation == "==" ? same : inverted(same);
		}
		if (operation == "&&")
			return compute(op_mul, {truth(a), truth(b)});
		if (operation == "||")
			return compute(op_max, {truth(a), truth(b)});
		fail(line, "operator '" + operation + "' has no place in an expression that the effect computes");
	}

	virtual Source unary(const std::string &operation, const Source &a, uint32_t line)
	{
		if (operation == "+")
			return a;
		if (operation == "-")
			return compute(op_neg, {a});
		if (operation == "!")
			return inverted(truth(a));
		fail(line, "operator '" + operation + "' has no place in an expression that the effect computes");
	}

	virtual Source chosen(const Source &condition, const Source &yes, const Source &no)
	{
		return compute(op_cmp, {compute(op_neg, {truth(condition)}), no, yes});
	}

	// The one of several numbers that a computed place says, and the last one when it is past them.
	virtual Source picked(const Source &at, const std::vector<Source> &from)
	{
		const Source place = whole(at);
		Source value = from[0];
		for (size_t i = 1; i < from.size(); ++i)
			value = compute(op_cmp, {compute(op_add, {place, number(-double(i))}), from[i], value});
		return value;
	}

	template <typename Function> Value each(std::vector<Value> values, uint32_t line, Function function)
	{
		size_t width = 1;
		uint32_t rows = 1;
		for (const auto &value : values)
			if (value.size() > width) {
				width = value.size();
				rows = value.rows;
			}
		for (auto &value : values) {
			if (value.size() == 1)
				value.assign(width, value[0]);
			if (value.size() != width)
				fail(line, "the values are of different sizes");
		}
		Value result;
		result.rows = rows;
		for (size_t i = 0; i < width; ++i) {
			std::vector<Source> parts;
			for (const auto &value : values)
				parts.push_back(value[i]);
			result.push_back(function(parts));
		}
		return result;
	}

	Source total(const Value &values)
	{
		Source sum = values[0];
		for (size_t i = 1; i < values.size(); ++i)
			sum = compute(op_add, {sum, values[i]});
		return sum;
	}

	virtual Value call(const Expr &expr)
	{
		std::vector<Value> values;
		for (const auto &item : expr.operands)
			values.push_back(generate(*item));
		static const struct {
			const char *name;
			size_t inputs;
			Operation operation;
		} direct[] = {{"min", 2, op_min}, {"max", 2, op_max}, {"sin", 1, op_sin}, {"cos", 1, op_cos}, {"asin", 1, op_asin}, {"acos", 1, op_acos},
			{"atan", 1, op_atan}, {"atan2", 2, op_atan2}, {"frac", 1, op_frc}, {"exp2", 1, op_exp}, {"log2", 1, op_log}, {"rsqrt", 1, op_rsq}};
		for (const auto &item : direct)
			if (expr.text == item.name && values.size() == item.inputs)
				return each(values, expr.line, [&](const std::vector<Source> &in) { return compute(item.operation, in); });
		const auto over = [&](size_t inputs, auto function) { return values.size() == inputs ? each(values, expr.line, function) : Value(); };
		using In = const std::vector<Source> &;
		Value result;
		if (expr.text == "abs")
			result = over(1, [&](In in) { return compute(op_max, {in[0], compute(op_neg, {in[0]})}); });
		else if (expr.text == "sqrt")
			result = over(1, [&](In in) { return compute(op_rcp, {compute(op_rsq, {in[0]})}); });
		else if (expr.text == "pow")
			result = over(2, [&](In in) { return compute(op_exp, {compute(op_mul, {in[1], compute(op_log, {in[0]})})}); });
		else if (expr.text == "exp")
			result = over(1, [&](In in) { return compute(op_exp, {compute(op_mul, {in[0], number(1.4426950408889634)})}); });
		else if (expr.text == "log")
			result = over(1, [&](In in) { return compute(op_mul, {compute(op_log, {in[0]}), number(0.6931471805599453)}); });
		else if (expr.text == "floor")
			result = over(1, [&](In in) { return compute(op_add, {in[0], compute(op_neg, {compute(op_frc, {in[0]})})}); });
		else if (expr.text == "ceil")
			result = over(1, [&](In in) { return compute(op_add, {in[0], compute(op_frc, {compute(op_neg, {in[0]})})}); });
		else if (expr.text == "saturate")
			result = over(1, [&](In in) { return compute(op_min, {compute(op_max, {in[0], number(0)}), number(1)}); });
		else if (expr.text == "clamp")
			result = over(3, [&](In in) { return compute(op_min, {compute(op_max, {in[0], in[1]}), in[2]}); });
		else if (expr.text == "lerp")
			result = over(3, [&](In in) {
				return compute(op_add, {in[0], compute(op_mul, {in[2], compute(op_add, {in[1], compute(op_neg, {in[0]})})})});
			});
		else if (expr.text == "step")
			result = over(2, [&](In in) { return compute(op_ge, {in[1], in[0]}); });
		else if (expr.text == "radians" || expr.text == "degrees")
			result = over(1, [&](In in) { return compute(op_mul, {in[0], number(expr.text == "radians" ? 0.017453292519943295 : 57.29577951308232)}); });
		else if (expr.text == "dot" || expr.text == "length") {
			if (expr.text == "length" && values.size() == 1)
				values.push_back(values[0]);
			result = over(2, [&](In in) { return compute(op_mul, in); });
			if (!result.empty()) {
				const Source sum = total(result);
				result = {expr.text == "dot" ? sum : compute(op_rcp, {compute(op_rsq, {sum})})};
			}
		}
		if (result.empty())
			fail(expr.line, "'" + expr.text + "' has no place in an expression that the effect computes");
		return result;
	}

	virtual Source made(const Source &part, Scalar kind)
	{
		return kind == Scalar::boolean ? truth(part) : kind == Scalar::integer || kind == Scalar::unsigned_integer ? whole(part) : part;
	}

	Value converted(Value value, const Type &type, uint32_t line)
	{
		const uint32_t width = type.components();
		if (!type.numeric() || (value.size() != 1 && value.size() < width))
			fail(line, "a value of this type is not computed by an effect");
		value.resize(width, value[0]);
		value.rows = type.rows;
		for (auto &part : value)
			part = made(part, type.scalar);
		return value;
	}

	Value generate(const Expr &expr)
	{
		if (++depth > deepest)
			fail(expr.line, "the expression is too deep");
		Value value = one_kind(expr);
		--depth;
		return value;
	}

	Value one_kind(const Expr &expr)
	{
		if (const auto own = place(expr))
			return read(*own, expr.line);
		switch (expr.kind) {
		case Expr::Kind::literal: return {made(number(expr.number), kind_of(expr.literal_type))};
		case Expr::Kind::name: {
			if (const Variable *variable = constant_global(program, expr.text); variable && variable->initializer)
				return converted(generate(*variable->initializer), variable->type, expr.line);
			std::string text = expr.text;
			for (auto &c : text)
				c = char(std::tolower(uint8_t(c)));
			if (text == "true" || text == "false")
				return {made(number(text == "true"), kind_of(Type::make_scalar(Scalar::boolean)))};
			fail(expr.line, "unknown name '" + expr.text + "'");
		}
		case Expr::Kind::member: {
			const Value from = generate(*expr.operands[0]);
			Value value;
			for (const char c : expr.text) {
				static const std::string names = "xyzwrgba";
				const size_t at = names.find(c);
				if (at == std::string::npos || at % 4 >= from.size() || value.size() == 4)
					fail(expr.line, "invalid swizzle '" + expr.text + "'");
				value.push_back(from[at % 4]);
			}
			return value;
		}
		case Expr::Kind::unary:
			return each({generate(*expr.operands[0])}, expr.line, [&](const std::vector<Source> &in) { return unary(expr.text, in[0], expr.line); });
		case Expr::Kind::binary:
			return each({generate(*expr.operands[0]), generate(*expr.operands[1])}, expr.line,
				[&](const std::vector<Source> &in) { return binary(expr.text, in[0], in[1], expr.line); });
		case Expr::Kind::ternary:
			return each({generate(*expr.operands[0]), generate(*expr.operands[1]), generate(*expr.operands[2])}, expr.line,
				[&](const std::vector<Source> &in) { return chosen(in[0], in[1], in[2]); });
		case Expr::Kind::cast: return converted(generate(*expr.operands[0]), expr.cast_type, expr.line);
		case Expr::Kind::construct:
		case Expr::Kind::initializer_list: {
			Value value;
			for (const auto &item : expr.operands) {
				const Value part = generate(*item);
				value.insert(value.end(), part.begin(), part.end());
			}
			if (value.empty() || value.size() > 16)
				break;
			return expr.kind == Expr::Kind::construct ? converted(value, expr.cast_type, expr.line) : value;
		}
		case Expr::Kind::call: return call(expr);
		case Expr::Kind::index: {
			// A component of a vector, or a row of a matrix.
			const Value from = generate(*expr.operands[0]);
			const Expr &at = *expr.operands[1];
			const size_t width = from.rows > 1 ? from.size() / from.rows : 1, count = from.size() / width;
			Value value;
			if (at.kind == Expr::Kind::literal) {
				if (at.number < 0 || at.number >= double(count))
					fail(expr.line, "the index is outside the value");
				const auto first = from.begin() + ptrdiff_t(size_t(at.number) * width);
				value.assign(first, first + ptrdiff_t(width));
				return value;
			}
			const Source place = one(at);
			for (size_t part = 0; part < width; ++part) {
				std::vector<Source> choices;
				for (size_t i = 0; i < count; ++i)
					choices.push_back(from[i * width + part]);
				value.push_back(picked(place, choices));
			}
			return value;
		}
		default: break;
		}
		fail(expr.line, "the effect cannot compute this expression");
	}

	// The table of the parameters the program reads, as a shader's names its constants.
	std::vector<uint32_t> constant_table(uint32_t version, const char *target) const
	{
		std::vector<uint8_t> data(28 + 20 * used.size());
		const auto put = [&](size_t at, uint32_t value, size_t bytes) { std::memcpy(data.data() + at, &value, bytes); };
		const auto text = [&](const std::string &value) {
			const uint32_t at = uint32_t(data.size());
			data.insert(data.end(), value.begin(), value.end());
			data.resize((data.size() + 4) / 4 * 4);
			return at;
		};
		for (size_t i = 0; i < used.size(); ++i) {
			const Type &type = used[i].variable->type;
			const size_t at = 28 + 20 * i;
			put(at, text(used[i].variable->name), 4);
			put(at + 4, 2, 2);
			put(at + 6, used[i].first, 2);
			put(at + 8, used[i].count, 2);
			uint32_t elements = 1;
			for (const auto size : type.array)
				elements *= size;
			const uint32_t info = uint32_t(data.size());
			data.resize(info + 16);
			put(info, type.shape == Type::Shape::scalar ? 0 : type.shape == Type::Shape::vector ? 1 : by_columns(type) ? 3 : 2, 2);
			put(info + 2, type.scalar == Scalar::boolean ? 1 : type.scalar == Scalar::integer || type.scalar == Scalar::unsigned_integer ? 2 : 3, 2);
			put(info + 4, type.rows, 2);
			put(info + 6, type.columns, 2);
			put(info + 8, elements, 2);
			put(at + 12, info, 4);
		}
		put(0, 28, 4);
		put(4, text("Raven HLSL compiler"), 4);
		put(8, version, 4);
		put(12, uint32_t(used.size()), 4);
		put(16, 28, 4);
		put(24, text(target), 4);
		std::vector<uint32_t> words(data.size() / 4);
		std::memcpy(words.data(), data.data(), data.size());
		return words;
	}
};

// The programs of Direct3D 10 effects: numbers keep being whole, true or neither, and the parts of the program are chunks of a container.
class TypedExpression : public Expression {
public:
	TypedExpression(const Program &program, const FindParameter &parameter, bool pack_rows) : Expression(program, parameter), pack_rows(pack_rows) {}

	std::vector<uint8_t> build_container(const Expr &expr, uint32_t width)
	{
		Value value = generate(expr);
		if (value.size() == 1)
			value.assign(width, value[0]);
		if (value.size() != width)
			fail(expr.line, "the state takes " + std::to_string(width) + " values");
		for (uint32_t i = 0; i < width; ++i)
			give(value[i], {output, i});
		std::vector<uint32_t> numbers{uint32_t((literal_words.size() + 3) / 4 * 4)};
		literal_words.resize(numbers[0]);
		numbers.insert(numbers.end(), literal_words.begin(), literal_words.end());
		instructions = tidy_expression(code);
		code.insert(code.begin(), instructions);
		// How a program ends.
		code.insert(code.end(), {0xf0f0f0f0, 0x0f0f0f0f, 0x0000ffff});
		const std::vector<Chunk> chunks{chunk("CTAB", constant_table(0x46580400, "tx")), chunk("CLI4", numbers), chunk("FXLC", code)};
		return container(chunks);
	}

private:
	std::vector<uint32_t> literal_words;
	bool pack_rows;

	static Chunk chunk(const char *tag, const std::vector<uint32_t> &words)
	{
		Chunk result;
		std::memcpy(result.tag.data(), tag, 4);
		result.data.resize(words.size() * 4);
		std::memcpy(result.data.data(), words.data(), result.data.size());
		return result;
	}

	// What a program gives is known by the operation that makes it, so a whole number comes from one that makes whole numbers.
	void give(const Source &from, const Source &to)
	{
		if (from.kind == Scalar::integer)
			emit(op_iadd, {from, literal_of(0, Scalar::integer)}, to);
		else if (from.kind == Scalar::unsigned_integer)
			emit(op_udiv, {from, literal_of(1, Scalar::unsigned_integer)}, to);
		else
			emit(op_mov, {made(from, Scalar::floating)}, to);
	}

	bool by_columns(const Type &type) const override { return type.shape == Type::Shape::matrix && !type.row_major && !pack_rows; }

	Scalar kind_of(const Type &type) const override
	{
		return type.scalar == Scalar::boolean || type.scalar == Scalar::integer || type.scalar == Scalar::unsigned_integer ? type.scalar : Scalar::floating;
	}

	// ---- numbers ----

	Source literal_of(double value, Scalar kind)
	{
		const uint32_t bits = kind == Scalar::floating ? std::bit_cast<uint32_t>(float(value)) : uint32_t(int64_t(value));
		uint32_t at = 0;
		while (at < literal_words.size() && literal_words[at] != bits)
			++at;
		if (at == literal_words.size())
			literal_words.push_back(bits);
		return {literal, at, none, 0, kind, value};
	}

	Source number(double value) override { return literal_of(value, Scalar::floating); }

	Source typed(Operation operation, const std::vector<Source> &inputs, Scalar kind)
	{
		Source result = compute(operation, inputs);
		result.kind = kind;
		return result;
	}

	Source made(const Source &part, Scalar wanted) override
	{
		const Scalar kind = kind_of(Type::make_scalar(wanted));
		if (part.kind == kind)
			return part;
		if (part.table == literal)
			return literal_of(kind == Scalar::boolean ? part.value != 0 : kind == Scalar::floating ? part.value : std::trunc(part.value), kind);
		const bool from_float = part.kind == Scalar::floating, from_bool = part.kind == Scalar::boolean;
		if (kind == Scalar::floating)
			return typed(from_bool ? op_btof : part.kind == Scalar::integer ? op_itof : op_utof, {part}, kind);
		if (kind == Scalar::boolean)
			return typed(from_float ? op_ftob : op_itob, {part}, kind);
		if (from_float || from_bool)
			return typed(from_bool ? op_btoi : kind == Scalar::integer ? op_ftoi : op_ftou, {part}, kind);
		Source same = part;
		same.kind = kind;
		return same;
	}

	static Scalar common(const std::vector<Source> &values)
	{
		const auto any = [&](Scalar kind) { return std::any_of(values.begin(), values.end(), [&](const Source &value) { return value.kind == kind; }); };
		return any(Scalar::floating) ? Scalar::floating : any(Scalar::unsigned_integer) ? Scalar::unsigned_integer : Scalar::integer;
	}

	std::vector<Source> all_made(std::vector<Source> values, Scalar kind)
	{
		for (auto &value : values)
			value = made(value, kind);
		return values;
	}

	// An operation on numbers of one kind: the kind they have in common chooses it.
	Source alike(const std::vector<Source> &values, Operation floating, Operation integer, Operation natural)
	{
		const Scalar kind = common(values);
		return typed(kind == Scalar::floating ? floating : kind == Scalar::integer ? integer : natural, all_made(values, kind), kind);
	}

	Source on_floats(Operation operation, const std::vector<Source> &values) { return typed(operation, all_made(values, Scalar::floating), Scalar::floating); }
	Source add(const Source &a, const Source &b) { return alike({a, b}, op_add, op_iadd, op_iadd); }
	Source multiply(const Source &a, const Source &b) { return alike({a, b}, op_mul, op_imul, op_imul); }
	Source least(const Source &a, const Source &b) { return alike({a, b}, op_min, op_imin, op_umin); }
	Source most(const Source &a, const Source &b) { return alike({a, b}, op_max, op_imax, op_umax); }
	Source negated(const Source &a) { return alike({a}, op_neg, op_ineg, op_ineg); }
	Source size_of(const Source &a) { return common({a}) == Scalar::unsigned_integer ? a : most(a, negated(a)); }
	Source test(Source result)
	{
		result.kind = Scalar::boolean;
		return result;
	}
	Source below(const Source &a, const Source &b) { return test(alike({a, b}, op_flt, op_ilt, op_ult)); }
	Source not_below(const Source &a, const Source &b) { return test(alike({a, b}, op_fge, op_ige, op_uge)); }

	// Only naturals are divided whole: the signs are put back afterwards.
	Source divided(const Source &a, const Source &b, bool rest)
	{
		const Scalar kind = common({a, b});
		if (kind == Scalar::floating) {
			const Source quotient = on_floats(op_div, {a, b});
			return rest ? add(a, negated(multiply(b, on_floats(op_trunc, {quotient})))) : quotient;
		}
		const auto parts = all_made({a, b}, kind);
		if (kind == Scalar::unsigned_integer)
			return typed(rest ? op_urem : op_udiv, parts, kind);
		const Source size = typed(rest ? op_urem : op_udiv, {size_of(parts[0]), size_of(parts[1])}, kind);
		const Source sign = rest ? parts[0] : typed(op_xor, parts, kind);
		return chosen(below(sign, literal_of(0, kind)), negated(size), size);
	}

	Source chosen(const Source &condition, const Source &yes, const Source &no) override
	{
		const Scalar kind = yes.kind == Scalar::boolean && no.kind == Scalar::boolean ? Scalar::boolean : common({yes, no});
		return typed(op_movc, {made(condition, Scalar::boolean), made(yes, kind), made(no, kind)}, kind);
	}

	// A parameter that is true may be any number but zero.
	Source one_or_zero(const Source &from)
	{
		const Source value = made(from, Scalar::boolean);
		return value.table == constant ? typed(op_itob, {value}, Scalar::boolean) : value;
	}

	Source unary(const std::string &operation, const Source &a, uint32_t line) override
	{
		if (operation == "+")
			return a;
		if (operation == "-")
			return negated(a);
		if (operation == "!")
			return typed(op_ieq, {one_or_zero(a), literal_of(0, Scalar::boolean)}, Scalar::boolean);
		if (operation == "~" && a.kind != Scalar::floating) {
			const Scalar kind = common({a});
			return typed(op_not, {made(a, kind)}, kind);
		}
		fail(line, "operator '" + operation + "' has no place in an expression that the effect computes");
	}

	Source binary(const std::string &operation, const Source &a, const Source &b, uint32_t line) override
	{
		if (operation == "+")
			return add(a, b);
		if (operation == "-")
			return add(a, negated(made(b, common({a, b}))));
		if (operation == "*")
			return multiply(a, b);
		if (operation == "/" || operation == "%")
			return divided(a, b, operation == "%");
		if (operation == "<")
			return below(a, b);
		if (operation == ">")
			return below(b, a);
		if (operation == ">=")
			return not_below(a, b);
		if (operation == "<=")
			return not_below(b, a);
		if (operation == "==")
			return test(alike({a, b}, op_feq, op_ieq, op_ieq));
		if (operation == "!=")
			return test(alike({a, b}, op_fne, op_ine, op_ine));
		if (operation == "&&" || operation == "||")
			return typed(operation == "&&" ? op_and : op_or, {one_or_zero(a), one_or_zero(b)}, Scalar::boolean);
		const Scalar kind = common({a, b}), shifted = common({a});
		if (kind != Scalar::floating) {
			if (operation == "&" || operation == "|" || operation == "^")
				return typed(operation == "&" ? op_and : operation == "|" ? op_or : op_xor, all_made({a, b}, kind), kind);
			if (operation == "<<" || operation == ">>")
				return typed(operation == "<<" ? op_shl : shifted == Scalar::integer ? op_ishr : op_ushr, all_made({a, b}, shifted), shifted);
		}
		fail(line, "operator '" + operation + "' has no place in an expression that the effect computes");
	}

	// ---- places ----

	Source register_index(const Expr &at, uint32_t step) override
	{
		const Source moved = made(one(at), Scalar::integer);
		return step > 1 ? multiply(moved, literal_of(step, Scalar::integer)) : moved;
	}

	Source register_sum(const Source &a, const Source &b) override { return add(a, b); }

	Source picked(const Source &at, const std::vector<Source> &from) override
	{
		const Source place = made(at, Scalar::integer);
		Source value = from[0];
		for (size_t i = 1; i < from.size(); ++i)
			value = chosen(not_below(place, literal_of(double(i), Scalar::integer)), from[i], value);
		return value;
	}

	// ---- functions ----

	Source dot(const std::vector<Source> &a, const std::vector<Source> &b)
	{
		Source sum = multiply(a[0], b[0]);
		for (size_t i = 1; i < a.size(); ++i)
			sum = add(sum, multiply(a[i], b[i]));
		return sum;
	}

	// A vector on the left is a row, and one on the right a column.
	Value product(const Value &a, const Value &b, uint32_t line)
	{
		if (a.size() == 1 || b.size() == 1)
			return each({a, b}, line, [&](const std::vector<Source> &in) { return multiply(in[0], in[1]); });
		const size_t inner = a.size() / a.rows, rows = b.rows == 1 && a.rows > 1 ? b.size() : b.rows == 1 ? inner : b.rows, columns = b.size() / rows;
		if (inner != rows)
			fail(line, "mul takes matrices whose sizes agree");
		Value result;
		result.rows = a.rows > 1 && columns > 1 ? a.rows : 1;
		for (size_t row = 0; row < a.rows; ++row)
			for (size_t column = 0; column < columns; ++column) {
				std::vector<Source> left, right;
				for (size_t i = 0; i < inner; ++i) {
					left.push_back(a[row * inner + i]);
					right.push_back(b[i * columns + column]);
				}
				result.push_back(dot(left, right));
			}
		return result;
	}

	Value call(const Expr &expr) override
	{
		using In = const std::vector<Source> &;
		std::vector<Value> values;
		for (const auto &item : expr.operands)
			values.push_back(generate(*item));
		const std::string &name = expr.text;
		const auto over = [&](size_t inputs, auto function) { return values.size() == inputs ? each(values, expr.line, function) : Value(); };
		static const struct {
			const char *name;
			size_t inputs;
			Operation operation;
		} direct[] = {{"sin", 1, op_sin}, {"cos", 1, op_cos}, {"asin", 1, op_asin}, {"acos", 1, op_acos}, {"atan", 1, op_atan}, {"atan2", 2, op_atan2},
			{"frac", 1, op_frc}, {"exp2", 1, op_exp}, {"log2", 1, op_log}, {"rsqrt", 1, op_rsq}, {"sqrt", 1, op_sqrt}, {"rcp", 1, op_rcp}, {"round", 1, op_round},
			{"floor", 1, op_floor}, {"ceil", 1, op_ceil}, {"trunc", 1, op_trunc}};
		for (const auto &item : direct)
			if (name == item.name && values.size() == item.inputs)
				return over(item.inputs, [&](In in) { return on_floats(item.operation, in); });
		const Source zero = literal_of(0, Scalar::floating), unit = literal_of(1, Scalar::floating);
		Value result;
		if (name == "min")
			result = over(2, [&](In in) { return least(in[0], in[1]); });
		else if (name == "max")
			result = over(2, [&](In in) { return most(in[0], in[1]); });
		else if (name == "clamp")
			result = over(3, [&](In in) { return least(most(in[0], in[1]), in[2]); });
		else if (name == "saturate")
			result = over(1, [&](In in) { return least(most(in[0], zero), unit); });
		else if (name == "abs")
			result = over(1, [&](In in) { return size_of(in[0]); });
		else if (name == "sign")
			result = over(1, [&](In in) {
				const Source middle = literal_of(0, in[0].kind);
				return add(made(below(middle, in[0]), Scalar::integer), negated(made(below(in[0], middle), Scalar::integer)));
			});
		else if (name == "tan")
			result = over(1, [&](In in) { return on_floats(op_div, {on_floats(op_sin, in), on_floats(op_cos, in)}); });
		else if (name == "pow")
			result = over(2, [&](In in) { return on_floats(op_exp, {multiply(on_floats(op_log, {in[0]}), in[1])}); });
		else if (name == "exp")
			result = over(1, [&](In in) { return on_floats(op_exp, {multiply(in[0], number(1.4426950408889634))}); });
		else if (name == "log")
			result = over(1, [&](In in) { return multiply(on_floats(op_log, in), number(0.6931471805599453)); });
		else if (name == "fmod")
			result = over(2, [&](In in) { return divided(made(in[0], Scalar::floating), in[1], true); });
		else if (name == "lerp")
			result = over(3, [&](In in) { return add(in[0], multiply(made(in[2], Scalar::floating), add(in[1], negated(in[0])))); });
		else if (name == "step")
			result = over(2, [&](In in) { return made(not_below(in[1], in[0]), Scalar::floating); });
		else if (name == "radians" || name == "degrees")
			result = over(1, [&](In in) { return multiply(in[0], number(name == "radians" ? 0.017453292519943295 : 57.29577951308232)); });
		else if (name == "mad")
			result = over(3, [&](In in) { return add(multiply(in[0], in[1]), in[2]); });
		else if ((name == "any" || name == "all") && values.size() == 1) {
			Source both = one_or_zero(values[0][0]);
			for (size_t i = 1; i < values[0].size(); ++i)
				both = typed(name == "any" ? op_or : op_and, {both, one_or_zero(values[0][i])}, Scalar::boolean);
			result = {both};
		} else if (name == "dot" && values.size() == 2 && values[0].size() == values[1].size())
			result = {dot(values[0], values[1])};
		else if ((name == "length" || name == "normalize") && values.size() == 1) {
			const Source square = made(dot(values[0], values[0]), Scalar::floating);
			if (name == "length")
				return {on_floats(op_sqrt, {square})};
			const Source scale = on_floats(op_rsq, {square});
			result = over(1, [&](In in) { return multiply(in[0], scale); });
		} else if (name == "distance" && values.size() == 2) {
			const Value apart = over(2, [&](In in) { return add(in[0], negated(in[1])); });
			result = {on_floats(op_sqrt, {dot(apart, apart)})};
		} else if (name == "mul" && values.size() == 2)
			result = product(values[0], values[1], expr.line);
		else if (name == "transpose" && values.size() == 1) {
			const Value &from = values[0];
			result.rows = uint32_t(from.size() / from.rows);
			for (size_t column = 0; column < result.rows; ++column)
				for (size_t row = 0; row < from.rows; ++row)
					result.push_back(from[row * result.rows + column]);
		}
		if (result.empty())
			fail(expr.line, "'" + name + "' has no place in an expression that the effect computes");
		return result;
	}
};

}

bool reads_parameters(const Expr &expr, const FindParameter &parameter)
{
	if (expr.kind == Expr::Kind::name && parameter(expr.text))
		return true;
	return std::any_of(expr.operands.begin(), expr.operands.end(), [&](const ExprPtr &item) { return item && reads_parameters(*item, parameter); });
}

std::vector<uint8_t> expression_program(const Program &program, const Expr &expr, const FindParameter &parameter, uint32_t &width)
{
	return Expression(program, parameter).build(expr, width);
}

std::vector<uint8_t> typed_expression_program(const Program &program, const Expr &expr, const FindParameter &parameter, uint32_t width, bool pack_rows)
{
	return TypedExpression(program, parameter, pack_rows).build_container(expr, width);
}

}
