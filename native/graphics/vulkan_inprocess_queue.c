// The program's queues, each with a lock. Vulkan has the program keep a queue's commands to one thread at a time; the library submits on a
// queue of its own accord as well, to signal what an acquired swap chain image waits for, so both take the queue's lock.
#define _GNU_SOURCE
#include <pthread.h>
#include <stdlib.h>

#include "graphics/vulkan_inprocess_library.h"

struct queue {
	VkQueue handle;
	VkDevice device;
	uint32_t family;
	pthread_mutex_t lock;
};

// Published once and never freed: a queue of a destroyed device keeps its entry with no handle, so a reader needs no lock.
#define QUEUES 256
static struct queue *queues[QUEUES];
static uint32_t queue_count;
static pthread_mutex_t queues_lock = PTHREAD_MUTEX_INITIALIZER;

static struct queue *find(VkQueue handle)
{
	const uint32_t count = __atomic_load_n(&queue_count, __ATOMIC_ACQUIRE);
	for (uint32_t index = 0; handle && index < count; ++index)
		if (__atomic_load_n(&queues[index]->handle, __ATOMIC_RELAXED) == handle)
			return queues[index];
	return 0;
}

void remember_queue(VkDevice device, uint32_t family, VkQueue handle)
{
	pthread_mutex_lock(&queues_lock);
	if (handle && !find(handle) && queue_count < QUEUES) {
		struct queue *const queue = malloc(sizeof *queue);
		if (queue) {
			*queue = (struct queue){handle, device, family, PTHREAD_MUTEX_INITIALIZER};
			queues[queue_count] = queue;
			__atomic_store_n(&queue_count, queue_count + 1, __ATOMIC_RELEASE);
		}
	}
	pthread_mutex_unlock(&queues_lock);
}

void queue_lock(VkQueue handle)
{
	struct queue *const queue = find(handle);
	if (queue)
		pthread_mutex_lock(&queue->lock);
}

void queue_unlock(VkQueue handle)
{
	struct queue *const queue = find(handle);
	if (queue)
		pthread_mutex_unlock(&queue->lock);
}

uint32_t queue_family(VkQueue handle)
{
	const struct queue *const queue = find(handle);
	return queue ? queue->family : UINT32_MAX;
}

VkQueue device_queue(VkDevice device, uint32_t *family)
{
	const uint32_t count = __atomic_load_n(&queue_count, __ATOMIC_ACQUIRE);
	for (uint32_t index = 0; index < count; ++index)
		if (queues[index]->handle && queues[index]->device == device) {
			*family = queues[index]->family;
			return queues[index]->handle;
		}
	return 0;
}

struct queue_record {
	VkDevice device;
	uint32_t family, index;
	const VkDeviceQueueInfo2 *info;
	VkQueue *queue;
};

static uint64_t linux_device_queue(void *record)
{
	struct queue_record *const r = record;
	if (r->info) {
		((PFN_vkGetDeviceQueue2)driver_command("vkGetDeviceQueue2"))(r->device, r->info, r->queue);
		remember_queue(r->device, r->info->queueFamilyIndex, *r->queue);
	} else {
		((PFN_vkGetDeviceQueue)driver_command("vkGetDeviceQueue"))(r->device, r->family, r->index, r->queue);
		remember_queue(r->device, r->family, *r->queue);
	}
	return 0;
}

static uint64_t linux_destroy_device(void *record)
{
	struct queue_record *const r = record;
	pthread_mutex_lock(&queues_lock);
	for (uint32_t index = 0; index < queue_count; ++index)
		if (queues[index]->device == r->device)
			__atomic_store_n(&queues[index]->handle, (VkQueue)0, __ATOMIC_RELAXED);
	pthread_mutex_unlock(&queues_lock);
	((PFN_vkDestroyDevice)driver_command("vkDestroyDevice"))(r->device, 0);
	return 0;
}

WINAPI void hand_vkGetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue *queue)
{
	struct queue_record record = {device, family, index, 0, queue};
	linux_call(linux_device_queue, &record);
}

WINAPI void hand_vkGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2 *info, VkQueue *queue)
{
	struct queue_record record = {device, 0, 0, info, queue};
	linux_call(linux_device_queue, &record);
}

WINAPI void hand_vkDestroyDevice(VkDevice device, const VkAllocationCallbacks *allocator)
{
	(void)allocator;
	struct queue_record record = {device, 0, 0, 0, 0};
	linux_call(linux_destroy_device, &record);
}
