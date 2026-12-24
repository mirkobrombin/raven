/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: topologies, which say how media goes from its sources through transforms to where it is shown. */
#include "mf.h"

typedef struct node node;

/* One input or output of a node: the node at its other end, with the place there, and the type it should have. */
typedef struct {
	node *other;
	DWORD place;
	IMFMediaType *type;
} port;

typedef struct {
	port *ports;
	DWORD count;
} port_list;

struct node {
	IMFTopologyNode face;
	LONG references;
	IMFAttributes *attributes;
	MF_TOPOLOGY_TYPE kind;
	TOPOID id;
	IUnknown *object;
	port_list inputs, outputs;
};

typedef struct {
	IMFTopology face;
	LONG references;
	IMFAttributes *attributes;
	TOPOID id;
	node **nodes;
	WORD count;
} topology;

/* One lock for all nodes and topologies, as a connection changes two nodes at once. */
static CRITICAL_SECTION lock;
static LONG64 last_topology, last_node;

void start_topologies(void) { InitializeCriticalSection(&lock); }
void end_topologies(void) { DeleteCriticalSection(&lock); }

static HRESULT leave(HRESULT status)
{
	LeaveCriticalSection(&lock);
	return status;
}

/* ---- the ports of a node ---- */

static HRESULT need_port(port_list *list, DWORD index)
{
	port *ports;
	if (index < list->count)
		return S_OK;
	if (index >= MAXLONG / sizeof *ports || !(ports = LocalAlloc(LPTR, (index + 1) * sizeof *ports)))
		return E_OUTOFMEMORY;
	if (list->count)
		memcpy(ports, list->ports, list->count * sizeof *ports);
	LocalFree(list->ports);
	list->ports = ports;
	list->count = index + 1;
	return S_OK;
}

static HRESULT disconnect_output(node *from, DWORD index)
{
	port *const output = index < from->outputs.count ? &from->outputs.ports[index] : NULL;
	node *to;
	if (!output)
		return E_INVALIDARG;
	if (!(to = output->other))
		return MF_E_NOT_FOUND;
	to->inputs.ports[output->place].other = NULL;
	output->other = NULL;
	IMFTopologyNode_Release(&to->face);
	IMFTopologyNode_Release(&from->face);
	return S_OK;
}
