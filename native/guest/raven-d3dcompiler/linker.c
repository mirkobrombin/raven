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

static const ID3D11ModuleVtbl module_vtbl;
static const ID3D11ModuleInstanceVtbl instance_vtbl;

static HRESULT STDMETHODCALLTYPE module_query(ID3D11Module *iface, REFIID riid, void **out)
{
	if (IsEqualGUID(riid, &IID_ID3D11Module) || IsEqualGUID(riid, &IID_IUnknown)) {
		*out = iface;
		iface->lpVtbl->AddRef(iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE module_add_ref(ID3D11Module *iface)
{
	return (ULONG)InterlockedIncrement(&((module *)iface)->refs);
}

static ULONG STDMETHODCALLTYPE module_release(ID3D11Module *iface)
{
	const LONG refs = InterlockedDecrement(&((module *)iface)->refs);
	if (!refs)
		FREE(iface);
	return (ULONG)refs;
}

static module_instance *new_instance(const char *space)
{
	module_instance *object = ALLOC(sizeof(module_instance));
	if (!object)
		return NULL;
	object->iface.lpVtbl = (ID3D11ModuleInstanceVtbl *)&instance_vtbl;
	object->refs = 1;
	if (!(object->space = copy_text(space))) {
		FREE(object);
		return NULL;
	}
	return object;
}

static HRESULT STDMETHODCALLTYPE module_create_instance(ID3D11Module *iface, const char *space, ID3D11ModuleInstance **out)
{
	module_instance *object;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!(object = new_instance(space)))
		return E_OUTOFMEMORY;
	object->library = (module *)iface;
	iface->lpVtbl->AddRef(iface);
	*out = &object->iface;
	return S_OK;
}

static const ID3D11ModuleVtbl module_vtbl = {module_query, module_add_ref, module_release, module_create_instance};

EXPORT HRESULT WINAPI D3DLoadModule(const void *data, SIZE_T size, ID3D11Module **out)
{
	request asked = {0};
	UINT status, handle;
	module *object;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!data || size < 32 || size > 0xffffffffu)
		return E_INVALIDARG;
	put_word(&asked, MODE_LIBRARY);
	put_bytes(&asked, data, size);
	handle = send(&asked, &status, NULL);
	if (handle)
		RavenShaderRelease(handle);
	if (!handle || status != DONE)
		return E_INVALIDARG;
	if (!(object = ALLOC(sizeof(module) + size)))
		return E_OUTOFMEMORY;
	object->iface.lpVtbl = (ID3D11ModuleVtbl *)&module_vtbl;
	object->refs = 1;
	object->size = size;
	object->data = (BYTE *)(object + 1);
	memcpy(object->data, data, size);
	*out = &object->iface;
	return S_OK;
}

/* Module instances. */

static HRESULT STDMETHODCALLTYPE instance_query(ID3D11ModuleInstance *iface, REFIID riid, void **out)
{
	if (IsEqualGUID(riid, &IID_ID3D11ModuleInstance) || IsEqualGUID(riid, &IID_IUnknown)) {
		*out = iface;
		iface->lpVtbl->AddRef(iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE instance_add_ref(ID3D11ModuleInstance *iface)
{
	return (ULONG)InterlockedIncrement(&((module_instance *)iface)->refs);
}

static ULONG STDMETHODCALLTYPE instance_release(ID3D11ModuleInstance *iface)
{
	module_instance *object = (module_instance *)iface;
	const LONG refs = InterlockedDecrement(&object->refs);
	if (!refs) {
		if (object->library)
			object->library->iface.lpVtbl->Release(&object->library->iface);
		list_free(&object->buffers);
		list_free(&object->resources);
		list_free(&object->samplers);
		FREE(object->graph.data);
		FREE(object->space);
		FREE(object);
	}
	return (ULONG)refs;
}

/* A binding: the library's slot or the name it gives it, the program's slot, how many slots and the constant buffer's byte offset. */
static HRESULT bind(ID3D11ModuleInstance *iface, list *items, UINT source, const char *name, UINT destination, UINT count, UINT offset)
{
	module_instance *object = (module_instance *)iface;
	if (!object->library || (name && !*name) || !count)
		return E_INVALIDARG;
	put_word(&items->bytes, name ? 0 : source);
	put_text(&items->bytes, name ? name : "");
	put_word(&items->bytes, destination);
	put_word(&items->bytes, count);
	put_word(&items->bytes, offset);
	if (items->bytes.failed)
		return E_OUTOFMEMORY;
	++items->count;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE instance_bind_buffer(ID3D11ModuleInstance *iface, UINT source, UINT destination, UINT offset)
{
	return bind(iface, &((module_instance *)iface)->buffers, source, NULL, destination, 1, offset);
}

static HRESULT STDMETHODCALLTYPE instance_bind_buffer_name(ID3D11ModuleInstance *iface, const char *name, UINT destination, UINT offset)
{
	return name ? bind(iface, &((module_instance *)iface)->buffers, 0, name, destination, 1, offset) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE instance_bind_resource(ID3D11ModuleInstance *iface, UINT source, UINT destination, UINT count)
{
	return bind(iface, &((module_instance *)iface)->resources, source, NULL, destination, count, 0);
}

static HRESULT STDMETHODCALLTYPE instance_bind_resource_name(ID3D11ModuleInstance *iface, const char *name, UINT destination, UINT count)
{
	return name ? bind(iface, &((module_instance *)iface)->resources, 0, name, destination, count, 0) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE instance_bind_sampler(ID3D11ModuleInstance *iface, UINT source, UINT destination, UINT count)
{
	return bind(iface, &((module_instance *)iface)->samplers, source, NULL, destination, count, 0);
}

static HRESULT STDMETHODCALLTYPE instance_bind_sampler_name(ID3D11ModuleInstance *iface, const char *name, UINT destination, UINT count)
{
	return name ? bind(iface, &((module_instance *)iface)->samplers, 0, name, destination, count, 0) : E_INVALIDARG;
}

/* Unordered access views are written only by compute and pixel shaders of shader model 5, which the linker does not make. */
static HRESULT STDMETHODCALLTYPE instance_bind_view(ID3D11ModuleInstance *iface, UINT source, UINT destination, UINT count)
{
	return unimplemented("ID3D11ModuleInstance::BindUnorderedAccessView");
}

static HRESULT STDMETHODCALLTYPE instance_bind_view_name(ID3D11ModuleInstance *iface, const char *name, UINT destination, UINT count)
{
	return unimplemented("ID3D11ModuleInstance::BindUnorderedAccessViewByName");
}

static const ID3D11ModuleInstanceVtbl instance_vtbl = {instance_query, instance_add_ref, instance_release, instance_bind_buffer,
	instance_bind_buffer_name, instance_bind_resource, instance_bind_resource_name, instance_bind_sampler, instance_bind_sampler_name,
	instance_bind_view, instance_bind_view_name, instance_bind_view, instance_bind_view_name};

/* Function linking graphs. Nodes name their graph by a number, so a node kept after its graph names nothing. */

typedef struct {
	ID3D11LinkingNode iface;
	LONG refs;
	LONG graph;
	INT index;
} node;

typedef struct {
	ID3D11FunctionLinkingGraph iface;
	LONG refs;
	LONG id;
	BOOL has_inputs, has_outputs;
	list inputs, outputs, calls, passes;
	char *error;
} graph;

static LONG graphs_made;

static HRESULT STDMETHODCALLTYPE node_query(ID3D11LinkingNode *iface, REFIID riid, void **out)
{
	if (IsEqualGUID(riid, &IID_ID3D11LinkingNode) || IsEqualGUID(riid, &IID_IUnknown)) {
		*out = iface;
		iface->lpVtbl->AddRef(iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE node_add_ref(ID3D11LinkingNode *iface)
{
	return (ULONG)InterlockedIncrement(&((node *)iface)->refs);
}

static ULONG STDMETHODCALLTYPE node_release(ID3D11LinkingNode *iface)
{
	const LONG refs = InterlockedDecrement(&((node *)iface)->refs);
	if (!refs)
		FREE(iface);
	return (ULONG)refs;
}

static const ID3D11LinkingNodeVtbl node_vtbl = {node_query, node_add_ref, node_release};

/* Nodes are numbered as the runtime numbers them: 0 the input signature, 1 the output signature, 2 on the calls. */
static HRESULT new_node(graph *owner, INT index, ID3D11LinkingNode **out)
{
	node *object = ALLOC(sizeof(node));
	if (!object)
		return E_OUTOFMEMORY;
	object->iface.lpVtbl = (ID3D11LinkingNodeVtbl *)&node_vtbl;
	object->refs = 1;
	object->graph = owner->id;
	object->index = index;
	*out = &object->iface;
	return S_OK;
}

static HRESULT fail(graph *object, HRESULT result, const char *message)
{
	FREE(object->error);
	object->error = copy_text(message);
	return result;
}

static HRESULT STDMETHODCALLTYPE graph_query(ID3D11FunctionLinkingGraph *iface, REFIID riid, void **out)
{
	if (IsEqualGUID(riid, &IID_ID3D11FunctionLinkingGraph) || IsEqualGUID(riid, &IID_IUnknown)) {
		*out = iface;
		iface->lpVtbl->AddRef(iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE graph_add_ref(ID3D11FunctionLinkingGraph *iface)
{
	return (ULONG)InterlockedIncrement(&((graph *)iface)->refs);
}

static ULONG STDMETHODCALLTYPE graph_release(ID3D11FunctionLinkingGraph *iface)
{
	graph *object = (graph *)iface;
	const LONG refs = InterlockedDecrement(&object->refs);
	if (!refs) {
		list_free(&object->inputs);
		list_free(&object->outputs);
		list_free(&object->calls);
		list_free(&object->passes);
		FREE(object->error);
		FREE(object);
	}
	return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE graph_create_instance(ID3D11FunctionLinkingGraph *iface, ID3D11ModuleInstance **out, ID3DBlob **errors)
{
	graph *object = (graph *)iface;
	module_instance *made;
	if (errors)
		*errors = NULL;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!object->has_inputs || !object->has_outputs)
		return fail(object, E_FAIL, "error: the graph needs both its input and its output signature\n");
	if (!(made = new_instance("")))
		return E_OUTOFMEMORY;
	made->from_graph = TRUE;
	put_list(&made->graph, &object->inputs);
	put_list(&made->graph, &object->outputs);
	put_list(&made->graph, &object->calls);
	put_list(&made->graph, &object->passes);
	if (made->graph.failed) {
		made->iface.lpVtbl->Release(&made->iface);
		return E_OUTOFMEMORY;
	}
	*out = &made->iface;
	return S_OK;
}

static HRESULT set_signature(graph *object, list *items, BOOL *set, INT index, const D3D11_PARAMETER_DESC *parameters, UINT count,
	ID3D11LinkingNode **out)
{
	UINT at;
	if (!out || (count && !parameters))
		return E_INVALIDARG;
	*out = NULL;
	if (*set)
		return fail(object, E_FAIL, "error: a graph's signature is set once\n");
	for (at = 0; at < count; ++at) {
		const D3D11_PARAMETER_DESC *parameter = &parameters[at];
		put_text(&items->bytes, parameter->Name);
		put_text(&items->bytes, parameter->SemanticName);
		put_word(&items->bytes, parameter->Type);
		put_word(&items->bytes, parameter->Class);
		put_word(&items->bytes, parameter->Rows);
		put_word(&items->bytes, parameter->Columns);
		put_word(&items->bytes, parameter->InterpolationMode);
		put_word(&items->bytes, parameter->Flags);
		put_word(&items->bytes, parameter->FirstInRegister);
		put_word(&items->bytes, parameter->FirstInComponent);
		put_word(&items->bytes, parameter->FirstOutRegister);
		put_word(&items->bytes, parameter->FirstOutComponent);
	}
	if (items->bytes.failed)
		return E_OUTOFMEMORY;
	items->count = count;
	*set = TRUE;
	return new_node(object, index, out);
}

static HRESULT STDMETHODCALLTYPE graph_set_inputs(ID3D11FunctionLinkingGraph *iface, const D3D11_PARAMETER_DESC *parameters, UINT count,
	ID3D11LinkingNode **out)
{
	graph *object = (graph *)iface;
	return set_signature(object, &object->inputs, &object->has_inputs, 0, parameters, count, out);
}

static HRESULT STDMETHODCALLTYPE graph_set_outputs(ID3D11FunctionLinkingGraph *iface, const D3D11_PARAMETER_DESC *parameters, UINT count,
	ID3D11LinkingNode **out)
{
	graph *object = (graph *)iface;
	return set_signature(object, &object->outputs, &object->has_outputs, 1, parameters, count, out);
}

/* The function is found at link time, in the library of the instance used with this namespace. */
static HRESULT STDMETHODCALLTYPE graph_call(ID3D11FunctionLinkingGraph *iface, const char *space, ID3D11Module *prototype, const char *name,
	ID3D11LinkingNode **out)
{
	graph *object = (graph *)iface;
	if (!out || !name || !*name)
		return E_INVALIDARG;
	*out = NULL;
	put_text(&object->calls.bytes, space ? space : "");
	put_text(&object->calls.bytes, name);
	if (object->calls.bytes.failed)
		return E_OUTOFMEMORY;
	++object->calls.count;
	return new_node(object, (INT)object->calls.count + 1, out);
}

static HRESULT STDMETHODCALLTYPE graph_pass_swizzled(ID3D11FunctionLinkingGraph *iface, ID3D11LinkingNode *source, INT source_parameter,
	const char *source_swizzle, ID3D11LinkingNode *destination, INT destination_parameter, const char *destination_swizzle)
{
	graph *object = (graph *)iface;
	const node *from = (const node *)source, *to = (const node *)destination;
	if (!from || !to || from->iface.lpVtbl != &node_vtbl || to->iface.lpVtbl != &node_vtbl || from->graph != object->id ||
		to->graph != object->id)
		return fail(object, E_INVALIDARG, "error: a value is passed between nodes of another graph\n");
	put_word(&object->passes.bytes, (UINT)from->index);
	put_word(&object->passes.bytes, (UINT)source_parameter);
	put_text(&object->passes.bytes, source_swizzle);
	put_word(&object->passes.bytes, (UINT)to->index);
	put_word(&object->passes.bytes, (UINT)destination_parameter);
	put_text(&object->passes.bytes, destination_swizzle);
	if (object->passes.bytes.failed)
		return E_OUTOFMEMORY;
	++object->passes.count;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE graph_pass(ID3D11FunctionLinkingGraph *iface, ID3D11LinkingNode *source, INT source_parameter,
	ID3D11LinkingNode *destination, INT destination_parameter)
{
	return graph_pass_swizzled(iface, source, source_parameter, NULL, destination, destination_parameter, NULL);
}

static HRESULT STDMETHODCALLTYPE graph_last_error(ID3D11FunctionLinkingGraph *iface, ID3DBlob **out)
{
	graph *object = (graph *)iface;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return object->error ? text_blob(object->error, length_of(object->error), out) : S_OK;
}

static HRESULT STDMETHODCALLTYPE graph_generate_hlsl(ID3D11FunctionLinkingGraph *iface, UINT flags, ID3DBlob **out)
{
	if (out)
		*out = NULL;
	return unimplemented("ID3D11FunctionLinkingGraph::GenerateHlsl");
}

static const ID3D11FunctionLinkingGraphVtbl graph_vtbl = {graph_query, graph_add_ref, graph_release, graph_create_instance,
	graph_set_inputs, graph_set_outputs, graph_call, graph_pass, graph_pass_swizzled, graph_last_error, graph_generate_hlsl};

EXPORT HRESULT WINAPI D3DCreateFunctionLinkingGraph(UINT flags, ID3D11FunctionLinkingGraph **out)
{
	graph *object;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!(object = ALLOC(sizeof(graph))))
		return E_OUTOFMEMORY;
	object->iface.lpVtbl = (ID3D11FunctionLinkingGraphVtbl *)&graph_vtbl;
	object->refs = 1;
	object->id = InterlockedIncrement(&graphs_made);
	*out = &object->iface;
	return S_OK;
}

/* Linkers: the instances of libraries used, each held. */

typedef struct {
	ID3D11Linker iface;
	LONG refs;
	module_instance **used;
	UINT count;
} linker;

static HRESULT STDMETHODCALLTYPE linker_query(ID3D11Linker *iface, REFIID riid, void **out)
{
	if (IsEqualGUID(riid, &IID_ID3D11Linker) || IsEqualGUID(riid, &IID_IUnknown)) {
		*out = iface;
		iface->lpVtbl->AddRef(iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE linker_add_ref(ID3D11Linker *iface)
{
	return (ULONG)InterlockedIncrement(&((linker *)iface)->refs);
}

static ULONG STDMETHODCALLTYPE linker_release(ID3D11Linker *iface)
{
	linker *object = (linker *)iface;
	const LONG refs = InterlockedDecrement(&object->refs);
	UINT at;
	if (!refs) {
		for (at = 0; at < object->count; ++at)
			object->used[at]->iface.lpVtbl->Release(&object->used[at]->iface);
		FREE(object->used);
		FREE(object);
	}
	return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE linker_link(ID3D11Linker *iface, ID3D11ModuleInstance *entry, const char *entry_name, const char *target,
	UINT flags, ID3DBlob **shader, ID3DBlob **errors)
{
	linker *object = (linker *)iface;
	const module_instance *program = (const module_instance *)entry;
	request asked = {0};
	UINT status, handle, at;
	HRESULT result;
	if (shader)
		*shader = NULL;
	if (errors)
		*errors = NULL;
	if (!entry || !target || !shader || entry->lpVtbl != &instance_vtbl)
		return E_INVALIDARG;
	if (!program->from_graph)
		return unimplemented("ID3D11Linker::Link of a library function as the entry point");
	put_word(&asked, MODE_LINK);
	put_text(&asked, target);
	put_word(&asked, object->count);
	for (at = 0; at < object->count; ++at) {
		const module_instance *used = object->used[at];
		put_bytes(&asked, used->library->data, used->library->size);
		put_text(&asked, used->space);
		put_list(&asked, &used->buffers);
		put_list(&asked, &used->resources);
		put_list(&asked, &used->samplers);
	}
	put(&asked, program->graph.data, program->graph.size);
	handle = send(&asked, &status, NULL);
	if (!handle)
		return E_OUTOFMEMORY;
	if (status == DONE)
		result = answer_part(handle, PART_CODE, FALSE, shader);
	else {
		result = E_FAIL;
		if (errors)
			answer_part(handle, PART_MESSAGES, TRUE, errors);
	}
	RavenShaderRelease(handle);
	return result;
}

static HRESULT STDMETHODCALLTYPE linker_use(ID3D11Linker *iface, ID3D11ModuleInstance *instance)
{
	linker *object = (linker *)iface;
	module_instance **grown;
	if (!instance || instance->lpVtbl != &instance_vtbl || !((module_instance *)instance)->library)
		return E_INVALIDARG;
	if (!(grown = GROW(object->used, (object->count + 1) * sizeof(*grown))))
		return E_OUTOFMEMORY;
	object->used = grown;
	object->used[object->count++] = (module_instance *)instance;
	instance->lpVtbl->AddRef(instance);
	return S_OK;
}

/* Clip planes are written by vertex shaders, as SV_ClipDistance outputs from a constant buffer's planes. */
static HRESULT STDMETHODCALLTYPE linker_clip_plane(ID3D11Linker *iface, UINT slot, UINT entry)
{
	return unimplemented("ID3D11Linker::AddClipPlaneFromCBuffer");
}

static const ID3D11LinkerVtbl linker_vtbl = {linker_query, linker_add_ref, linker_release, linker_link, linker_use, linker_clip_plane};

EXPORT HRESULT WINAPI D3DCreateLinker(ID3D11Linker **out)
{
	linker *object;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!(object = ALLOC(sizeof(linker))))
		return E_OUTOFMEMORY;
	object->iface.lpVtbl = (ID3D11LinkerVtbl *)&linker_vtbl;
	object->refs = 1;
	*out = &object->iface;
	return S_OK;
}
