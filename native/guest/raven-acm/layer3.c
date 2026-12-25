/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The decoder of MPEG audio's third layer, as ISO 11172-3 and 13818-3 describe it. */
#include "layer3.h"

/* The window of the last filter up to its middle, in steps of 1/65536; the rest is its mirror image. */
static const int window[257] = {
	0, -1, -1, -1, -1, -1, -1, -2, -2, -2, -2, -3, -3, -4, -4, -5, -5, -6, -7, -7, -8, -9, -10, -11, -13, -14, -16, -17, -19, -21, -24, -26, -29, -31, -35, -38, -41, -45, -49, -53, -58, -63, -68, -73, -79, -85, -91, -97, -104,
	-111, -117, -125, -132, -139, -147, -154, -161, -169, -176, -183, -190, -196, -202, -208, -213, -218, -222, -225, -227, -228, -228, -227, -224, -221, -215, -208, -200, -189, -177, -163, -146, -127, -106, -83, -57, -29, 2, 36,
	72, 111, 153, 197, 244, 294, 347, 401, 459, 519, 581, 645, 711, 779, 848, 919, 991, 1064, 1137, 1210, 1283, 1356, 1428, 1498, 1567, 1634, 1698, 1759, 1817, 1870, 1919, 1962, 2001, 2032, 2057, 2075, 2085, 2087, 2080, 2063,
	2037, 2000, 1952, 1893, 1822, 1739, 1644, 1535, 1414, 1280, 1131, 970, 794, 605, 402, 185, -45, -288, -545, -814, -1095, -1388, -1692, -2006, -2330, -2663, -3004, -3351, -3705, -4063, -4425, -4788, -5153, -5517, -5879, -6237,
	-6589, -6935, -7271, -7597, -7910, -8209, -8491, -8755, -8998, -9219, -9416, -9585, -9727, -9838, -9916, -9959, -9966, -9935, -9863, -9750, -9592, -9389, -9139, -8840, -8492, -8092, -7640, -7134, -6574, -5959, -5288, -4561,
	-3776, -2935, -2037, -1082, -70, 998, 2122, 3300, 4533, 5818, 7154, 8540, 9975, 11455, 12980, 14548, 16155, 17799, 19478, 21189, 22929, 24694, 26482, 28289, 30112, 31947, 33791, 35640, 37489, 39336, 41176, 43006, 44821, 46617,
	48390, 50137, 51853, 53534, 55178, 56778, 58333, 59838, 61289, 62684, 64019, 65290, 66494, 67629, 68692, 69679, 70590, 71420, 72169, 72835, 73415, 73908, 74313, 74630, 74856, 74992, 75038};

/* The codes of the pairs of values, those of each book in the order of the codes read as fractions: the length above, then the two values. A code
 * follows from the lengths before it. The last book is the first one for values of four, a bit for each. */
