/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The functions whose names and lines symbol_files_client.c asks for. They keep to plain types, as the toolchain fails on describing those of
 * the system's headers. */

int check_stack(void);
extern volatile int kept;
volatile int kept;

int described(int count)
{
	int sum = 0;
	for (int index = 0; index < count; ++index) {
		sum += index * kept;
		kept = sum;
	}
	if (sum > 100)
		kept = 1;
	return sum;
}

static __declspec(noinline) int innermost(void)
{
	const int line = check_stack();
	kept = line;
	return line;
}

int outer(void)
{
	const int line = innermost();
	kept = line + described(3);
	return line;
}
