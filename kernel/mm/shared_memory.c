#include "shared_memory.h"
#include "heap.h"
#include "../sched/task.h"
#include "../x64/paging.h"
#include "../x64/pmm.h"
#include <stddef.h>

#define SHM_HANDLE_MAX 0x7FFFFFFFULL
#define SHM_MAX_SIZE (USER_MMAP_END - USER_MMAP_BASE)

struct shared_object {
    uint64_t size;
    uint64_t page_count;
    uint64_t references;
    uint64_t *frames;
};

struct shm_handle {
    uint64_t value;
    struct shared_object *object;
    struct shm_handle *next;
};

struct shm_mapping {
    uint64_t address;
    uint64_t page_index;
    struct shared_object *object;
    struct shm_mapping *next;
};

static void object_get(struct shared_object *object) {
    if (object) ++object->references;
}

static void object_put(struct shared_object *object) {
    if (!object || !object->references) return;
    --object->references;
    if (object->references) return;
    for (uint64_t i = 0; i < object->page_count; ++i) {
        if (object->frames[i]) pmm_free_frame(object->frames[i]);
    }
    kfree(object->frames);
    kfree(object);
}

static struct shm_handle *find_handle(struct task *task, uint64_t value) {
    if (!task || !value) return NULL;
    for (struct shm_handle *handle = task->shm_handles; handle; handle = handle->next) {
        if (handle->value == value) return handle;
    }
    return NULL;
}

static uint64_t allocate_handle_value(struct task *task) {
    uint64_t handle_count = 0;
    for (struct shm_handle *handle = task->shm_handles; handle; handle = handle->next) ++handle_count;
    uint64_t attempts = handle_count + 1;
    for (uint64_t i = 0; i < attempts; ++i) {
        uint64_t value = task->shm_next_handle;
        if (!value || value > SHM_HANDLE_MAX) value = 1;
        task->shm_next_handle = value + 1;
        if (task->shm_next_handle > SHM_HANDLE_MAX) task->shm_next_handle = 1;
        if (!find_handle(task, value)) return value;
    }
    return 0;
}

static int page_is_mapped(uint64_t *pml4, uint64_t address) {
    uint64_t *table = paging_walk_in(pml4, address, 0);
    return table && (table[(address >> 12) & 0x1FF] & PTE_PRESENT);
}
int shared_memory_page_is_shared(const struct task *task, uint64_t address) {
    if (!task) return 0;
    address &= PAGE_MASK;
    for (const struct shm_mapping *mapping = task->shm_mappings; mapping; mapping = mapping->next)
        if (mapping->address == address) return 1;
    return 0;
}

int64_t shared_memory_create(struct task *task, uint64_t size) {
    if (!task || !size || size > SHM_MAX_SIZE || size > UINT64_MAX - (PAGE_SIZE - 1)) return -1;
    uint64_t rounded_size = (size + PAGE_SIZE - 1) & PAGE_MASK;
    uint64_t page_count = rounded_size / PAGE_SIZE;
    uint64_t handle_value = allocate_handle_value(task);
    if (!handle_value) return -1;
    struct shared_object *object = (struct shared_object *)kcalloc(1, sizeof(struct shared_object));
    struct shm_handle *handle = (struct shm_handle *)kcalloc(1, sizeof(struct shm_handle));
    if (!object || !handle) {
        kfree(object);
        kfree(handle);
        return -1;
    }
    object->frames = (uint64_t *)kcalloc((size_t)page_count, sizeof(uint64_t));
    if (!object->frames) {
        kfree(handle);
        kfree(object);
        return -1;
    }
    object->size = size;
    object->page_count = page_count;
    for (uint64_t i = 0; i < page_count; ++i) {
        uint64_t frame = pmm_alloc_frame();
        if (!frame) {
            for (uint64_t j = 0; j < i; ++j) pmm_free_frame(object->frames[j]);
            kfree(object->frames);
            kfree(object);
            kfree(handle);
            return -1;
        }
        object->frames[i] = frame;
        uint8_t *bytes = (uint8_t *)frame;
        for (size_t j = 0; j < PAGE_SIZE; ++j) bytes[j] = 0;
    }
    object->references = 1;
    handle->value = handle_value;
    handle->object = object;
    handle->next = task->shm_handles;
    task->shm_handles = handle;
    return (int64_t)handle_value;
}

