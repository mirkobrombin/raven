/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the filters that copy a stream, pack pictures, make an AVI file of streams and write it, and the builder of graphs with them. */
#pragma once

#include "../raven-quartz/classes.h"

HRESULT new_builder(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
HRESULT new_tee(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
HRESULT new_writer(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
HRESULT new_mixer(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
HRESULT new_compressor(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