static const WORD codes[1394] = {
	0x311, 0x301, 0x210, 0x100, 0x622, 0x602, 0x512, 0x521, 0x520, 0x311, 0x301, 0x310, 0x100, 0x622, 0x602, 0x512, 0x521, 0x520, 0x310, 0x211, 0x201, 0x200, 0x833, 0x823, 0x732, 0x631, 0x713, 0x703, 0x730, 0x722, 0x612, 0x621,
	0x602, 0x620, 0x311, 0x301, 0x310, 0x100, 0x733, 0x703, 0x623, 0x632, 0x630, 0x513, 0x531, 0x522, 0x502, 0x412, 0x421, 0x420, 0x301, 0x211, 0x310, 0x300, 0xa55, 0xa45, 0xa54, 0xa53, 0x935, 0x944, 0x925, 0x952, 0x815, 0x851,
	0x905, 0x934, 0x850, 0x943, 0x933, 0x824, 0x842, 0x714, 0x741, 0x740, 0x804, 0x823, 0x832, 0x803, 0x713, 0x731, 0x730, 0x722, 0x612, 0x521, 0x602, 0x620, 0x411, 0x301, 0x310, 0x100, 0xb55, 0xb54, 0xa45, 0x953, 0xa35, 0xa44,
	0x925, 0x952, 0x905, 0x815, 0x851, 0x934, 0x943, 0x950, 0x933, 0x824, 0x842, 0x814, 0x741, 0x804, 0x840, 0x823, 0x832, 0x813, 0x831, 0x803, 0x830, 0x622, 0x602, 0x620, 0x412, 0x421, 0x211, 0x301, 0x310, 0x200, 0x955, 0x945,
	0x835, 0x853, 0x954, 0x905, 0x844, 0x825, 0x852, 0x815, 0x751, 0x734, 0x743, 0x850, 0x804, 0x724, 0x742, 0x733, 0x740, 0x614, 0x641, 0x623, 0x632, 0x513, 0x531, 0x603, 0x630, 0x522, 0x502, 0x412, 0x421, 0x420, 0x311, 0x301,
	0x310, 0x300, 0xb77, 0xb67, 0xb76, 0xb57, 0xb75, 0xb66, 0xa47, 0xa74, 0xa56, 0xa65, 0xa37, 0xa73, 0xa46, 0xb55, 0xb54, 0xa63, 0x927, 0x972, 0xa64, 0xa07, 0x970, 0x962, 0xa45, 0xa35, 0x906, 0xa53, 0xa44, 0x817, 0x871, 0x936,
	0x926, 0xa25, 0xa52, 0x915, 0x951, 0xa34, 0xa43, 0x816, 0x861, 0x860, 0x905, 0x950, 0x924, 0x942, 0x933, 0x904, 0x814, 0x841, 0x840, 0x823, 0x832, 0x803, 0x713, 0x731, 0x730, 0x722, 0x612, 0x621, 0x602, 0x620, 0x411, 0x301,
	0x310, 0x100, 0xa77, 0xa67, 0xa76, 0xa75, 0xa66, 0xa47, 0xa74, 0xb57, 0xb55, 0xa56, 0xa65, 0x937, 0x973, 0x946, 0xa45, 0xa54, 0xa35, 0xa53, 0x827, 0x872, 0x964, 0x907, 0x771, 0x817, 0x870, 0x836, 0x863, 0x860, 0x944, 0x925,
	0x952, 0x905, 0x815, 0x762, 0x826, 0x806, 0x716, 0x761, 0x851, 0x834, 0x850, 0x943, 0x933, 0x824, 0x842, 0x814, 0x841, 0x804, 0x840, 0x723, 0x732, 0x613, 0x631, 0x703, 0x730, 0x622, 0x521, 0x412, 0x502, 0x520, 0x311, 0x301,
	0x310, 0x200, 0xa77, 0xa67, 0x976, 0x957, 0x975, 0x966, 0x947, 0x974, 0x965, 0x856, 0x837, 0x973, 0x955, 0x827, 0x872, 0x846, 0x864, 0x817, 0x871, 0x907, 0x970, 0x836, 0x863, 0x845, 0x854, 0x844, 0x906, 0x905, 0x726, 0x762,
	0x761, 0x816, 0x860, 0x835, 0x853, 0x825, 0x852, 0x715, 0x751, 0x734, 0x743, 0x850, 0x804, 0x724, 0x742, 0x714, 0x633, 0x641, 0x623, 0x632, 0x740, 0x703, 0x630, 0x513, 0x531, 0x522, 0x412, 0x421, 0x502, 0x520, 0x400, 0x311,
	0x301, 0x310, 0x13fe, 0x13fc, 0x12fd, 0x11ed, 0x10ff, 0x10ef, 0x10df, 0x10ee, 0x10cf, 0x10de, 0x10bf, 0x10fb, 0x10ce, 0x10dc, 0x11af, 0x11e9, 0xfec, 0xfdd, 0x10fa, 0x10cd, 0xfbe, 0xfeb, 0xf9f, 0xff9, 0xfea, 0xfbd, 0xfdb,
	0xf8f, 0xff8, 0xfcc, 0x10ae, 0x109e, 0xf8e, 0x107f, 0x107e, 0xef7, 0xeda, 0xfad, 0xfbc, 0xfcb, 0xff6, 0xe6f, 0xee8, 0xe5f, 0xe9d, 0xed9, 0xef5, 0xee7, 0xeac, 0xebb, 0xe4f, 0xef4, 0xfca, 0xfe6, 0xef3, 0xd3f, 0xe8d, 0xed8,
	0xd2f, 0xdf2, 0xe6e, 0xe9c, 0xd0f, 0xec9, 0xe5e, 0xdab, 0xe7d, 0xed7, 0xd4e, 0xec8, 0xed6, 0xd3e, 0xdb9, 0xe9b, 0xeaa, 0xc1f, 0xcf1, 0xcf0, 0xdba, 0xde5, 0xde4, 0xd8c, 0xd6d, 0xde3, 0xce2, 0xd2e, 0xd0e, 0xc1e, 0xce1, 0xde0,
	0xd5d, 0xdd5, 0xd7c, 0xdc7, 0xd4d, 0xd8b, 0xdb8, 0xdd4, 0xd9a, 0xda9, 0xd6c, 0xcc6, 0xc3d, 0xdd3, 0xd7b, 0xc2d, 0xcd2, 0xc1d, 0xcb7, 0xd5c, 0xdc5, 0xd99, 0xd7a, 0xcc3, 0xda7, 0xd97, 0xc4b, 0xbd1, 0xc0d, 0xcd0, 0xc8a, 0xca8,
	0xc4c, 0xcc4, 0xc6b, 0xcb6, 0xb3c, 0xb2c, 0xbc2, 0xb5b, 0xcb5, 0xc89, 0xb1c, 0xbc1, 0xc98, 0xc0c, 0xbc0, 0xcb4, 0xc6a, 0xca6, 0xc79, 0xb3b, 0xbb3, 0xc88, 0xc5a, 0xb2b, 0xca5, 0xc69, 0xba4, 0xc78, 0xc87, 0xb94, 0xc77, 0xc76,
	0xab2, 0xa1b, 0xab1, 0xb0b, 0xbb0, 0xb96, 0xb4a, 0xb3a, 0xba3, 0xb59, 0xb95, 0xa2a, 0xaa2, 0xa1a, 0xaa1, 0xb0a, 0xb68, 0xaa0, 0xb86, 0xb49, 0xa93, 0xb39, 0xb58, 0xb85, 0xb67, 0xa29, 0xa92, 0xb57, 0xb75, 0xa38, 0xa83, 0xb66,
	0xb47, 0xb74, 0xb56, 0xb65, 0xb73, 0x919, 0x991, 0xa09, 0xa90, 0xa48, 0xa84, 0xa72, 0xb46, 0xb64, 0x928, 0x982, 0x918, 0xa37, 0xa27, 0x917, 0x971, 0xa55, 0xa07, 0xa70, 0xa36, 0xa63, 0xa45, 0xa54, 0xa26, 0xa62, 0xa35, 0x881,
	0x908, 0x980, 0x916, 0x961, 0x906, 0x960, 0xa53, 0xa44, 0x925, 0x952, 0x905, 0x815, 0x851, 0x934, 0x943, 0x950, 0x924, 0x942, 0x933, 0x814, 0x741, 0x804, 0x840, 0x823, 0x832, 0x713, 0x731, 0x703, 0x730, 0x722, 0x612, 0x621,
	0x602, 0x620, 0x411, 0x401, 0x310, 0x100, 0xdff, 0xdef, 0xdfe, 0xddf, 0xcee, 0xdfd, 0xdcf, 0xdfc, 0xdde, 0xded, 0xdbf, 0xcfb, 0xdce, 0xdec, 0xcdd, 0xcaf, 0xcfa, 0xcbe, 0xceb, 0xccd, 0xcdc, 0xc9f, 0xcf9, 0xcea, 0xcbd, 0xcdb,
	0xc8f, 0xcf8, 0xccc, 0xc9e, 0xce9, 0xc7f, 0xcf7, 0xcad, 0xcda, 0xcbc, 0xc6f, 0xdae, 0xd0f, 0xbcb, 0xbf6, 0xc8e, 0xce8, 0xc5f, 0xc9d, 0xbf5, 0xb7e, 0xbe7, 0xbac, 0xbca, 0xbbb, 0xcd9, 0xc8d, 0xb4f, 0xbf4, 0xb3f, 0xbf3, 0xbd8,
	0xbe6, 0xb2f, 0xbf2, 0xc6e, 0xcf0, 0xb1f, 0xbf1, 0xb9c, 0xbc9, 0xb5e, 0xbab, 0xbba, 0xbe5, 0xb7d, 0xbd7, 0xb4e, 0xbe4, 0xb8c, 0xbc8, 0xb3e, 0xb6d, 0xbd6, 0xbe3, 0xb9b, 0xbb9, 0xb2e, 0xbaa, 0xbe2, 0xb1e, 0xbe1, 0xc0e, 0xce0,
	0xb5d, 0xbd5, 0xb7c, 0xbc7, 0xb4d, 0xb8b, 0xad4, 0xbb8, 0xb9a, 0xba9, 0xb6c, 0xbc6, 0xb3d, 0xad3, 0xad2, 0xb2d, 0xb0d, 0xa1d, 0xa7b, 0xab7, 0xad1, 0xb5c, 0xbd0, 0xac5, 0xa8a, 0xaa8, 0xa4c, 0xac4, 0xa6b, 0xab6, 0xb99, 0xb0c,
	0xa3c, 0xac3, 0xa7a, 0xaa7, 0xaa6, 0xbc0, 0xb0b, 0x9c2, 0xa2c, 0xa5b, 0xab5, 0xa1c, 0xa89, 0xa98, 0xac1, 0xa4b, 0xab4, 0xa6a, 0xa3b, 0xa79, 0x9b3, 0xa97, 0xa88, 0xa2b, 0xa5a, 0x9b2, 0xaa5, 0xa1b, 0x9b1, 0xab0, 0xa69, 0xa96,
	0xa4a, 0xaa4, 0xa78, 0xa87, 0xa3a, 0x9a3, 0x959, 0x995, 0x92a, 0x9a2, 0x91a, 0x9a1, 0xa0a, 0xaa0, 0x968, 0x986, 0x949, 0x994, 0x939, 0x993, 0xa77, 0xa09, 0x958, 0x985, 0x929, 0x967, 0x976, 0x992, 0x891, 0x919, 0x990, 0x948,
	0x984, 0x957, 0x975, 0x938, 0x983, 0x966, 0x947, 0x828, 0x882, 0x818, 0x881, 0x974, 0x908, 0x980, 0x956, 0x965, 0x937, 0x973, 0x946, 0x827, 0x872, 0x864, 0x817, 0x855, 0x871, 0x907, 0x970, 0x836, 0x863, 0x845, 0x854, 0x826,
	0x862, 0x816, 0x906, 0x960, 0x835, 0x761, 0x853, 0x844, 0x725, 0x752, 0x715, 0x751, 0x805, 0x850, 0x734, 0x743, 0x724, 0x742, 0x733, 0x641, 0x714, 0x704, 0x623, 0x632, 0x740, 0x703, 0x613, 0x631, 0x630, 0x522, 0x512, 0x521,
	0x502, 0x520, 0x311, 0x401, 0x410, 0x300, 0xbef, 0xbfe, 0xbdf, 0xbfd, 0xbcf, 0xbfc, 0xbbf, 0xbfb, 0xaaf, 0xbfa, 0xb9f, 0xbf9, 0xbf8, 0xa8f, 0xa7f, 0xaf7, 0xa6f, 0xaf6, 0x8ff, 0xa5f, 0xaf5, 0x94f, 0x9f4, 0x9f3, 0x9f0, 0xa3f,
	0x10ce, 0x11ec, 0x11dd, 0xfde, 0xfe9, 0x10ea, 0x10d9, 0xeee, 0xfed, 0xfeb, 0xebe, 0xecd, 0xfdc, 0xfdb, 0xeae, 0xecc, 0xfad, 0xfda, 0xf7e, 0xfac, 0xeca, 0xfc9, 0xf7d, 0xe5e, 0xdbd, 0x8f2, 0x92f, 0x90f, 0x81f, 0x8f1, 0xd9e,
	0xebc, 0xecb, 0xe8e, 0xee8, 0xe9d, 0xee7, 0xebb, 0xe8d, 0xed8, 0xe6e, 0xde6, 0xd9c, 0xeab, 0xeba, 0xee5, 0xed7, 0xd4e, 0xee4, 0xe8c, 0xdc8, 0xd3e, 0xd6d, 0xed6, 0xe9b, 0xeb9, 0xeaa, 0xde1, 0xdd4, 0xeb8, 0xea9, 0xd7b, 0xeb7,
	0xed0, 0xce3, 0xd0e, 0xde0, 0xd5d, 0xdd5, 0xd7c, 0xdc7, 0xd4d, 0xd8b, 0xd9a, 0xd6c, 0xdc6, 0xd3d, 0xd5c, 0xdc5, 0xc0d, 0xd8a, 0xda8, 0xd99, 0xd4c, 0xdb6, 0xd7a, 0xc3c, 0xd5b, 0xd89, 0xc1c, 0xcc0, 0xd98, 0xd79, 0xbe2, 0xc2e,
	0xc1e, 0xcd3, 0xc2d, 0xcd2, 0xcd1, 0xc3b, 0xd97, 0xd88, 0xb1d, 0xcc4, 0xc6b, 0xcc3, 0xca7, 0xb2c, 0xcc2, 0xcb5, 0xcc1, 0xc0c, 0xc4b, 0xcb4, 0xc6a, 0xca6, 0xbb3, 0xc5a, 0xca5, 0xb2b, 0xbb2, 0xb1b, 0xbb1, 0xc0b, 0xcb0, 0xc69,
	0xc96, 0xc4a, 0xca4, 0xc78, 0xc87, 0xba3, 0xc3a, 0xc59, 0xb2a, 0xc95, 0xc68, 0xba1, 0xc86, 0xc77, 0xb94, 0xc49, 0xc57, 0xb67, 0xaa2, 0xa1a, 0xb0a, 0xba0, 0xb39, 0xb93, 0xb58, 0xb85, 0xa29, 0xa92, 0xb76, 0xb09, 0xa19, 0xa91,
	0xb90, 0xb48, 0xb84, 0xb75, 0xb38, 0xb83, 0xb66, 0xb28, 0xa82, 0xb47, 0xb74, 0xa18, 0xa81, 0xa80, 0xb08, 0xb56, 0xa37, 0xa73, 0xb65, 0xb46, 0xa27, 0xa72, 0xb64, 0xb55, 0xa07, 0x917, 0x971, 0xa70, 0xa36, 0xa63, 0xa45, 0xa54,
	0xa26, 0x962, 0x916, 0x961, 0xa06, 0xa60, 0x953, 0xa35, 0xa44, 0x925, 0x952, 0x851, 0x915, 0x905, 0x934, 0x943, 0x950, 0x924, 0x942, 0x933, 0x814, 0x841, 0x904, 0x940, 0x823, 0x832, 0x713, 0x731, 0x803, 0x830, 0x722, 0x612,
	0x621, 0x602, 0x620, 0x411, 0x401, 0x310, 0x100, 0x8ef, 0x8fe, 0x8df, 0x8fd, 0x8cf, 0x8fc, 0x8bf, 0x8fb, 0x7fa, 0x8af, 0x89f, 0x7f9, 0x7f8, 0x88f, 0x87f, 0x7f7, 0x76f, 0x7f6, 0x75f, 0x7f5, 0x74f, 0x7f4, 0x73f, 0x7f3, 0x72f,
	0x7f2, 0x7f1, 0x81f, 0x8f0, 0x90f, 0xbee, 0xbde, 0xbed, 0xbce, 0xbec, 0xbdd, 0xbbe, 0xbeb, 0xbcd, 0xbdc, 0xbae, 0xbea, 0xbbd, 0xbdb, 0xbcc, 0xb9e, 0xbe9, 0xbad, 0xbda, 0xbbc, 0xbcb, 0xb8e, 0xbe8, 0xb9d, 0xbd9, 0xb7e, 0xbe7,
	0xbac, 0x4ff, 0xbca, 0xbbb, 0xb8d, 0xbd8, 0xc0e, 0xce0, 0xb0d, 0xae6, 0xb6e, 0xb9c, 0xac9, 0xa5e, 0xaba, 0xae5, 0xbab, 0xb7d, 0xad7, 0xae4, 0xa8c, 0xac8, 0xb4e, 0xb2e, 0xa3e, 0xa6d, 0xad6, 0xae3, 0xa9b, 0xab9, 0xaaa, 0xae2,
	0xa1e, 0xae1, 0xa5d, 0xad5, 0xa7c, 0xac7, 0xa4d, 0xa8b, 0xab8, 0xad4, 0xa9a, 0xaa9, 0xa6c, 0xac6, 0xa3d, 0xad3, 0xa2d, 0xad2, 0xa1d, 0xa7b, 0xab7, 0xad1, 0xa5c, 0xac5, 0xa8a, 0xaa8, 0xa99, 0xa4c, 0xac4, 0xa6b, 0xab6, 0xbd0,
	0xb0c, 0xa3c, 0xac3, 0xa7a, 0xaa7, 0xa2c, 0xac2, 0xa5b, 0xab5, 0xa1c, 0xa89, 0xa98, 0xac1, 0xa4b, 0xbc0, 0xb0b, 0xa3b, 0xbb0, 0xb0a, 0xa1a, 0x9b4, 0xa6a, 0xaa6, 0xa79, 0xa97, 0xba0, 0xb09, 0xa90, 0x9b3, 0x988, 0xa2b, 0xa5a,
	0x9b2, 0xaa5, 0xa1b, 0xab1, 0xa69, 0x996, 0x9a4, 0xa4a, 0xa78, 0x987, 0x93a, 0x9a3, 0x959, 0x995, 0x92a, 0x9a2, 0x9a1, 0x968, 0x986, 0x977, 0x949, 0x994, 0x939, 0x993, 0x958, 0x985, 0x929, 0x967, 0x976, 0x992, 0x919, 0x991,
	0x948, 0x984, 0x957, 0x975, 0x938, 0x983, 0x966, 0x928, 0x982, 0x918, 0x947, 0x974, 0x981, 0xa08, 0xa80, 0x956, 0x965, 0x917, 0xa07, 0xa70, 0x873, 0x937, 0x927, 0x872, 0x846, 0x864, 0x855, 0x871, 0x836, 0x863, 0x845, 0x854,
	0x826, 0x862, 0x816, 0x861, 0x906, 0x960, 0x835, 0x853, 0x844, 0x825, 0x852, 0x815, 0x905, 0x950, 0x751, 0x834, 0x843, 0x724, 0x742, 0x733, 0x714, 0x741, 0x804, 0x840, 0x723, 0x732, 0x613, 0x631, 0x703, 0x730, 0x622, 0x512,
	0x521, 0x602, 0x620, 0x411, 0x401, 0x410, 0x400, 0x60b, 0x60f, 0x60d, 0x60e, 0x607, 0x605, 0x509, 0x506, 0x503, 0x50a, 0x50c, 0x402, 0x401, 0x404, 0x408, 0x100};
