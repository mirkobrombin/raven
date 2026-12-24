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

static HRESULT set_type(port_list *list, DWORD index, IMFMediaType *type)
{
	IMFMediaType *before;
	HRESULT status;
	EnterCriticalSection(&lock);
	if (FAILED(status = need_port(list, index)))
		return leave(status);
	before = list->ports[index].type;
	if ((list->ports[index].type = type))
		IMFMediaType_AddRef(type);
	LeaveCriticalSection(&lock);
	if (before)
		IMFMediaType_Release(before);
	return S_OK;
}

static HRESULT get_type(const port_list *list, DWORD index, IMFMediaType **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&lock);
	if (index >= list->count)
		return leave(E_INVALIDARG);
	if ((*out = list->ports[index].type))
		IMFMediaType_AddRef(*out);
	return leave(*out ? S_OK : E_FAIL);
}

static HRESULT WINAPI node_set_output_type(IMFTopologyNode *self, DWORD index, IMFMediaType *type)
{
	node *const item = (node *)self;
	return item->kind == MF_TOPOLOGY_OUTPUT_NODE ? E_NOTIMPL : item->kind == MF_TOPOLOGY_SOURCESTREAM_NODE && index ? E_INVALIDARG : set_type(&item->outputs, index, type);
}

static HRESULT WINAPI node_get_output_type(IMFTopologyNode *self, DWORD index, IMFMediaType **out) { return get_type(&((node *)self)->outputs, index, out); }

static HRESULT WINAPI node_set_input_type(IMFTopologyNode *self, DWORD index, IMFMediaType *type)
{
	node *const item = (node *)self;
	return item->kind == MF_TOPOLOGY_SOURCESTREAM_NODE ? E_NOTIMPL : item->kind != MF_TOPOLOGY_TRANSFORM_NODE && index ? E_INVALIDARG : set_type(&item->inputs, index, type);
}

static HRESULT WINAPI node_get_input_type(IMFTopologyNode *self, DWORD index, IMFMediaType **out) { return get_type(&((node *)self)->inputs, index, out); }

static HRESULT copy_types(port_list *to, const port_list *from)
{
	DWORD index;
	HRESULT status = S_OK;
	for (index = 0; SUCCEEDED(status) && index < from->count; ++index)
		status = set_type(to, index, from->ports[index].type);
	return status;
}

/* All but the connections. */
static HRESULT copy_node(node *to, node *from)
{
	HRESULT status;
	if (to->kind != from->kind)
		return MF_E_INVALIDREQUEST;
	node_set_object(&to->face, from->object);
	to->id = from->id;
	if (SUCCEEDED(status = copy_types(&to->inputs, &from->inputs)) && SUCCEEDED(status = copy_types(&to->outputs, &from->outputs)))
		status = IMFAttributes_CopyAllItems(from->attributes, to->attributes);
	return status;
}

static HRESULT WINAPI node_clone(IMFTopologyNode *self, IMFTopologyNode *from)
{
	if (!from || from->lpVtbl != &node_table)
		return E_INVALIDARG;
	EnterCriticalSection(&lock);
	return leave(copy_node((node *)self, (node *)from));
}

static IMFTopologyNodeVtbl node_table = {
	node_query, node_reference, node_release, ATTRIBUTE_METHODS(node), node_set_object, node_get_object, node_get_kind, node_get_id, node_set_id, node_input_count,
	node_output_count, node_connect, node_disconnect, node_get_input, node_get_output, node_set_output_type, node_get_output_type, node_set_input_type,
	node_get_input_type, node_clone
};

/* What tells this process's nodes and topologies from another's, and from each other. */
static TOPOID new_id(LONG64 *last) { return ((TOPOID)GetCurrentProcessId() << 32) | (TOPOID)(DWORD)InterlockedIncrement64(last); }

