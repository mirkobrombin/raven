/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the formats of the host's media calls as media types. */
#pragma once

#include "mfplat.h"
#include "../../nt/raven_media.h"

/* The type of a stream as the file has it. */
HRESULT stored_type(const RavenMediaStreamAbout *about, const BYTE *extra, IMFMediaType **out);
/* What to ask the host for so that a stream gets a type, and that type with all of its members. */
HRESULT decoded_type(const RavenMediaStreamAbout *about, IMFMediaType *wanted, RavenMediaChoice *choice, IMFMediaType **whole);
/* What a type a program gives says, for the host; FALSE for a format the host does not know. */
BOOL about_type(IMFMediaType *type, RavenMediaStreamAbout *about);