static const WORD books[17] = {0, 4, 13, 22, 38, 54, 90, 126, 162, 226, 290, 354, 610, 866, 1122, 1378, 1394};
static const float drops[8] = {-0.6f, -0.535f, -0.33f, -0.185f, -0.095f, -0.041f, -0.0142f, -0.0037f};
static const DWORD rates[3] = {44100, 48000, 32000};
/* The bands of the spectrum for each rate, of one long block and of each of three short ones. */
static const WORD long_bands[9][23] = {{0, 4, 8, 12, 16, 20, 24, 30, 36, 44, 52, 62, 74, 90, 110, 134, 162, 196, 238, 288, 342, 418, 576}, {0, 4, 8, 12, 16, 20, 24, 30, 36, 42, 50, 60, 72, 88, 106, 128, 156, 190, 230, 276, 330, 384, 576},
	{0, 4, 8, 12, 16, 20, 24, 30, 36, 44, 54, 66, 82, 102, 126, 156, 194, 240, 296, 364, 448, 550, 576}, {0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 116, 140, 168, 200, 238, 284, 336, 396, 464, 522, 576},
	{0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 114, 136, 162, 194, 232, 278, 332, 394, 464, 540, 576}, {0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 116, 140, 168, 200, 238, 284, 336, 396, 464, 522, 576},
	{0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 116, 140, 168, 200, 238, 284, 336, 396, 464, 522, 576}, {0, 6, 12, 18, 24, 30, 36, 44, 54, 66, 80, 96, 116, 140, 168, 200, 238, 284, 336, 396, 464, 522, 576},
	{0, 12, 24, 36, 48, 60, 72, 88, 108, 132, 160, 192, 232, 280, 336, 400, 476, 566, 568, 570, 572, 574, 576}};