EXPORT HRESULT WINAPI MFCreateTopologyNode(MF_TOPOLOGY_TYPE kind, IMFTopologyNode **out)
{
	node *item;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(item = LocalAlloc(LPTR, sizeof *item)))
		return E_OUTOFMEMORY;
	item->face.lpVtbl = &node_table;
	item->references = 1;
	item->kind = kind;
	item->id = new_id(&last_node);
	if (FAILED(status = MFCreateAttributes(&item->attributes, 0))) {
		LocalFree(item);
		return status;
	}
	*out = &item->face;
	return S_OK;
}

/* ---- topologies ---- */

FORWARD_ATTRIBUTES(topology, IMFTopology, topology)

static HRESULT WINAPI topology_query(IMFTopology *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same(iid, &IID_IUnknown) && !same(iid, &IID_IMFAttributes) && !same(iid, &IID_IMFTopology))
		return E_NOINTERFACE;
	*out = self;
	IMFTopology_AddRef(self);
	return S_OK;
}

static ULONG WINAPI topology_reference(IMFTopology *self) { return (ULONG)InterlockedIncrement(&((topology *)self)->references); }

static node *node_of(const topology *graph, TOPOID id)
{
	WORD index;
	for (index = 0; index < graph->count; ++index)
		if (graph->nodes[index]->id == id)
			return graph->nodes[index];
	return NULL;
}

static HRESULT WINAPI topology_clear(IMFTopology *self)
{
	topology *const graph = (topology *)self;
	EnterCriticalSection(&lock);
	while (graph->count) {
		node *const item = graph->nodes[--graph->count];
		disconnect_all(item);
		IMFTopologyNode_Release(&item->face);
	}
	LocalFree(graph->nodes);
	graph->nodes = NULL;
	return leave(S_OK);
}

static ULONG WINAPI topology_release(IMFTopology *self)
{
	topology *const graph = (topology *)self;
	const LONG left = InterlockedDecrement(&graph->references);
	if (left)
		return (ULONG)left;
	topology_clear(self);
	if (graph->attributes)
		IMFAttributes_Release(graph->attributes);
	LocalFree(graph);
	return 0;
}

static HRESULT WINAPI topology_get_id(IMFTopology *self, TOPOID *out)
{
	if (!out)
		return E_POINTER;
	*out = ((topology *)self)->id;
	return S_OK;
}

static HRESULT add_node(topology *graph, node *item)
{
	node **nodes;
	if (node_of(graph, item->id))
		return E_INVALIDARG;
	if (graph->count == MAXWORD || !(nodes = LocalAlloc(LPTR, (graph->count + 1) * sizeof *nodes)))
		return E_OUTOFMEMORY;
	if (graph->count)
		memcpy(nodes, graph->nodes, graph->count * sizeof *nodes);
	LocalFree(graph->nodes);
	graph->nodes = nodes;
	nodes[graph->count++] = item;
	IMFTopologyNode_AddRef(&item->face);
	return S_OK;
}

static HRESULT WINAPI topology_add(IMFTopology *self, IMFTopologyNode *item)
{
	if (!item)
		return E_POINTER;
	if (item->lpVtbl != &node_table)
		return E_INVALIDARG;
	EnterCriticalSection(&lock);
	return leave(add_node((topology *)self, (node *)item));
}

static HRESULT WINAPI topology_remove(IMFTopology *self, IMFTopologyNode *item)
{
	topology *const graph = (topology *)self;
	WORD index;
	EnterCriticalSection(&lock);
	for (index = 0; index < graph->count && &graph->nodes[index]->face != item; ++index)
		;
	if (index == graph->count)
		return leave(E_INVALIDARG);
	--graph->count;
	memmove(&graph->nodes[index], &graph->nodes[index + 1], (graph->count - index) * sizeof *graph->nodes);
	disconnect_all((node *)item);
	IMFTopologyNode_Release(item);
	return leave(S_OK);
}

static HRESULT WINAPI topology_node_count(IMFTopology *self, WORD *out)
{
	if (!out)
		return E_POINTER;
	EnterCriticalSection(&lock);
	*out = ((topology *)self)->count;
	return leave(S_OK);
}

