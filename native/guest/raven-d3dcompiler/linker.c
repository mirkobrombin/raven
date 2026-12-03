/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Shader linking: ID3D11Module, ID3D11ModuleInstance, ID3D11FunctionLinkingGraph and ID3D11Linker.
 *
 * The objects only keep what they are given: a module its library's bytes, an instance its namespace and bindings, a graph its
 * signatures, calls and passed values, already written the way the runtime reads them. Link sends all of it to the runtime, which reads
 * the libraries and puts the program together (native/shader/link.cpp). */
#include "component.h"

/* A growing list of words and texts, and how many items it holds. */
typedef struct {
	request bytes;
	UINT count;
} list;

static void list_free(list *items)
{
	FREE(items->bytes.data);
	memset(items, 0, sizeof(*items));
}

static void put_list(request *out, const list *items)
{
	put_word(out, items->count);
	put(out, items->bytes.data, items->bytes.size);
	if (items->bytes.failed)
		out->failed = TRUE;
}

static char *copy_text(const char *text)
{
	const size_t length = text ? length_of(text) : 0;
	char *copy = ALLOC(length + 1);
	if (copy && length)
		memcpy(copy, text, length);
	return copy;
}

/* Modules: the library's bytes follow the object. */

typedef struct {
	ID3D11Module iface;
	LONG refs;
	SIZE_T size;
	BYTE *data;
} module;

typedef struct {
	ID3D11ModuleInstance iface;
	LONG refs;
	/* The library the instance binds, held; none for the instance of a graph. */
	module *library;
	char *space;
	list buffers, resources, samplers;
	/* A graph's instance: the graph as it was when the instance was made. */
	request graph;
	BOOL from_graph;
} module_instance;