static const BYTE short_bands[9][14] = {{0, 4, 8, 12, 16, 22, 30, 40, 52, 66, 84, 106, 136, 192}, {0, 4, 8, 12, 16, 22, 28, 38, 50, 64, 80, 100, 126, 192}, {0, 4, 8, 12, 16, 22, 30, 42, 58, 78, 104, 138, 180, 192},
	{0, 4, 8, 12, 18, 24, 32, 42, 56, 74, 100, 132, 174, 192}, {0, 4, 8, 12, 18, 26, 36, 48, 62, 80, 104, 136, 180, 192}, {0, 4, 8, 12, 18, 26, 36, 48, 62, 80, 104, 134, 174, 192},
	{0, 4, 8, 12, 18, 26, 36, 48, 62, 80, 104, 134, 174, 192}, {0, 4, 8, 12, 18, 26, 36, 48, 62, 80, 104, 134, 174, 192}, {0, 8, 16, 24, 36, 52, 72, 96, 124, 160, 162, 164, 166, 192}};
static const BYTE raised[22] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 3, 2, 0};

/* ---- tables made once ---- */

enum { BOOKS = 16, POWERS = 8207 };

static struct {
	BOOL ready;
	/* Where the codes that begin with eight bits start in a book, and the codes themselves as fractions of a whole word. */
	WORD first[BOOKS][256];
	DWORD fractions[sizeof codes / sizeof *codes];
	float powers[POWERS], quarters[4], slant[8], straight[8], windows[4][36], long_waves[18][18], short_waves[6][6], filter_waves[32][32], shape[512];
} made;

