#include <windows.h>
#include <vulkan/vulkan.h>

// A GPU event as Direct3D over Vulkan uses one for a query: one thread resets it from the host, records a command that sets it and
// submits, the main thread spins on its status until the device has set it. Each round is checked once with vkCmdSetEvent and once with
// vkCmdSetEvent2. The exit code names the first check that failed.

#define ROUNDS 200

static VkDevice device;
static VkQueue queue;
static uint32_t family;
static VkEvent event;
static PFN_vkCmdSetEvent2 set_event2;
static volatile LONG submitted, seen;

static DWORD WINAPI submit_rounds(void *parameter)
{
	(void)parameter;
	const VkCommandPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		family};
	VkCommandPool pool;
	VkCommandBufferAllocateInfo allocate = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, VK_NULL_HANDLE, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	const VkFenceCreateInfo fence_info = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, 0};
	VkCommandBuffer commands;
	VkFence fence;
	if (vkCreateCommandPool(device, &pool_info, NULL, &pool) != VK_SUCCESS || (allocate.commandPool = pool,
		vkAllocateCommandBuffers(device, &allocate, &commands)) != VK_SUCCESS || vkCreateFence(device, &fence_info, NULL, &fence) != VK_SUCCESS)
		return 10;
	for (LONG round = 1; round <= ROUNDS; ++round) {
		// The previous round's set must have been seen before the event is reset for this one.
		for (ULONGLONG deadline = GetTickCount64() + 10000; seen != round - 1;)
			if (GetTickCount64() > deadline)
				return 13;
		if (vkResetEvent(device, event) != VK_SUCCESS || vkGetEventStatus(device, event) != VK_EVENT_RESET)
			return 14;
		const VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
			NULL};
		if (vkResetCommandBuffer(commands, 0) != VK_SUCCESS || vkBeginCommandBuffer(commands, &begin) != VK_SUCCESS)
			return 15;
		const VkMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, NULL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
			VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT};
		const VkDependencyInfo dependency = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, 0, 1, &barrier, 0, NULL, 0, NULL};
		if (round & 1)
			vkCmdSetEvent(commands, event, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
		else
			set_event2(commands, event, &dependency);
		const VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &commands, 0, NULL};
		if (vkEndCommandBuffer(commands) != VK_SUCCESS || vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS)
			return 16;
		InterlockedExchange(&submitted, round);
		// The command buffer is reused only once the device is done with it.
		if (vkWaitForFences(device, 1, &fence, VK_TRUE, 10000000000ull) != VK_SUCCESS || vkResetFences(device, 1, &fence) != VK_SUCCESS)
			return 17;
	}
	return 0;
}

unsigned int raven_entry(void)
{
	const VkApplicationInfo application = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "Vulkan event fixture", 1, NULL, 0, VK_API_VERSION_1_3};
	const VkInstanceCreateInfo instance_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &application, 0, NULL, 0, NULL};
	VkInstance instance;
	VkPhysicalDevice physical;
	uint32_t count = 1;
	if (vkCreateInstance(&instance_info, NULL, &instance) != VK_SUCCESS || vkEnumeratePhysicalDevices(instance, &count, &physical) < 0 || !count)
		return 1;
	VkQueueFamilyProperties families[16];
	count = 16;
	vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families);
	for (family = 0; family < count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT); ++family) {}
	if (family == count)
		return 2;
	const float priority = 1;
	const VkDeviceQueueCreateInfo queue_info = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, family, 1, &priority};
	VkPhysicalDeviceVulkan13Features features13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .synchronization2 = VK_TRUE};
	const VkDeviceCreateInfo device_info = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &features13, 0, 1, &queue_info, 0, NULL, 0, NULL, NULL};
	if (vkCreateDevice(physical, &device_info, NULL, &device) != VK_SUCCESS)
		return 3;
	vkGetDeviceQueue(device, family, 0, &queue);
	set_event2 = (PFN_vkCmdSetEvent2)vkGetDeviceProcAddr(device, "vkCmdSetEvent2");
	const VkEventCreateInfo event_info = {VK_STRUCTURE_TYPE_EVENT_CREATE_INFO, NULL, 0};
	if (!set_event2 || vkCreateEvent(device, &event_info, NULL, &event) != VK_SUCCESS)
		return 4;
	HANDLE thread = CreateThread(NULL, 0, submit_rounds, NULL, 0, NULL);
	for (LONG round = 1; thread && round <= ROUNDS; ++round) {
		for (ULONGLONG deadline = GetTickCount64() + 10000; submitted != round;)
			if (GetTickCount64() > deadline)
				return 20;
		// Spin as the query does: the event is set once the device runs the submission, with no other call in between.
		for (ULONGLONG deadline = GetTickCount64() + 5000; vkGetEventStatus(device, event) != VK_EVENT_SET;)
			if (GetTickCount64() > deadline)
				return 21;
		InterlockedExchange(&seen, round);
	}
	DWORD code = 0;
	if (!thread || WaitForSingleObject(thread, 60000) != WAIT_OBJECT_0 || !GetExitCodeThread(thread, &code) || code)
		return 100 + (int)code;
	return 0;
}
