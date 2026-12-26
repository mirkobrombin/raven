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
	PICK(0x5e0024b1, 0x7b008963), 0xb0304049, 0xd3db4275, 0x306ebeea, 0, 0x59c14170, 0, 0xe5b4b94b, 0, 0, 0, 0x868cfdf1,
	0xb848414c, 0xc562c6db, 0x5e2d95ae, 0x98a1fca7, 0x4fc08ed1, PICK(0xb27f0ffb, 0xf6205ce4), PICK(0x5c44ad32, 0xb9bbcd7d), 0x4b2badab, PICK(0x81e20c2c, 0xde2db547), PICK(0x81e20c2c, 0xde2db547), 0x901eb17d, PICK(0x44519be7, 0x7b3ff110),
	PICK(0x51859228, 0xc13dadff), 0xdefbc179, 0x22027cfd, 0xf502ddd9, 0x857da53d, 0x3d0e2f8d, 0x535c7d61, 0x8a62b380, 0x22027cfd, 0x52b84fbf, 0x061b9362, 0x2aafa9d3,
	0x37da9aad, 0xc0b8bcc8,
};