static double root_of_three(double value)
{
	double guess = value > 1 ? value / 3 + 1 : 1;
	for (int step = 0; step < 40; ++step) {
		const double next = (2 * guess + value / (guess * guess)) / 3;
		if (next == guess)
			break;
		guess = next;
	}
	return guess;
}
static double root(double value)
{
	__asm__("fsqrt" : "+t"(value));
	return value;
}
static double cosine(double value)
{
	__asm__("fcos" : "+t"(value));
	return value;
}
#define PI 3.14159265358979323846
static double sine(double value) { return cosine(value - PI / 2); }

void layer3_prepare(void)
{
	if (made.ready)
		return;
	for (int book = 0; book < BOOKS; ++book) {
		DWORD fraction = 0;
		int next = 0;
		for (int at = books[book]; at < books[book + 1]; ++at) {
			made.fractions[at] = fraction;
			while (next < 256 && (DWORD)next << 24 < fraction)
				made.first[book][next++] = (WORD)(at - 1);
			fraction += 1U << (32 - (codes[at] >> 8));
		}
		while (next < 256)
			made.first[book][next++] = books[book + 1] - 1;
	}
	for (int value = 1; value < POWERS; ++value)
		made.powers[value] = (float)(value * root_of_three(value));
	made.quarters[0] = 1;
	for (int part = 1; part < 4; ++part)
		made.quarters[part] = (float)(part == 2 ? root(2) : part == 1 ? root(root(2)) : root(2) * root(root(2)));
	for (int at = 0; at < 8; ++at) {
		made.straight[at] = (float)(1 / root(1 + (double)drops[at] * drops[at]));
		made.slant[at] = drops[at] * made.straight[at];
	}
	for (int at = 0; at < 36; ++at) {
		const float whole = (float)sine(PI / 36 * (at + 0.5));
		made.windows[0][at] = whole;
		made.windows[1][at] = at < 18 ? whole : at < 24 ? 1 : at < 30 ? (float)sine(PI / 12 * (at - 18 + 0.5)) : 0;
		made.windows[2][at] = at < 12 ? (float)sine(PI / 12 * (at + 0.5)) : 0;
		made.windows[3][at] = at < 6 ? 0 : at < 12 ? (float)sine(PI / 12 * (at - 6 + 0.5)) : at < 18 ? 1 : whole;
	}
	/* Of the 36 values of a long block and the 12 of a short one half follow from the others: these are the second and third quarters. */
	for (int at = 0; at < 18; ++at)
		for (int wave = 0; wave < 18; ++wave)
			made.long_waves[at][wave] = (float)cosine(PI / 72 * (2 * (at + 9) + 19) * (2 * wave + 1));
	for (int at = 0; at < 6; ++at)
		for (int wave = 0; wave < 6; ++wave)
			made.short_waves[at][wave] = (float)cosine(PI / 24 * (2 * (at + 3) + 7) * (2 * wave + 1));
	for (int at = 0; at < 32; ++at)
		for (int wave = 0; wave < 32; ++wave)
			made.filter_waves[at][wave] = (float)cosine(PI / 64 * at * (2 * wave + 1));
	for (int at = 0; at < 512; ++at)
		made.shape[at] = (float)((at & 64 ? -1.0 : 1.0) * window[at <= 256 ? at : 512 - at] / 2);
	made.ready = TRUE;
}

/* ---- reading ---- */

typedef struct {
	const BYTE *bytes;
	int at, end;
} bits;

static DWORD ahead(const bits *from)
{
	const int byte = from->at >> 3, end = (from->end + 7) >> 3;
	DWORD high = 0;
	for (int index = 0; index < 4; ++index)
		high = high << 8 | (byte + index < end ? from->bytes[byte + index] : 0);
	const BYTE last = byte + 4 < end ? from->bytes[byte + 4] : 0;
	const int shift = from->at & 7;
	return shift ? high << shift | last >> (8 - shift) : high;
}
static DWORD take(bits *from, int count)
{
	const DWORD value = count ? ahead(from) >> (32 - count) : 0;
	from->at += count;
	return value;
}
static int take_code(bits *from, int book)
{
	const DWORD fraction = ahead(from);
	int at = made.first[book][fraction >> 24];
	while (at + 1 < books[book + 1] && made.fractions[at + 1] <= fraction)
		++at;
	from->at += codes[at] >> 8;
	return codes[at] & 0xff;
}

