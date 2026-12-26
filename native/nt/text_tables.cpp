// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "text_tables.h"

#include <algorithm>
#include <array>
#include <memory>
#include <span>

namespace raven {

namespace {

struct CaseRun {
	char16_t first, last;
	uint16_t step, change;
};

struct FitRun {
	char16_t first;
	uint16_t count, bytes, step;
};

struct FitPage {
	uint32_t code_page, first, count;
};

#include "text_tables.inc"

using UnitTable = std::array<uint16_t, 0x10000>;

std::unique_ptr<const UnitTable> case_table(std::span<const CaseRun> runs)
{
	auto table = std::make_unique<UnitTable>();
	for (uint32_t unit = 0; unit < table->size(); ++unit)
		(*table)[unit] = uint16_t(unit);
	for (const auto &run : runs)
		for (uint32_t unit = run.first; unit <= run.last; unit += run.step)
			(*table)[unit] = uint16_t(unit + run.change);
	return table;
}

std::unique_ptr<const UnitTable> class_table(std::span<const std::array<uint16_t, 2>> runs)
{
	auto table = std::make_unique<UnitTable>();
	for (size_t at = 0; at < runs.size(); ++at) {
		const uint32_t end = at + 1 < runs.size() ? runs[at + 1][0] : uint32_t(table->size());
		for (uint32_t unit = runs[at][0]; unit < end; ++unit)
			(*table)[unit] = runs[at][1];
	}
	return table;
}

char16_t cased(const UnitTable &table, std::span<const std::array<char16_t, 2>> more, char16_t unit, bool linguistic)
{
	if (linguistic)
		for (const auto &pair : more)
			if (pair[0] == unit)
				return pair[1];
	return char16_t(table[unit]);
}

}

char16_t windows_upper(char16_t unit, bool linguistic)
{
	static const auto table = case_table(upper_runs);
	return cased(*table, linguistic_upper, unit, linguistic);
}

char16_t windows_lower(char16_t unit, bool linguistic)
{
	static const auto table = case_table(lower_runs);
	return cased(*table, linguistic_lower, unit, linguistic);
}

uint16_t windows_class(uint32_t kind, char16_t unit)
{
	static const std::array tables{class_table(class_1_runs), class_table(class_2_runs), class_table(class_4_runs)};
	return (*tables[kind == 4 ? 2 : kind - 1])[unit];
}

int windows_best_fit(uint32_t code_page, char16_t unit)
{
	for (const auto &page : fit_pages)
		if (page.code_page == code_page) {
			const std::span<const FitRun> runs(fit_runs + page.first, page.count);
			const auto next = std::upper_bound(runs.begin(), runs.end(), unit, [](char16_t value, const FitRun &run) { return value < run.first; });
			if (next == runs.begin() || unit - next[-1].first >= next[-1].count)
				return -1;
			return next[-1].bytes + (unit - next[-1].first) * next[-1].step;
		}
	return -1;
}

}
