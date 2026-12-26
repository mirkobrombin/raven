#pragma once

#include "hlsl_ast.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace raven::shader {

// The parameter of an effect with a name, or nothing.
using FindParameter = std::function<const Variable *(const std::string &)>;

// Whether an expression reads a parameter, so that its value is only known when the effect runs.
bool reads_parameters(const Expr &expr, const FindParameter &parameter);

// The program an effect's runtime computes the value of an expression with: its constants by name, its literals and its instructions,
// behind an FX version token. `width` becomes the count of numbers it gives. A GenerateError when it holds what such a program cannot do.
std::vector<uint8_t> expression_program(const Program &program, const Expr &expr, const FindParameter &parameter, uint32_t &width);

// The same for a Direct3D 10 effect, whose programs also compute with whole numbers: `width` numbers, all of them the one the expression gives
// when it gives one. Matrices are read by columns unless they say otherwise or `pack_rows` does.
std::vector<uint8_t> typed_expression_program(const Program &program, const Expr &expr, const FindParameter &parameter, uint32_t width, bool pack_rows);

}