BOOL layer3_read(const BYTE *at, layer3_frame *out)
{
	static const WORD first_rates[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0}, later_rates[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
	const int version = at[1] >> 3 & 3, rate = at[2] >> 2 & 3;
	if (at[0] != 0xff || (at[1] & 0xe6) != 0xe2 || version == 1 || rate == 3)
		return FALSE;
	const DWORD kilobits = (version == 3 ? first_rates : later_rates)[at[2] >> 4];
	if (!kilobits)
		return FALSE;
	out->halved = version == 3 ? 0 : version == 2 ? 1 : 2;
	out->rate_index = out->halved * 3 + rate;
	out->rate = rates[rate] >> out->halved;
	out->bitrate = kilobits * 1000;
	out->count = out->halved ? 576 : 1152;
	out->size = out->count / 8 * out->bitrate / out->rate + (at[2] >> 1 & 1);
	out->checked = !(at[1] & 1);
	const int mode = at[3] >> 6;
	out->channels = mode == 3 ? 1 : 2;
	out->middle_side = mode == 1 && at[3] & 0x20;
	out->intensity = mode == 1 && at[3] & 0x10;
	return TRUE;
}

/* ---- a granule, half a frame's sounds of MPEG 1 and all of the later ones ---- */

typedef struct {
	int size, pairs, gain, factors, kind, tables[3], parts[2], lower[3];
	BOOL mixed, raise, coarse, last_table;
	/* The bands' factors: 22 of a long block, or 13 of each short one, after those of the long part of a mixed block. */
	BYTE long_factors[22], short_factors[13][3];
	/* The place of a sound between the channels that stands for none, for each band. */
	BYTE long_limits[22], short_limits[13][3];
	/* Beyond this all is zero. */
	int used;
	float values[576];
} granule;

static BOOL read_side(bits *from, const layer3_frame *about, granule *to)
{
	to->size = take(from, 12);
	to->pairs = take(from, 9);
	to->gain = take(from, 8);
	to->factors = take(from, about->halved ? 9 : 4);
	to->kind = 0;
	to->mixed = FALSE;
	to->lower[0] = to->lower[1] = to->lower[2] = 0;
	if (take(from, 1)) {
		to->kind = take(from, 2);
		to->mixed = take(from, 1);
		to->tables[0] = take(from, 5);
		to->tables[1] = take(from, 5);
		to->tables[2] = 0;
		for (int part = 0; part < 3; ++part)
			to->lower[part] = take(from, 3);
		/* The first part has a third of the lowest sounds, the second all others. */
		to->parts[0] = to->kind == 2 ? (about->rate_index == 8 ? 72 : 36) : long_bands[about->rate_index][8];
		to->parts[1] = 576;
		if (!to->kind)
			return FALSE;
	} else {
		for (int part = 0; part < 3; ++part)
			to->tables[part] = take(from, 5);
		const int first = take(from, 4) + 1, second = first + take(from, 3) + 1;
		to->parts[0] = long_bands[about->rate_index][min(first, 22)];
		to->parts[1] = long_bands[about->rate_index][min(second, 22)];
	}
	to->raise = about->halved ? FALSE : take(from, 1);
	to->coarse = take(from, 1);
	to->last_table = take(from, 1);
	return to->pairs <= 288;
}

static int long_count(const layer3_frame *about, const granule *of) { return of->kind != 2 ? 22 : of->mixed ? (about->halved ? 6 : 8) : 0; }
static int short_start(const granule *of) { return of->kind != 2 ? 13 : of->mixed ? 3 : 0; }

/* MPEG 1: a part of the bands may keep the factors of the granule before. */
static void read_factors(bits *from, const layer3_frame *about, granule *to, const granule *before, int kept)
{
	static const BYTE low[16] = {0, 0, 0, 0, 3, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4}, high[16] = {0, 1, 2, 3, 0, 1, 2, 3, 1, 2, 3, 1, 2, 3, 2, 3}, groups[5] = {0, 6, 11, 16, 21};
	const int first = low[to->factors], second = high[to->factors];
	memset(to->short_factors, 0, sizeof to->short_factors);
	to->long_factors[21] = 0;
	if (to->kind != 2) {
		for (int group = 0; group < 4; ++group)
			for (int band = groups[group]; band < groups[group + 1]; ++band)
				to->long_factors[band] = before && kept & 8 >> group ? before->long_factors[band] : (BYTE)take(from, band < 11 ? first : second);
	} else {
		for (int band = 0; band < long_count(about, to); ++band)
			to->long_factors[band] = (BYTE)take(from, first);
		for (int band = short_start(to); band < 12; ++band)
			for (int part = 0; part < 3; ++part)
				to->short_factors[band][part] = (BYTE)take(from, band < 6 ? first : second);
	}
	memset(to->long_limits, 7, sizeof to->long_limits);
	memset(to->short_limits, 7, sizeof to->short_limits);
}

/* MPEG 2: four groups of bands, whose sizes follow from the number of the way the factors are packed. */
static void read_later_factors(bits *from, const layer3_frame *about, granule *to, BOOL places)
{
	static const BYTE counts[6][3][4] = {{{6, 5, 5, 5}, {9, 9, 9, 9}, {6, 9, 9, 9}}, {{6, 5, 7, 3}, {9, 9, 12, 6}, {6, 9, 12, 6}}, {{11, 10, 0, 0}, {18, 18, 0, 0}, {15, 18, 0, 0}},
		{{7, 7, 7, 0}, {12, 12, 12, 0}, {6, 15, 12, 0}}, {{6, 6, 6, 3}, {12, 9, 9, 6}, {6, 12, 9, 6}}, {{8, 8, 5, 0}, {15, 12, 9, 0}, {6, 18, 9, 0}}};
	int way, lengths[4] = {0}, packed = to->factors;
	if (places) {
		packed >>= 1;
		if (packed < 180)
			way = 3, lengths[0] = packed / 36, lengths[1] = packed % 36 / 6, lengths[2] = packed % 6;
		else if (packed < 244)
			way = 4, packed -= 180, lengths[0] = packed >> 4 & 3, lengths[1] = packed >> 2 & 3, lengths[2] = packed & 3;
		else
			way = 5, packed -= 244, lengths[0] = packed / 3, lengths[1] = packed % 3;
	} else if (packed < 400) {
		way = 0, lengths[0] = (packed >> 4) / 5, lengths[1] = (packed >> 4) % 5, lengths[2] = packed >> 2 & 3, lengths[3] = packed & 3;
	} else if (packed < 500) {
		way = 1, packed -= 400, lengths[0] = (packed >> 2) / 5, lengths[1] = (packed >> 2) % 5, lengths[2] = packed & 3;
	} else {
		way = 2, packed -= 500, lengths[0] = packed / 3, lengths[1] = packed % 3;
		to->raise = TRUE;
	}
	const BYTE *const count = counts[way][to->kind != 2 ? 0 : to->mixed ? 2 : 1];
	const int longs = to->kind != 2 ? 21 : long_count(about, to), all = longs + (to->kind != 2 ? 0 : (12 - short_start(to)) * 3);
	int group = 0, left = count[0];
	memset(to->long_factors, 0, sizeof to->long_factors);
	memset(to->short_factors, 0, sizeof to->short_factors);
	memset(to->long_limits, 255, sizeof to->long_limits);
	memset(to->short_limits, 255, sizeof to->short_limits);
	for (int at = 0; at < all; ++at, --left) {
		while (!left && group < 3)
			left = count[++group];
		const int length = lengths[group], place = at - longs;
		const BYTE value = (BYTE)take(from, length), limit = length ? (BYTE)((1 << length) - 1) : 255;
		if (at < longs) {
			to->long_factors[at] = value;
			to->long_limits[at] = limit;
		} else {
			to->short_factors[short_start(to) + place / 3][place % 3] = value;
			to->short_limits[short_start(to) + place / 3][place % 3] = limit;
		}
	}
}

/* The whole numbers of the spectrum; each stands for its power of four thirds. */
static void read_values(bits *from, granule *to, int end)
{
	static const BYTE book_of[32] = {0, 0, 1, 2, 0, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0, 12, 13, 13, 13, 13, 13, 13, 13, 13, 14, 14, 14, 14, 14, 14, 14, 14}, more[32] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 8, 10, 13, 4, 5, 6, 7, 8, 9, 11, 13};
	int at = 0;
	memset(to->values, 0, sizeof to->values);
	to->used = 0;
	for (; at < to->pairs * 2 && from->at < end; at += 2) {
		const int table = to->tables[at < to->parts[0] ? 0 : at < to->parts[1] ? 1 : 2];
		if (!table || table == 4 || table == 14)
			continue;
		const int code = take_code(from, book_of[table]);
		for (int index = 0; index < 2; ++index) {
			int value = index ? code & 15 : code >> 4;
			if (value == 15 && more[table])
				value += take(from, more[table]);
			if (!value)
				continue;
			to->values[at + index] = take(from, 1) ? -made.powers[value] : made.powers[value];
			to->used = at + index + 1;
		}
	}
	for (at = to->pairs * 2; at <= 572 && from->at < end; at += 4) {
		const int code = to->last_table ? 15 - (int)take(from, 4) : take_code(from, BOOKS - 1);
		float four[4] = {0};
		for (int index = 0; index < 4; ++index)
			if (code & 8 >> index)
				four[index] = take(from, 1) ? -1.0f : 1.0f;
		/* The last code may have ended behind the bits there are, and is none then. */
		if (from->at > end)
			break;
		memcpy(to->values + at, four, sizeof four);
		if (code)
			to->used = at + 4;
	}
}

