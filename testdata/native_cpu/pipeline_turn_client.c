#include <windows.h>
#include <vulkan/vulkan.h>
#include "vulkan_compute_spirv.h"

// One thread creates a batch of compute pipelines while another keeps calling Vulkan. On Windows a driver's compile blocks only the
// thread that asked for it, and a renderer's compiler threads count on that: the other thread's calls must go on meanwhile.

#define PIPELINES 64

static VkPhysicalDevice physical;
static VkDevice device;
static VkFence never;
static volatile LONG calls, stop;

static DWORD WINAPI caller(void *unused)
{
	VkPhysicalDeviceMemoryProperties properties;
	(void)unused;
	while (!stop) {
		vkGetPhysicalDeviceMemoryProperties(physical, &properties);
		InterlockedIncrement(&calls);
	}
	return 0;
}

/* Whether `word` is one of the words on the command line. */
static int argument(const char *word)
{
	const char *line = GetCommandLineA();
	for (const char *at = line; *at; ++at) {
		if (at > line && at[-1] != ' ') continue;
		uint32_t length = 0;
		while (word[length] && at[length] == word[length]) ++length;
		if (!word[length] && (!at[length] || at[length] == ' ')) return 1;
	}
	return 0;
}

/* Waits for a fence nothing signals. */
static DWORD WINAPI wait_forever(void *unused)
{
	(void)unused;
	return vkWaitForFences(device, 1, &never, VK_TRUE, UINT64_MAX);
}

unsigned int raven_entry(void)
{
	const VkApplicationInfo application = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "pipelines", 1, "raven", 1, VK_API_VERSION_1_1};
	const VkInstanceCreateInfo instance_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &application, 0, NULL, 0, NULL};
	VkInstance instance;
	if (vkCreateInstance(&instance_info, NULL, &instance) != VK_SUCCESS)
		return 1;
	uint32_t count = 1;
	if (vkEnumeratePhysicalDevices(instance, &count, &physical) < 0 || !count)
		return 2;
	VkQueueFamilyProperties families[16];
	uint32_t family_count = 16, family;
	vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count, families);
	for (family = 0; family < family_count && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT); ++family)
		;
	if (family == family_count)
		return 3;
	const float priority = 1.0f;
	const VkDeviceQueueCreateInfo queue_info = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, family, 1, &priority};
	const VkDeviceCreateInfo device_info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &queue_info, 0, NULL, 0, NULL, NULL};
	if (vkCreateDevice(physical, &device_info, NULL, &device) != VK_SUCCESS)
		return 4;
	const VkShaderModuleCreateInfo shader_info = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof compute_words, compute_words};
	const VkDescriptorSetLayoutBinding bindings[2] = {
		{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
		{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
	const VkDescriptorSetLayoutCreateInfo set_layout_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 2, bindings};
	const VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
	VkShaderModule shader;
	VkDescriptorSetLayout set_layout;
	VkPipelineLayout layout;
	if (vkCreateShaderModule(device, &shader_info, NULL, &shader) != VK_SUCCESS ||
		vkCreateDescriptorSetLayout(device, &set_layout_info, NULL, &set_layout) != VK_SUCCESS)
		return 5;
	const VkPipelineLayoutCreateInfo layout_info = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &set_layout, 1, &range};
	if (vkCreatePipelineLayout(device, &layout_info, NULL, &layout) != VK_SUCCESS)
		return 6;
	VkComputePipelineCreateInfo infos[PIPELINES];
	VkPipeline pipelines[PIPELINES];
	// Each pipeline gets data of its own; the shader reads no specialization constant, so a driver that answers one pipeline from another
	// it compiled makes the compiles shorter, which can only make this test fail, not pass.
	static uint32_t values[PIPELINES];
	static const VkSpecializationMapEntry entry = {0, 0, 4};
	static VkSpecializationInfo specializations[PIPELINES];
	for (int index = 0; index < PIPELINES; ++index) {
		values[index] = (uint32_t)index;
		const VkSpecializationInfo specialization = {1, &entry, 4, &values[index]};
		specializations[index] = specialization;
		const VkComputePipelineCreateInfo info = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
			{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader, "main", &specializations[index]}, layout,
			VK_NULL_HANDLE, -1};
		infos[index] = info;
		pipelines[index] = VK_NULL_HANDLE;
	}
	const HANDLE thread = CreateThread(NULL, 0, caller, NULL, 0, NULL);
	if (!thread)
		return 7;
	while (calls < 10)
		Sleep(1);
	const LONG before = calls;
	const VkResult created = vkCreateComputePipelines(device, VK_NULL_HANDLE, PIPELINES, infos, NULL, pipelines);
	const LONG during = calls - before;
	stop = 1;
	if (WaitForSingleObject(thread, 10000) != WAIT_OBJECT_0)
		return 8;
	if (created != VK_SUCCESS)
		return 9;
	for (int index = 0; index < PIPELINES; ++index) {
		if (!pipelines[index])
			return 10;
		vkDestroyPipeline(device, pipelines[index], NULL);
	}
	vkDestroyPipelineLayout(device, layout, NULL);
	vkDestroyDescriptorSetLayout(device, set_layout, NULL);
	vkDestroyShaderModule(device, shader, NULL);
	// With "ended" on the command line, for the serial host: a thread ended while it waits for the driver does not hold the process's
	// end. The program leaves its device to the end.
	if (argument("ended")) {
		const VkFenceCreateInfo fence_info = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		if (vkCreateFence(device, &fence_info, NULL, &never) != VK_SUCCESS)
			return 11;
		const HANDLE waiter = CreateThread(NULL, 0, wait_forever, NULL, 0, NULL);
		if (!waiter || WaitForSingleObject(waiter, 200) != WAIT_TIMEOUT || !TerminateThread(waiter, 0) ||
			WaitForSingleObject(waiter, 5000) != WAIT_OBJECT_0)
			return 12;
		CloseHandle(waiter);
	}
	// The other thread's calls went on while the pipelines compiled.
	return during >= 10 ? 0 : 20;
}
