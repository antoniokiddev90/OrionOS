#include <sys/mman.h>
#include <syscalls.h>
#include <stdint.h>
#include <stddef.h>

long orion_syscall4(uint64_t number, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth) {
    uint64_t result;
    register uint64_t fourth_register __asm__("r10") = fourth;
    __asm__ volatile("int $0x9E" : "=a"(result) : "a"(number), "D"(first), "S"(second), "d"(third), "r"(fourth_register) : "rcx", "r11", "memory");
    return (long)result;
}

long orion_syscall5(uint64_t number, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth, uint64_t fifth) {
    uint64_t result;
    register uint64_t fourth_register __asm__("r10") = fourth;
    register uint64_t fifth_register __asm__("r8") = fifth;
    __asm__ volatile("int $0x9E" : "=a"(result) : "a"(number), "D"(first), "S"(second), "d"(third), "r"(fourth_register), "r"(fifth_register) : "rcx", "r11", "memory");
    return (long)result;
}
long orion_syscall6(uint64_t number, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth, uint64_t fifth, uint64_t sixth) {
    uint64_t result;
    register uint64_t fourth_register __asm__("r10") = fourth;
    register uint64_t fifth_register __asm__("r8") = fifth;
    register uint64_t sixth_register __asm__("r9") = sixth;
    __asm__ volatile("int $0x9E" : "=a"(result) : "a"(number), "D"(first), "S"(second), "d"(third), "r"(fourth_register), "r"(fifth_register), "r"(sixth_register) : "rcx", "r11", "memory");
    return (long)result;
}

void *mmap(void *address, size_t length, int protection, int flags, int descriptor, off_t offset) {
    int allowed_flags = MAP_PRIVATE | MAP_SHARED | MAP_FIXED | MAP_ANONYMOUS;
    if (!length || (flags & ~allowed_flags) || !(flags & MAP_PRIVATE) || (flags & MAP_SHARED)) return MAP_FAILED;
    if (protection & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) return MAP_FAILED;
    if (flags & MAP_ANONYMOUS) {
        if (descriptor != -1 || offset != 0) return MAP_FAILED;
    } else if (descriptor < 0 || offset < 0 || ((uint64_t)offset & 4095)) {
        return MAP_FAILED;
    }
    long result = orion_syscall6(ORION_SYS_MMAP, (uint64_t)(uintptr_t)address, (uint64_t)length, (uint64_t)protection, (uint64_t)flags, (uint64_t)(int64_t)descriptor, (uint64_t)offset);
    if (result < 0) return MAP_FAILED;
    return (void *)(uintptr_t)result;
}

int munmap(void *address, size_t length) {
    if (!address || !length) return -1;
    return (int)orion_syscall2(ORION_SYS_MUNMAP, (uint64_t)(uintptr_t)address, (uint64_t)length);
}
