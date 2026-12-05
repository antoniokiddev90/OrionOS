#ifndef ORION_SYS_SHM_H
#define ORION_SYS_SHM_H
#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>
typedef int64_t orion_shm_handle_t;
orion_shm_handle_t shm_create(size_t size);
void *shm_map(orion_shm_handle_t handle);
int shm_close(orion_shm_handle_t handle);
#endif