int64_t shared_memory_map(struct task *task, int64_t handle_value) {
    if (!task || handle_value <= 0) return -1;
    struct shm_handle *handle = find_handle(task, (uint64_t)handle_value);
    if (!handle || !handle->object) return -1;
    struct shared_object *object = handle->object;
    uint64_t size = object->page_count * PAGE_SIZE;
    uint64_t address = task->mmap_next;
    if ((address & (PAGE_SIZE - 1)) || address < USER_MMAP_BASE || address >= USER_MMAP_END || size > USER_MMAP_END - address) return -1;
    for (uint64_t offset = 0; offset < size; offset += PAGE_SIZE) {
        if (page_is_mapped(task->pml4, address + offset)) return -1;
    }
    uint64_t mapped = 0;
    for (uint64_t index = 0; index < object->page_count; ++index) {
        struct shm_mapping *mapping = (struct shm_mapping *)kcalloc(1, sizeof(struct shm_mapping));
        if (!mapping) break;
        uint64_t page_address = address + index * PAGE_SIZE;
        if (paging_map_user_page_protection_in(task->pml4, page_address, object->frames[index], 1, 0) != 0) {
            kfree(mapping);
            break;
        }
        mapping->address = page_address;
        mapping->page_index = index;
        mapping->object = object;
        mapping->next = task->shm_mappings;
        task->shm_mappings = mapping;
        object_get(object);
        ++mapped;
    }
    if (mapped != object->page_count) {
        for (uint64_t offset = 0; offset < mapped * PAGE_SIZE; offset += PAGE_SIZE) {
            shared_memory_unmap_page(task, task->pml4, address + offset);
        }
        return -1;
    }
    task->mmap_next = address + size;
    return (int64_t)address;
}

int shared_memory_close(struct task *task, int64_t handle_value) {
    if (!task || handle_value <= 0) return -1;
    struct shm_handle **link = &task->shm_handles;
    while (*link && (*link)->value != (uint64_t)handle_value) link = &(*link)->next;
    if (!*link) return -1;
    struct shm_handle *handle = *link;
    *link = handle->next;
    object_put(handle->object);
    kfree(handle);
    return 0;
}

int shared_memory_unmap_page(struct task *task, uint64_t *pml4, uint64_t address) {
    if (!task || !pml4) return 0;
    struct shm_mapping **link = &task->shm_mappings;
    while (*link && (*link)->address != address) link = &(*link)->next;
    if (!*link) return 0;
    struct shm_mapping *mapping = *link;
    *link = mapping->next;
    paging_unmap_user_page_in(pml4, mapping->address, NULL);
    object_put(mapping->object);
    kfree(mapping);
    return 1;
}

int shared_memory_fork(struct task *parent, struct task *child) {
    if (!parent || !child) return -1;
    child->shm_next_handle = parent->shm_next_handle;
    for (struct shm_handle *source = parent->shm_handles; source; source = source->next) {
        struct shm_handle *copy = (struct shm_handle *)kcalloc(1, sizeof(struct shm_handle));
        if (!copy) return -1;
        copy->value = source->value;
        copy->object = source->object;
        copy->next = child->shm_handles;
        child->shm_handles = copy;
        object_get(copy->object);
    }
    for (struct shm_mapping *source = parent->shm_mappings; source; source = source->next) {
        struct shm_mapping *copy = (struct shm_mapping *)kcalloc(1, sizeof(struct shm_mapping));
        if (!copy) return -1;
        uint64_t private_frame = 0;
        int unmapped = paging_unmap_user_page_in(child->pml4, source->address, &private_frame);
        if (unmapped < 0) {
            kfree(copy);
            return -1;
        }
        if (unmapped == 1) pmm_free_frame(private_frame);
        if (paging_map_user_page_protection_in(child->pml4, source->address,
                                               source->object->frames[source->page_index], 1, 0) != 0) {
            kfree(copy);
            return -1;
        }
        copy->address = source->address;
        copy->page_index = source->page_index;
        copy->object = source->object;
        copy->next = child->shm_mappings;
        child->shm_mappings = copy;
        object_get(copy->object);
    }
    return 0;
}

void shared_memory_detach_mappings(struct task *task, uint64_t *pml4) {
    if (!task) return;
    struct shm_mapping *mapping = task->shm_mappings;
    task->shm_mappings = NULL;
    while (mapping) {
        struct shm_mapping *next = mapping->next;
        if (pml4) paging_unmap_user_page_in(pml4, mapping->address, NULL);
        object_put(mapping->object);
        kfree(mapping);
        mapping = next;
    }
}

void shared_memory_task_destroy(struct task *task, uint64_t *pml4) {
    if (!task) return;
    shared_memory_detach_mappings(task, pml4);
    struct shm_handle *handle = task->shm_handles;
    task->shm_handles = NULL;
    while (handle) {
        struct shm_handle *next = handle->next;
        object_put(handle->object);
        kfree(handle);
        handle = next;
    }
}