static float two_to(int quarters)
{
	float out = made.quarters[quarters & 3];
	int whole = quarters >> 2;
	for (; whole > 0; --whole)
		out *= 2;
	for (; whole < 0; ++whole)
		out *= 0.5f;
	return out;
}

static void scale(const layer3_frame *about, granule *of)
{
	const WORD *const bands = long_bands[about->rate_index];
	const BYTE *const shorts = short_bands[about->rate_index];
	const int step = of->coarse ? 4 : 2, base = of->gain - 210 - (about->middle_side ? 2 : 0);
	for (int band = 0; band < long_count(about, of); ++band) {
		const float by = two_to(base - step * (of->long_factors[band] + (of->raise ? raised[band] : 0)));
		for (int at = bands[band]; at < bands[band + 1]; ++at)
			of->values[at] *= by;
	}
	for (int band = short_start(of); band < 13; ++band) {
		const int wide = shorts[band + 1] - shorts[band];
		for (int part = 0; part < 3; ++part) {
			const float by = two_to(base - 8 * of->lower[part] - step * of->short_factors[band][part]);
			for (int at = 0; at < wide; ++at)
				of->values[shorts[band] * 3 + part * wide + at] *= by;
		}
	}
}

/* ---- two channels ---- */

/* How loud a sound is on either side, by its place between them. */
static void share(const layer3_frame *about, const granule *right, int place, float *out)
{
	/* The tangents of the steps of fifteen degrees, as parts of a whole. */
	static const float parts[7] = {0, 0.211324865f, 0.366025404f, 0.5f, 0.633974596f, 0.788675135f, 1};
	/* The middle and the side are already the smaller by a root of two. */
	const float whole = about->middle_side ? made.quarters[2] : 1;
	if (!about->halved) {
		out[0] = parts[min(place, 6)] * whole;
		out[1] = (1 - parts[min(place, 6)]) * whole;
		return;
	}
	const float less = two_to(-((place + 1) / 2) * (right->factors & 1 ? 2 : 1));
	out[0] = (place & 1 ? less : 1) * whole;
	out[1] = (place & 1 ? 1 : less) * whole;
}

static void mix(float *left, float *right, int count, const float *shares)
{
	for (int at = 0; at < count; ++at) {
		if (shares) {
			right[at] = left[at] * shares[1];
			left[at] *= shares[0];
		} else {
			const float middle = left[at], side = right[at];
			left[at] = middle + side;
			right[at] = middle - side;
		}
	}
}
static BOOL silent(const float *values, int count)
{
	for (int at = 0; at < count; ++at)
		if (values[at])
			return FALSE;
	return TRUE;
}

static void join(const layer3_frame *about, granule *left, granule *right)
{
	const WORD *const bands = long_bands[about->rate_index];
	const BYTE *const shorts = short_bands[about->rate_index];
	float shares[2];
	if (about->intensity) {
		/* From the last band the right channel has a sound of its own in, the bands above are one sound for both. */
		const int longs = long_count(about, right);
		BOOL above[3] = {TRUE, TRUE, TRUE};
		for (int band = 12; band >= short_start(right); --band)
			for (int part = 2; part >= 0; --part) {
				const int wide = shorts[band + 1] - shorts[band], at = shorts[band] * 3 + part * wide, of = min(band, 11), place = right->short_factors[of][part];
				above[part] = above[part] && silent(right->values + at, wide);
				if (above[part] && place != right->short_limits[of][part]) {
					share(about, right, place, shares);
					mix(left->values + at, right->values + at, wide, shares);
				} else if (about->middle_side) {
					mix(left->values + at, right->values + at, wide, NULL);
				}
			}
		BOOL all = above[0] && above[1] && above[2];
		for (int band = longs - 1; band >= 0; --band) {
			const int wide = bands[band + 1] - bands[band], at = bands[band], of = min(band, 20), place = right->long_factors[of];
			all = all && silent(right->values + at, wide);
			if (all && place != right->long_limits[of]) {
				share(about, right, place, shares);
				mix(left->values + at, right->values + at, wide, shares);
			} else if (about->middle_side) {
				mix(left->values + at, right->values + at, wide, NULL);
			}
		}
	} else if (about->middle_side) {
		mix(left->values, right->values, max(left->used, right->used), NULL);
	}
	left->used = right->used = max(left->used, right->used);
}

/* ---- from the spectrum to sounds ---- */

/* The values of the three short blocks side by side, instead of one block after the other. */
static void reorder(const layer3_frame *about, granule *of)
{
	const BYTE *const shorts = short_bands[about->rate_index];
	float turned[576];
	for (int band = short_start(of); band < 13; ++band) {
		const int start = shorts[band] * 3, wide = shorts[band + 1] - shorts[band];
		for (int at = 0; at < wide; ++at)
			for (int part = 0; part < 3; ++part)
				turned[start + at * 3 + part] = of->values[start + part * wide + at];
		memcpy(of->values + start, turned + start, wide * 3 * sizeof *turned);
	}
}

static void smooth(granule *of)
{
	const int bands = of->kind != 2 ? 32 : of->mixed ? 2 : 1;
	for (int band = 1; band < bands; ++band)
		for (int at = 0; at < 8; ++at) {
			float *const upper = of->values + band * 18 + at, *const lower = of->values + band * 18 - 1 - at;
			const float high = *upper, low = *lower;
			*lower = low * made.straight[at] - high * made.slant[at];
			*upper = high * made.straight[at] + low * made.slant[at];
		}
}

