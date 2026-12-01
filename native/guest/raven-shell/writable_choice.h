/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A private interface of Raven's file dialog: the pickers of the Windows Runtime ask with it that the files chosen to open be the
 * app's to change as well as to read, as Windows gives a file picked with FileOpenPicker. Its one method after IUnknown's takes no
 * argument and returns S_OK. */
#pragma once
#include <windows.h>

static const GUID iid_raven_writable_choice = {0x8afe945a, 0x412c, 0x4b6e, {0x8f, 0x68, 0x56, 0xeb, 0x97, 0x42, 0xd8, 0x22}};
