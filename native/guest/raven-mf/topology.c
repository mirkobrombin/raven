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

/* Each end holds the other until they are disconnected, or one of them leaves its topology. */
static HRESULT connect(node *from, DWORD output, node *to, DWORD input)
{
	HRESULT status;
	if (from->kind == MF_TOPOLOGY_OUTPUT_NODE || to->kind == MF_TOPOLOGY_SOURCESTREAM_NODE)
		return E_FAIL;
	if (FAILED(status = need_port(&from->outputs, output)) || FAILED(status = need_port(&to->inputs, input)))
		return status;
	disconnect_output(from, output);
	if (to->inputs.ports[input].other)
		disconnect_output(to->inputs.ports[input].other, to->inputs.ports[input].place);
	from->outputs.ports[output].other = to;
	from->outputs.ports[output].place = input;
	to->inputs.ports[input].other = from;
	to->inputs.ports[input].place = output;
	IMFTopologyNode_AddRef(&from->face);
	IMFTopologyNode_AddRef(&to->face);
	return S_OK;
}

static void disconnect_all(node *self)
{
	DWORD index;
	IMFTopologyNode_AddRef(&self->face);
	for (index = 0; index < self->outputs.count; ++index)
		disconnect_output(self, index);
	for (index = 0; index < self->inputs.count; ++index)
		if (self->inputs.ports[index].other)
			disconnect_output(self->inputs.ports[index].other, self->inputs.ports[index].place);
	IMFTopologyNode_Release(&self->face);
}

static void free_ports(port_list *list)
{
	while (list->count)
		if (list->ports[--list->count].type)
			IMFMediaType_Release(list->ports[list->count].type);
	LocalFree(list->ports);
	list->ports = NULL;
}

/* ---- nodes ---- */

FORWARD_ATTRIBUTES(node, IMFTopologyNode, node)

static HRESULT WINAPI node_query(IMFTopologyNode *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same(iid, &IID_IUnknown) && !same(iid, &IID_IMFAttributes) && !same(iid, &IID_IMFTopologyNode))
		return E_NOINTERFACE;
	*out = self;
	IMFTopologyNode_AddRef(self);
	return S_OK;
}

static ULONG WINAPI node_reference(IMFTopologyNode *self) { return (ULONG)InterlockedIncrement(&((node *)self)->references); }

static ULONG WINAPI node_release(IMFTopologyNode *self)
{
	node *const item = (node *)self;
	const LONG left = InterlockedDecrement(&item->references);
	if (left)
		return (ULONG)left;
	/* It has no connections: they would hold it. */
	free_ports(&item->inputs);
	free_ports(&item->outputs);
	if (item->object)
		IUnknown_Release(item->object);
	if (item->attributes)
		IMFAttributes_Release(item->attributes);
	LocalFree(item);
	return 0;
}

static HRESULT WINAPI node_set_object(IMFTopologyNode *self, IUnknown *object)
{
	node *const item = (node *)self;
	IUnknown *before;
	if (object)
		IUnknown_AddRef(object);
	EnterCriticalSection(&lock);
	before = item->object;
	item->object = object;
	LeaveCriticalSection(&lock);
	if (before)
		IUnknown_Release(before);
	return S_OK;
}

static HRESULT WINAPI node_get_object(IMFTopologyNode *self, IUnknown **out)
{
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&lock);
	if ((*out = ((node *)self)->object))
		IUnknown_AddRef(*out);
	return leave(*out ? S_OK : E_FAIL);
}

static HRESULT WINAPI node_get_kind(IMFTopologyNode *self, MF_TOPOLOGY_TYPE *out)
{
	if (!out)
		return E_POINTER;
	*out = ((node *)self)->kind;
	return S_OK;
}

static HRESULT WINAPI node_get_id(IMFTopologyNode *self, TOPOID *out)
{
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&lock);
	*out = ((node *)self)->id;
	return leave(S_OK);
}

static HRESULT WINAPI node_set_id(IMFTopologyNode *self, TOPOID id)
{
	EnterCriticalSection(&lock);
	((node *)self)->id = id;
	return leave(S_OK);
}

static HRESULT count_ports(const port_list *list, DWORD *out)
{
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&lock);
	*out = list->count;
	return leave(S_OK);
}

static HRESULT WINAPI node_input_count(IMFTopologyNode *self, DWORD *out) { return count_ports(&((node *)self)->inputs, out); }
static HRESULT WINAPI node_output_count(IMFTopologyNode *self, DWORD *out) { return count_ports(&((node *)self)->outputs, out); }

static IMFTopologyNodeVtbl node_table;

static HRESULT WINAPI node_connect(IMFTopologyNode *self, DWORD output, IMFTopologyNode *to, DWORD input)
{
	if (!to || to->lpVtbl != &node_table)
		return E_INVALIDARG;
	EnterCriticalSection(&lock);
	return leave(connect((node *)self, output, (node *)to, input));
}

static HRESULT WINAPI node_disconnect(IMFTopologyNode *self, DWORD output)
{
	EnterCriticalSection(&lock);
	return leave(disconnect_output((node *)self, output));
}

static HRESULT other_end(const port_list *list, DWORD index, IMFTopologyNode **out, DWORD *place)
{
	const port *end;
	if (!out || !place)
		return E_POINTER;
	*out = NULL;
	*place = 0;
	EnterCriticalSection(&lock);
	if (index >= list->count)
		return leave(E_INVALIDARG);
	end = &list->ports[index];
	if (!end->other)
		return leave(MF_E_NOT_FOUND);
	*out = &end->other->face;
	*place = end->place;
	IMFTopologyNode_AddRef(*out);
	return leave(S_OK);
}

static HRESULT WINAPI node_get_input(IMFTopologyNode *self, DWORD index, IMFTopologyNode **out, DWORD *place) { return other_end(&((node *)self)->inputs, index, out, place); }
static HRESULT WINAPI node_get_output(IMFTopologyNode *self, DWORD index, IMFTopologyNode **out, DWORD *place) { return other_end(&((node *)self)->outputs, index, out, place); }