/* The sounds of one of the 32 bands: a block laps over the one before and leaves its second half for the next. */
static void turn_band(const float *values, int kind, float *overlap, float *out)
{
	float whole[36] = {0};
	if (kind == 2) {
		for (int part = 0; part < 3; ++part) {
			float middle[6];
			for (int at = 0; at < 6; ++at) {
				middle[at] = 0;
				for (int wave = 0; wave < 6; ++wave)
					middle[at] += values[wave * 3 + part] * made.short_waves[at][wave];
			}
			for (int at = 0; at < 3; ++at) {
				float *const to = whole + 6 + part * 6;
				to[at] -= middle[2 - at] * made.windows[2][at];
				to[3 + at] += middle[at] * made.windows[2][3 + at];
				to[6 + at] += middle[3 + at] * made.windows[2][6 + at];
				to[9 + at] += middle[5 - at] * made.windows[2][9 + at];
			}
		}
	} else {
		const float *const shape = made.windows[kind];
		float middle[18];
		for (int at = 0; at < 18; ++at) {
			float sum = 0;
			for (int wave = 0; wave < 18; ++wave)
				sum += values[wave] * made.long_waves[at][wave];
			middle[at] = sum;
		}
		for (int at = 0; at < 9; ++at) {
			whole[at] = -middle[8 - at] * shape[at];
			whole[9 + at] = middle[at] * shape[9 + at];
			whole[18 + at] = middle[9 + at] * shape[18 + at];
			whole[27 + at] = middle[17 - at] * shape[27 + at];
		}
	}
	for (int at = 0; at < 18; ++at) {
		out[at] = whole[at] + overlap[at];
		overlap[at] = whole[18 + at];
	}
}

static SHORT rounded(float value)
{
	if (value >= 32767)
		return 32767;
	if (value <= -32768)
		return -32768;
	return (SHORT)(int)(value < 0 ? value - 0.5f : value + 0.5f);
}

/* The 32 bands of one moment become 32 sounds, by a filter over the last sixteen moments. */
static void filter(layer3 *self, int channel, const float *bands, int skip, SHORT *out, int step)
{
	float *const kept = self->filter[channel], *const now = kept + self->filter_at;
	float waves[32];
	for (int at = 0; at < 32; ++at) {
		float sum = 0;
		for (int band = 0; band < 32 / skip; ++band)
			sum += bands[band] * made.filter_waves[at][band];
		waves[at] = sum;
	}
	for (int at = 0; at < 16; ++at)
		now[at] = waves[16 + at];
	now[16] = 0;
	for (int at = 17; at < 48; ++at)
		now[at] = -waves[48 - at];
	for (int at = 48; at < 64; ++at)
		now[at] = -waves[at - 48];
	for (int at = 0; at < 32; at += skip) {
		float sum = 0;
		for (int moment = 0; moment < 8; ++moment) {
			sum += kept[(self->filter_at + moment * 128 + at) & 1023] * made.shape[moment * 64 + at];
			sum += kept[(self->filter_at + moment * 128 + 96 + at) & 1023] * made.shape[moment * 64 + 32 + at];
		}
		out[at / skip * step] = rounded(sum);
	}
}

static void sound(layer3 *self, int channel, const granule *of, int skip, SHORT *out, int step, int start)
{
	float times[32][18], bands[32];
	for (int band = 0; band < 32; ++band)
		turn_band(of->values + band * 18, of->mixed && band < 2 ? 0 : of->kind, self->overlap[channel][band], times[band]);
	for (int moment = 0; moment < 18; ++moment) {
		for (int band = 0; band < 32; ++band)
			bands[band] = band & moment & 1 ? -times[band][moment] : times[band][moment];
		self->filter_at = (start - (moment + 1) * 64) & 1023;
		filter(self, channel, bands, skip, out + moment * 32 / skip * step, step);
	}
}

/* ---- frames ---- */

void layer3_decode(layer3 *self, const layer3_frame *about, const BYTE *frame, int skip, SHORT *out)
{
	static const BYTE side_sizes[2][2] = {{17, 32}, {9, 17}};
	const int channels = about->channels, side_size = side_sizes[about->halved != 0][channels - 1], start = 4 + (about->checked ? 2 : 0) + side_size, granules = about->halved ? 1 : 2;
	granule all[2][2];
	int kept[2] = {0};
	BOOL good = about->size > (DWORD)start;
	memset(all, 0, sizeof all);
	memset(out, 0, about->count / skip * channels * sizeof *out);
	if (!good)
		return;
	bits side = {frame + start - side_size, 0, side_size * 8};
	const int borrowed = take(&side, about->halved ? 8 : 9);
	take(&side, about->halved ? channels : channels == 1 ? 5 : 3);
	for (int channel = 0; channel < channels && !about->halved; ++channel)
		kept[channel] = take(&side, 4);
	for (int part = 0; part < granules; ++part)
		for (int channel = 0; channel < channels; ++channel)
			good &= read_side(&side, about, &all[part][channel]);
	/* The bits of this frame go behind those that are left; a frame may begin in the ones before it. */
	const int fresh = (int)about->size - start;
	if (self->lent_size > LAYER3_LENT) {
		memmove(self->lent, self->lent + self->lent_size - LAYER3_LENT, LAYER3_LENT);
		self->lent_size = LAYER3_LENT;
	}
	good &= borrowed <= self->lent_size;
	bits from = {self->lent, max(self->lent_size - borrowed, 0) * 8, (self->lent_size + fresh) * 8};
	memcpy(self->lent + self->lent_size, frame + start, fresh);
	self->lent_size += fresh;
	for (int part = 0; part < granules; ++part) {
		for (int channel = 0; channel < channels; ++channel) {
			granule *const now = &all[part][channel];
			const int end = from.at + now->size;
			if (!good || end > from.end) {
				good = FALSE;
				memset(now->values, 0, sizeof now->values);
				continue;
			}
			if (about->halved)
				read_later_factors(&from, about, now, about->intensity && channel);
			else
				read_factors(&from, about, now, part ? &all[0][channel] : NULL, kept[channel]);
			read_values(&from, now, end);
			from.at = end;
			scale(about, now);
		}
		if (channels == 2 && good)
			join(about, &all[part][0], &all[part][1]);
		const int filter_start = self->filter_at;
		for (int channel = 0; channel < channels; ++channel) {
			granule *const now = &all[part][channel];
			if (now->kind == 2)
				reorder(about, now);
			smooth(now);
			sound(self, channel, now, skip, out + part * 576 / skip * channels + channel, channels, filter_start);
		}
	}
}