static HRESULT WINAPI topology_node(IMFTopology *self, WORD index, IMFTopologyNode **out)
{
	topology *const graph = (topology *)self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&lock);
	if (index >= graph->count)
		return leave(MF_E_INVALIDINDEX);
	*out = &graph->nodes[index]->face;
	IMFTopologyNode_AddRef(*out);
	return leave(S_OK);
}

static HRESULT WINAPI topology_node_by_id(IMFTopology *self, TOPOID id, IMFTopologyNode **out)
{
	node *item;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&lock);
	if (!(item = node_of((topology *)self, id)))
		return leave(MF_E_NOT_FOUND);
	*out = &item->face;
	IMFTopologyNode_AddRef(*out);
	return leave(S_OK);
}

static HRESULT copy_topology(topology *to, const topology *from)
{
	HRESULT status = S_OK;
	DWORD output;
	WORD index;
	for (index = 0; SUCCEEDED(status) && index < from->count; ++index) {
		IMFTopologyNode *made;
		if (FAILED(status = MFCreateTopologyNode(from->nodes[index]->kind, &made)))
			break;
		if (SUCCEEDED(status = copy_node((node *)made, from->nodes[index])))
			status = add_node(to, (node *)made);
		IMFTopologyNode_Release(made);
	}
	for (index = 0; SUCCEEDED(status) && index < from->count; ++index) {
		const port_list *const outputs = &from->nodes[index]->outputs;
		for (output = 0; SUCCEEDED(status) && output < outputs->count; ++output) {
			node *const end = outputs->ports[output].other ? node_of(to, outputs->ports[output].other->id) : NULL;
			if (end)
				status = connect(to->nodes[index], output, end, outputs->ports[output].place);
		}
	}
	return SUCCEEDED(status) ? IMFAttributes_CopyAllItems(from->attributes, to->attributes) : status;
}

static IMFTopologyVtbl topology_table;

static HRESULT WINAPI topology_clone(IMFTopology *self, IMFTopology *from)
{
	if (!from || from->lpVtbl != &topology_table)
		return E_INVALIDARG;
	if (from == self)
		return S_OK;
	EnterCriticalSection(&lock);
	topology_clear(self);
	return leave(copy_topology((topology *)self, (topology *)from));
}

static HRESULT collect(const topology *graph, MF_TOPOLOGY_TYPE kind, IMFCollection **out)
{
	HRESULT status;
	WORD index;
	if (!out)
		return E_POINTER;
	if (FAILED(status = MFCreateCollection(out)))
		return status;
	EnterCriticalSection(&lock);
	for (index = 0; SUCCEEDED(status) && index < graph->count; ++index)
		if (graph->nodes[index]->kind == kind)
			status = IMFCollection_AddElement(*out, (IUnknown *)&graph->nodes[index]->face);
	LeaveCriticalSection(&lock);
	if (FAILED(status)) {
		IMFCollection_Release(*out);
		*out = NULL;
	}
	return status;
}

static HRESULT WINAPI topology_sources(IMFTopology *self, IMFCollection **out) { return collect((topology *)self, MF_TOPOLOGY_SOURCESTREAM_NODE, out); }
static HRESULT WINAPI topology_outputs(IMFTopology *self, IMFCollection **out) { return collect((topology *)self, MF_TOPOLOGY_OUTPUT_NODE, out); }

static IMFTopologyVtbl topology_table = {
	topology_query, topology_reference, topology_release, ATTRIBUTE_METHODS(topology), topology_get_id, topology_add, topology_remove, topology_node_count,
	topology_node, topology_clear, topology_clone, topology_node_by_id, topology_sources, topology_outputs
};

EXPORT HRESULT WINAPI MFCreateTopology(IMFTopology **out)
{
	topology *graph;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(graph = LocalAlloc(LPTR, sizeof *graph)))
		return E_OUTOFMEMORY;
	graph->face.lpVtbl = &topology_table;
	graph->references = 1;
	graph->id = new_id(&last_topology);
	if (FAILED(status = MFCreateAttributes(&graph->attributes, 0))) {
		LocalFree(graph);
		return status;
	}
	*out = &graph->face;
	return S_OK;
}
