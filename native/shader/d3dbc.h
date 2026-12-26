#pragma once

#include "hlsl_lexer.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace raven::shader::d3dbc {

struct Opcode {
	const char *name;
	// Destination and source parameters; definitions and declarations are read on their own.
	uint8_t dests, sources;
};

// The instructions by their number, D3DSHADER_INSTRUCTION_OPCODE_TYPE, and the names of the uses a register is declared for, D3DDECLUSAGE.
const std::map<uint32_t, Opcode> &opcodes();
const std::vector<std::string> &usages();

// Whether the tokens start like a shader model 1 to 3 program: a vs_ or ps_ version token.
bool is_program(const std::vector<uint32_t> &tokens);

// The program as assembly text, one instruction a line, with the constant table its comments carry listed first.
std::string disassemble(const std::vector<uint32_t> &tokens);

struct Assembled {
	std::vector<uint32_t> tokens;
	// What stopped it, and the line that did; empty when the program is whole.
	std::string error;
	uint32_t line = 0;
};

// The program that preprocessed assembly text describes.
Assembled assemble(const std::vector<Token> &tokens);

}
