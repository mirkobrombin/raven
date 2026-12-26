/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The sums of the lines that Windows' own library answers; PICK holds those of 64-bit and of 32-bit programs where they differ. */
#ifdef _WIN64
#define PICK(wide, narrow) wide
#else
#define PICK(wide, narrow) narrow
#endif
static const UINT answers[] = {
	PICK(0x05945711, 0x1d7b3645), 0x94effa09, 0x63528e33, PICK(0x8234466c, 0xb9aaef6d), PICK(0xa9c66089, 0x390c49a3), PICK(0x6cc00fd5, 0x35178a83),
	PICK(0x76b0d07c, 0xe8cde40e), PICK(0x4b233e03, 0x286bfafb), PICK(0x0dece145, 0x0ffec333), PICK(0x1f676631, 0x0ace2dc2),
	PICK(0x8f1f491d, 0x216dc586), 0x07a7e943, PICK(0x35d4bedd, 0xdd33d2fd), 0x6943ea8f, 0xb31711f5, 0x7e607ecd, PICK(0xca6a168d, 0x14292247),
	0xe393e36b, PICK(0xb4ee2ad0, 0xcf17b6a8), 0xd08cc1d7, PICK(0x15a1afe3, 0xd81dd959), 0x7ccb7d8c,
};
