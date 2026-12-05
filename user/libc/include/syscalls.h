#ifndef ORION_SYSCALLS_H
#define ORION_SYSCALLS_H
#include <stdint.h>
enum {
    ORION_SYS_WRITE = 1,
    ORION_SYS_READ = 2,
    ORION_SYS_OPEN = 3,
    ORION_SYS_CLOSE = 4,
    ORION_SYS_LSEEK = 5,
    ORION_SYS_FORK = 6,
    ORION_SYS_EXECVE = 7,
    ORION_SYS_WAIT4 = 8,
    ORION_SYS_GETDENTS64 = 9,
    ORION_SYS_CHDIR = 10,
    ORION_SYS_GETCWD = 11,
    ORION_SYS_STAT = 12,
    ORION_SYS_FSTAT = 13,
    ORION_SYS_MKDIR = 14,
    ORION_SYS_UNLINK = 15,
    ORION_SYS_GETPID = 16,
    ORION_SYS_EXIT = 17,
    ORION_SYS_YIELD = 18,
    ORION_SYS_DUP = 19,
    ORION_SYS_ACCESS = 20,
    ORION_SYS_MMAP = 21,
    ORION_SYS_MUNMAP = 22,
    ORION_SYS_GETUID = 23,
    ORION_SYS_GETGID = 24,
    ORION_SYS_SETUID = 25,
    ORION_SYS_SETGID = 26,
    ORION_SYS_GETEUID = 27,
    ORION_SYS_GETEGID = 28,
    ORION_SYS_CHOWN = 29,
    ORION_SYS_GETTICKS = 30,
    ORION_SYS_SOCKET = 31,
    ORION_SYS_BIND = 32,
    ORION_SYS_LISTEN = 33,
    ORION_SYS_ACCEPT = 34,
    ORION_SYS_CONNECT = 35,
    ORION_SYS_SENDTO = 36,
    ORION_SYS_RECVFROM = 37,
    ORION_SYS_SHUTDOWN = 38,
    ORION_SYS_GET_NET_CONFIG = 39,
    ORION_SYS_DHCP_RENEW = 40,
    ORION_SYS_IOCTL = 41,
    ORION_SYS_IPC_SEND = 42,
    ORION_SYS_IPC_RECEIVE = 43,
    ORION_SYS_GETPPID = 44,
    ORION_SYS_SHM_CREATE = 45,
    ORION_SYS_SHM_MAP = 46,
    ORION_SYS_SHM_CLOSE = 47,
    ORION_SYS_IPC_TRY_RECEIVE = 48
};
long orion_syscall0(uint64_t number);
long orion_syscall1(uint64_t number, uint64_t first);
long orion_syscall2(uint64_t number, uint64_t first, uint64_t second);
long orion_syscall3(uint64_t number, uint64_t first, uint64_t second, uint64_t third);
long orion_syscall4(uint64_t number, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth);
long orion_syscall5(uint64_t number, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth, uint64_t fifth);
#endif
