/* Topologies: their nodes, what connects them, and copies of both. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>

#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)

static IMFTopologyNode *make_node(MF_TOPOLOGY_TYPE kind)
{
	IMFTopologyNode *node;
	MF_TOPOLOGY_TYPE made;
	CHECK(MFCreateTopologyNode(kind, &node) == S_OK && IMFTopologyNode_GetNodeType(node, &made) == S_OK && made == kind);
	return node;
}

/* Whether an output leads to an input, seen from both ends. */
static BOOL leads(IMFTopologyNode *from, DWORD output, IMFTopologyNode *to, DWORD input)
{
	IMFTopologyNode *end, *start;
	DWORD place, back;
	BOOL right;
	if (IMFTopologyNode_GetOutput(from, output, &end, &place) != S_OK)
		return FALSE;
	CHECK(IMFTopologyNode_GetInput(to, input, &start, &back) == S_OK);
	right = end == to && place == input && start == from && back == output;
	IMFTopologyNode_Release(end);
	IMFTopologyNode_Release(start);
	return right;
}

static void check_nodes(IMFTopologyNode *source, IMFTopologyNode *tee, IMFTopologyNode *first, IMFTopologyNode *second)
{
	IMFMediaType *type, *same;
	IMFTopologyNode *end;
	IUnknown *object;
	DWORD count, place;

	CHECK(IMFTopologyNode_ConnectOutput(first, 0, tee, 0) == E_FAIL && IMFTopologyNode_ConnectOutput(tee, 0, source, 0) == E_FAIL);
	CHECK(IMFTopologyNode_ConnectOutput(source, 0, tee, 0) == S_OK && IMFTopologyNode_ConnectOutput(tee, 1, first, 0) == S_OK);
	CHECK(IMFTopologyNode_GetOutputCount(tee, &count) == S_OK && count == 2 && leads(source, 0, tee, 0) && leads(tee, 1, first, 0));
	CHECK(IMFTopologyNode_GetOutput(tee, 0, &end, &place) == MF_E_NOT_FOUND && IMFTopologyNode_GetOutput(tee, 2, &end, &place) == E_INVALIDARG);
	/* A new connection takes the place of what was at both ends. */
	CHECK(IMFTopologyNode_ConnectOutput(tee, 1, second, 0) == S_OK && leads(tee, 1, second, 0) && IMFTopologyNode_GetInput(first, 0, &end, &place) == MF_E_NOT_FOUND);
	CHECK(IMFTopologyNode_ConnectOutput(tee, 0, second, 0) == S_OK && leads(tee, 0, second, 0) && IMFTopologyNode_GetOutput(tee, 1, &end, &place) == MF_E_NOT_FOUND);
	CHECK(IMFTopologyNode_DisconnectOutput(tee, 1) == MF_E_NOT_FOUND && IMFTopologyNode_ConnectOutput(tee, 1, first, 0) == S_OK);
	CHECK(IMFTopologyNode_GetObject(source, &object) == E_FAIL && MFCreateMediaType(&type) == S_OK);
	CHECK(IMFTopologyNode_SetObject(source, (IUnknown *)type) == S_OK && IMFTopologyNode_GetObject(source, &object) == S_OK && object == (IUnknown *)type);
	IUnknown_Release(object);
	CHECK(IMFTopologyNode_SetOutputPrefType(source, 0, type) == S_OK && IMFTopologyNode_GetOutputPrefType(source, 0, &same) == S_OK && same == type);
	IMFMediaType_Release(same);
	CHECK(IMFTopologyNode_SetOutputPrefType(first, 0, type) == E_NOTIMPL && IMFTopologyNode_SetInputPrefType(source, 0, type) == E_NOTIMPL);
	CHECK(IMFTopologyNode_GetInputPrefType(first, 0, &same) == E_FAIL);
	IMFMediaType_Release(type);
}

int raven_entry(void)
{
	IMFTopologyNode *nodes[4], *made, *end;
	IMFTopology *graph, *copy;
	IMFCollection *outputs;
	TOPOID id, other;
	DWORD index, place;
	UINT32 value;
	WORD count;

	CHECK(MFCreateTopology(&graph) == S_OK && MFCreateTopology(&copy) == S_OK);
	CHECK(IMFTopology_GetTopologyID(graph, &id) == S_OK && IMFTopology_GetTopologyID(copy, &other) == S_OK && id && id != other);
	nodes[0] = make_node(MF_TOPOLOGY_SOURCESTREAM_NODE);
	nodes[1] = make_node(MF_TOPOLOGY_TEE_NODE);
	nodes[2] = make_node(MF_TOPOLOGY_OUTPUT_NODE);
	nodes[3] = make_node(MF_TOPOLOGY_OUTPUT_NODE);
	check_nodes(nodes[0], nodes[1], nodes[2], nodes[3]);
	for (index = 0; index < 4; ++index)
		CHECK(IMFTopology_AddNode(graph, nodes[index]) == S_OK);
	CHECK(IMFTopology_AddNode(graph, nodes[0]) == E_INVALIDARG && IMFTopology_GetNodeCount(graph, &count) == S_OK && count == 4);
	CHECK(IMFTopology_GetNode(graph, 4, &made) == MF_E_INVALIDINDEX && IMFTopology_GetOutputNodeCollection(graph, &outputs) == S_OK);
	CHECK(IMFCollection_GetElementCount(outputs, &place) == S_OK && place == 2);
	IMFCollection_Release(outputs);
	CHECK(IMFTopology_SetUINT32(graph, &MF_MT_INTERLACE_MODE, 7) == S_OK && IMFTopologyNode_SetUINT32(nodes[1], &MF_TOPONODE_LOCKED, 1) == S_OK);
	CHECK(IMFTopology_CloneFrom(copy, graph) == S_OK && IMFTopology_GetNodeCount(copy, &count) == S_OK && count == 4);
	CHECK(IMFTopology_GetUINT32(copy, &MF_MT_INTERLACE_MODE, &value) == S_OK && value == 7);
	/* A copied node has the number of the first and its connections lead to copies. */
	CHECK(IMFTopologyNode_GetTopoNodeID(nodes[1], &id) == S_OK && IMFTopology_GetNodeByID(copy, id, &made) == S_OK && made != nodes[1]);
	CHECK(IMFTopologyNode_GetUINT32(made, &MF_TOPONODE_LOCKED, &value) == S_OK && value == 1);
	CHECK(IMFTopologyNode_GetOutput(made, 1, &end, &place) == S_OK && end != nodes[2] && !place);
	CHECK(IMFTopologyNode_GetTopoNodeID(nodes[2], &id) == S_OK && IMFTopologyNode_GetTopoNodeID(end, &other) == S_OK && id == other);
	IMFTopologyNode_Release(end);
	IMFTopologyNode_Release(made);
	/* One that leaves loses its connections. */
	CHECK(IMFTopology_RemoveNode(graph, nodes[1]) == S_OK && IMFTopology_RemoveNode(graph, nodes[1]) == E_INVALIDARG);
	CHECK(IMFTopologyNode_GetOutput(nodes[0], 0, &end, &place) == MF_E_NOT_FOUND && IMFTopology_GetNodeByID(graph, 1, &made) == MF_E_NOT_FOUND);
	CHECK(!IMFTopology_Release(graph) && !IMFTopology_Release(copy));
	for (index = 0; index < 4; ++index)
		CHECK(!IMFTopologyNode_Release(nodes[index]));
	return 0;
}
