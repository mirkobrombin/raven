#include <windows.h>
#include <vulkan/vulkan.h>

// A renderer updates descriptor sets from writes it keeps in heap memory, thousands of times a frame. The runtime reads heap memory with a
// system call for each read, so a call should read each page once, not each field: RAVEN_CYCLES counts those reads.

#define BINDINGS 8
#define UPDATES 200

unsigned int raven_entry(void)
{
	const VkApplicationInfo application = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "descriptors", 1, "raven", 1, VK_API_VERSION_1_1};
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
	const VkSamplerCreateInfo sampler_info = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	VkSampler sampler;
	if (vkCreateSampler(device, &sampler_info, NULL, &sampler) != VK_SUCCESS)
		return 4;
	VkDescriptorSetLayoutBinding bindings[BINDINGS];
	for (int index = 0; index < BINDINGS; ++index) {
		const VkDescriptorSetLayoutBinding binding = {(uint32_t)index, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
		bindings[index] = binding;
	}
	const VkDescriptorSetLayoutCreateInfo layout_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, BINDINGS, bindings};
	const VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_SAMPLER, BINDINGS};
	const VkDescriptorPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &pool_size};
	VkDescriptorSetLayout layout;
	VkDescriptorPool pool;
	if (vkCreateDescriptorSetLayout(device, &layout_info, NULL, &layout) != VK_SUCCESS || vkCreateDescriptorPool(device, &pool_info, NULL, &pool) != VK_SUCCESS)
		return 5;
	const VkDescriptorSetAllocateInfo allocate = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &layout};
	VkDescriptorSet set;
	if (vkAllocateDescriptorSets(device, &allocate, &set) != VK_SUCCESS)
		return 6;
	// The writes and their image infos in heap memory, as a renderer keeps them, not on the stack.
	unsigned char *heap = VirtualAlloc(NULL, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (!heap)
		return 7;
	VkWriteDescriptorSet *writes = (VkWriteDescriptorSet *)heap;
	VkDescriptorImageInfo *images = (VkDescriptorImageInfo *)(heap + 1024);
	for (int index = 0; index < BINDINGS; ++index) {
		const VkDescriptorImageInfo image = {sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
		const VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, (uint32_t)index, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &images[index], NULL, NULL};
		images[index] = image;
		writes[index] = write;
	}
	// Each update names a new sampler, and the one the update before named is destroyed first: an update that read the bytes of an earlier
	// update would name a destroyed sampler, which the runtime refuses.
	for (int update = 0; update < UPDATES; ++update) {
		VkSampler next;
		if (vkCreateSampler(device, &sampler_info, NULL, &next) != VK_SUCCESS)
			return 8;
		for (int index = 0; index < BINDINGS; ++index)
			images[index].sampler = next;
		vkDestroySampler(device, sampler, NULL);
		sampler = next;
		vkUpdateDescriptorSets(device, BINDINGS, writes, 0, NULL);
	}
	vkDestroyDescriptorPool(device, pool, NULL);
	vkDestroyDescriptorSetLayout(device, layout, NULL);
	vkDestroySampler(device, sampler, NULL);
	vkDestroyDevice(device, NULL);
	vkDestroyInstance(instance, NULL);
	return 0;
}
