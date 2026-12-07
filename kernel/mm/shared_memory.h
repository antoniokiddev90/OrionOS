#ifndef MM_SHARED_MEMORY_H
#define MM_SHARED_MEMORY_H
#include <stdint.h>
struct task;
int64_t shared_memory_create(struct task *task, uint64_t size);
int64_t shared_memory_map(struct task *task, int64_t handle);
int shared_memory_close(struct task *task, int64_t handle);
int shared_memory_page_is_shared(const struct task *task, uint64_t address);
int shared_memory_unmap_page(struct task *task, uint64_t *pml4, uint64_t address);
int shared_memory_fork(struct task *parent, struct task *child);
void shared_memory_detach_mappings(struct task *task, uint64_t *pml4);
void shared_memory_task_destroy(struct task *task, uint64_t *pml4);
#endif
