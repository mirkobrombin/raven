#include <windows.h>
#include <vulkan/vulkan.h>

// A renderer records thousands of calls a frame; the runtime should find each call's handler and the driver's entry point once, not by
// name for every call, whether it is answered beside the turn or queued (RAVEN_QUEUED_GRAPHICS). RAVEN_CYCLES counts the name searches.

#define CALLS 10000

unsigned int raven_entry(void)
{
	const VkApplicationInfo application = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "routes", 1, "raven", 1, VK_API_VERSION_1_1};
	const VkInstanceCreateInfo instance_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &application, 0, NULL, 0, NULL};
	VkInstance instance;
	if (vkCreateInstance(&instance_info, NULL, &instance) != VK_SUCCESS)
		return 1;
	VkPhysicalDevice physical;
	uint32_t count = 1;
	if (vkEnumeratePhysicalDevices(instance, &count, &physical) < 0 || !count)
		return 2;
	const float priority = 1.0f;
	const VkDeviceQueueCreateInfo queue_info = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &priority};
	const VkDeviceCreateInfo device_info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &queue_info, 0, NULL, 0, NULL, NULL};
	VkDevice device;
	if (vkCreateDevice(physical, &device_info, NULL, &device) != VK_SUCCESS)
		return 3;
	const VkCommandPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, 0, 0};
	VkCommandPool pool;
	if (vkCreateCommandPool(device, &pool_info, NULL, &pool) != VK_SUCCESS)
		return 4;
	const VkCommandBufferAllocateInfo allocate = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	VkCommandBuffer commands;
	const VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
	if (vkAllocateCommandBuffers(device, &allocate, &commands) != VK_SUCCESS || vkBeginCommandBuffer(commands, &begin) != VK_SUCCESS)
		return 5;
	for (uint32_t call = 0; call < CALLS; ++call)
		vkCmdSetStencilReference(commands, VK_STENCIL_FACE_FRONT_AND_BACK, call);
	if (vkEndCommandBuffer(commands) != VK_SUCCESS)
		return 6;
	vkDestroyCommandPool(device, pool, NULL);
	vkDestroyDevice(device, NULL);
	vkDestroyInstance(instance, NULL);
	return 0;
}
