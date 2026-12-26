// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Each byte with its bits in the opposite order.
#define REVERSED(byte) static_cast<unsigned char>(((byte) & 1) << 7 | ((byte) & 2) << 5 | ((byte) & 4) << 3 | ((byte) & 8) << 1 | \
	((byte) & 16) >> 1 | ((byte) & 32) >> 3 | ((byte) & 64) >> 5 | ((byte) & 128) >> 7)
#define FOUR(byte) REVERSED(byte), REVERSED((byte) + 1), REVERSED((byte) + 2), REVERSED((byte) + 3)
#define SIXTEEN(byte) FOUR(byte), FOUR((byte) + 4), FOUR((byte) + 8), FOUR((byte) + 12)
#define SIXTY_FOUR(byte) SIXTEEN(byte), SIXTEEN((byte) + 16), SIXTEEN((byte) + 32), SIXTEEN((byte) + 48)
	SIXTY_FOUR(0), SIXTY_FOUR(64), SIXTY_FOUR(128), SIXTY_FOUR(192)
