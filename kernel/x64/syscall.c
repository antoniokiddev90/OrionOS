#include "syscall.h"
#include "log/log.h"
#include "idt.h"
#include "atkbd.h"
#include "sched/task.h"
#include "../exec/elf.h"
#include "../fs/vfs.h"
#include "../x64/paging.h"
#include "../mm/heap.h"
#include "../mm/user_mmap.h"
#include "../mm/shared_memory.h"
#include "../x64/pit.h"
#include "../net/net.h"
#include "../ipc/ipc.h"
#include "framebuffer.h"
#include <stdint.h>
#include <stddef.h>
#define SYS_WRITE 1
#define SYS_READ 2
#define SYS_OPEN 3
#define SYS_CLOSE 4
#define SYS_LSEEK 5
#define SYS_FORK 6
#define SYS_EXECVE 7
#define SYS_WAIT4 8
#define SYS_GETDENTS64 9
#define SYS_CHDIR 10
#define SYS_GETCWD 11
#define SYS_STAT 12
#define SYS_FSTAT 13
#define SYS_MKDIR 14
#define SYS_UNLINK 15
#define SYS_GETPID 16
#define SYS_EXIT 17
#define SYS_YIELD 18
#define SYS_DUP 19
#define SYS_ACCESS 20
#define SYS_MMAP 21
#define SYS_MUNMAP 22
#define SYS_GETUID 23
#define SYS_GETGID 24
#define SYS_SETUID 25
#define SYS_SETGID 26
#define SYS_GETEUID 27
#define SYS_GETEGID 28
#define SYS_CHOWN 29
#define SYS_GETTICKS 30
#define SYS_SOCKET 31
#define SYS_BIND 32
#define SYS_LISTEN 33
#define SYS_ACCEPT 34
#define SYS_CONNECT 35
#define SYS_SENDTO 36
#define SYS_RECVFROM 37
#define SYS_SHUTDOWN 38
#define SYS_GET_NET_CONFIG 39
#define SYS_DHCP_RENEW 40
#define SYS_IOCTL 41
#define SYS_IPC_SEND 42
#define SYS_IPC_RECEIVE 43
#define SYS_GETPPID 44
#define SYS_SHM_CREATE 45
#define SYS_SHM_MAP 46
#define SYS_SHM_CLOSE 47
#define SYS_IPC_TRY_RECEIVE 48
#define USER_ARG_MAX 16
#define USER_STRING_MAX 255
#define USER_IO_MAX 65536
struct user_stat {
    uint64_t inode;
    uint64_t size;
    uint32_t mode;
    uint32_t reserved;
};
static int user_range_readable(uint64_t address, size_t size) {
    struct task *task = task_current();
    if (!task || address < USER_SPACE_BASE || address >= USER_SPACE_END || size > USER_SPACE_END - address) return 0;
    uint64_t end = address + size;
    for (uint64_t page = address & PAGE_MASK; page < end; page += PAGE_SIZE) {
        uint64_t *table = paging_walk_in(task->pml4, page, 0);
        if (!table || !(table[(page >> 12) & 0x1ff] & PTE_PRESENT) || !(table[(page >> 12) & 0x1ff] & PTE_USER)) return 0;
    }
    return 1;
}
static int user_range_writable(uint64_t address, size_t size) {
    struct task *task = task_current();
    if (!task || address < USER_SPACE_BASE || address >= USER_SPACE_END || size > USER_SPACE_END - address) return 0;
    uint64_t end = address + size;
    for (uint64_t page = address & PAGE_MASK; page < end; page += PAGE_SIZE) {
        uint64_t *table = paging_walk_in(task->pml4, page, 0);
        if (!table) return 0;
        uint64_t entry = table[(page >> 12) & 0x1ff];
        if (!(entry & PTE_PRESENT) || !(entry & PTE_USER) || !(entry & PTE_WRITE)) return 0;
    }
    return 1;
}
static int copy_user_string(char *destination, uint64_t source, size_t capacity) {
    if (!destination || !capacity) return -1;
    for (size_t i = 0; i < capacity; ++i) {
        if (!user_range_readable(source + i, 1)) return -1;
        destination[i] = ((const char *)source)[i];
        if (!destination[i]) return 0;
    }
    destination[capacity - 1] = 0;
    return -1;
}
static size_t string_length(const char *text) {
    size_t length = 0;
    while (text[length]) ++length;
    return length;
}
static uint16_t network_read_be16(const uint8_t *bytes) {
    return (uint16_t)(((uint16_t)bytes[0] << 8) | bytes[1]);
}
static uint32_t network_read_be32(const uint8_t *bytes) {
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) | bytes[3];
}
static void network_write_be16(uint8_t *bytes, uint16_t value) {
    bytes[0] = (uint8_t)(value >> 8);
    bytes[1] = (uint8_t)value;
}
static void network_write_be32(uint8_t *bytes, uint32_t value) {
    bytes[0] = (uint8_t)(value >> 24);
    bytes[1] = (uint8_t)(value >> 16);
    bytes[2] = (uint8_t)(value >> 8);
    bytes[3] = (uint8_t)value;
}
static int copy_sockaddr_from_user(uint64_t address, uint64_t length, uint32_t *ipv4, uint16_t *port) {
    if (!address || length < sizeof(struct net_sockaddr_in) ||
        !user_range_readable(address, sizeof(struct net_sockaddr_in))) return -1;
    const struct net_sockaddr_in *input = (const struct net_sockaddr_in *)address;
    if (input->family != NET_AF_INET) return -1;
    const uint8_t *bytes = (const uint8_t *)input;
    *port = network_read_be16(bytes + 2);
    *ipv4 = network_read_be32(bytes + 4);
    return 0;
}
static int copy_sockaddr_to_user(uint64_t address, uint32_t ipv4, uint16_t port) {
    if (!address || !user_range_writable(address, sizeof(struct net_sockaddr_in))) return -1;
    struct net_sockaddr_in output;
    uint8_t *bytes = (uint8_t *)&output;
    for (size_t i = 0; i < sizeof(output); ++i) bytes[i] = 0;
    output.family = NET_AF_INET;
    network_write_be16(bytes + 2, port);
    network_write_be32(bytes + 4, ipv4);
    *(struct net_sockaddr_in *)address = output;
    return 0;
}
static uint64_t network_owner(void) {
    struct task *task = task_current();
    return task ? task->pid : 0;
}
static int resolve_path(const char *path, char *output) {
    if (!path || !*path || !output) return -1;
    char source[512];
    size_t length = 0;
    if (path[0] == '/') {
        while (path[length] && length < sizeof(source) - 1) {
            source[length] = path[length];
            ++length;
        }
    } else {
        struct task *task = task_current();
        const char *cwd = task ? task->cwd : "/";
        size_t cwd_length = string_length(cwd);
        if (cwd_length + 1 >= sizeof(source)) return -1;
        for (size_t i = 0; i < cwd_length; ++i) source[length++] = cwd[i];
        if (length == 0 || source[length - 1] != '/') source[length++] = '/';
        while (path[length - (cwd_length + (cwd_length && source[cwd_length - 1] != '/' ? 1 : 0))] && length < sizeof(source) - 1) {
            size_t index = length - (cwd_length + (cwd_length && source[cwd_length - 1] != '/' ? 1 : 0));
            source[length++] = path[index];
        }
    }
    if (path[0] == '/' && path[length]) return -1;
    source[length] = 0;
    char segments[64][64];
    size_t counts[64];
    size_t depth = 0;
    size_t position = 0;
    while (position < length) {
        while (source[position] == '/') ++position;
        if (!source[position]) break;
        size_t start = position;
        while (source[position] && source[position] != '/') ++position;
        size_t part = position - start;
        if (part == 1 && source[start] == '.') continue;
        if (part == 2 && source[start] == '.' && source[start + 1] == '.') {
            if (depth) --depth;
            continue;
        }
        if (!part || part >= sizeof(segments[0]) || depth >= 64) return -1;
        for (size_t i = 0; i < part; ++i) segments[depth][i] = source[start + i];
        segments[depth][part] = 0;
        counts[depth] = part;
        ++depth;
    }
    size_t out = 0;
    output[out++] = '/';
    for (size_t i = 0; i < depth; ++i) {
        if (out + counts[i] + (i + 1 < depth ? 1 : 0) >= 256) return -1;
        for (size_t j = 0; j < counts[i]; ++j) output[out++] = segments[i][j];
        if (i + 1 < depth) output[out++] = '/';
    }
    output[out] = 0;
    return 0;
}
static uint64_t sys_getuid(void) {
    struct task *task = task_current();
    return task ? task->ruid : (uint64_t)-1;
}
static uint64_t sys_getppid(void) {
    struct task *task = task_current();
    return task ? task->parent_pid : 0;
}

static uint64_t sys_getgid(void) {
    struct task *task = task_current();
    return task ? task->rgid : (uint64_t)-1;
}

static uint64_t sys_geteuid(void) {
    struct task *task = task_current();
    return task ? task->uid : (uint64_t)-1;
}

static uint64_t sys_getegid(void) {
    struct task *task = task_current();
    return task ? task->gid : (uint64_t)-1;
}

static uint64_t sys_setuid(uint64_t uid) {
    struct task *task = task_current();
    if (!task) return (uint64_t)-1;
    if (task->uid == 0) {
        task->uid = (uint32_t)uid;
        task->ruid = (uint32_t)uid;
        return 0;
    }
    if ((uint32_t)uid != task->ruid && (uint32_t)uid != task->uid) return (uint64_t)-1;
    task->uid = (uint32_t)uid;
    return 0;
}

static uint64_t sys_setgid(uint64_t gid) {
    struct task *task = task_current();
    if (!task) return (uint64_t)-1;
    if (task->uid == 0) {
        task->gid = (uint32_t)gid;
        task->rgid = (uint32_t)gid;
        return 0;
    }
    if ((uint32_t)gid != task->rgid && (uint32_t)gid != task->gid) return (uint64_t)-1;
    task->gid = (uint32_t)gid;
    return 0;
}

static uint64_t sys_write(int descriptor, uint64_t buffer, size_t length) {
    if (length > USER_IO_MAX || (length && !user_range_readable(buffer, length))) return (uint64_t)-1;
    if (descriptor >= NET_FD_BASE) return (uint64_t)net_socket_sendto(descriptor, network_owner(), (const void *)buffer, length, 0, 0, 0, 0);
    if (descriptor == 1 || descriptor == 2 || vfs_is_tty(descriptor)) {
        for (size_t i = 0; i < length; ++i) log_putc(((const char *)buffer)[i]);
        return length;
    }
    if (descriptor < 3) return (uint64_t)-1;
    return (uint64_t)vfs_write(descriptor, (const void *)buffer, length);
}
static uint64_t read_keyboard(uint64_t buffer, size_t length) {
    if (length > USER_IO_MAX || (length && !user_range_writable(buffer, length))) return (uint64_t)-1;
    if (!length) return 0;
    size_t count = 0;
    while (count < length) {
        uint8_t character = atkbd_read_char();
        if (!character) {
            __asm__ volatile("sti; hlt; cli" : : : "memory");
            continue;
        }
        ((char *)buffer)[count++] = (char)character;
        if (character == '\n') break;
    }
    return count;
}
static uint64_t sys_read(int descriptor, uint64_t buffer, size_t length) {
    if (descriptor == 0 || vfs_is_tty(descriptor)) return read_keyboard(buffer, length);
    if (length > USER_IO_MAX || (length && !user_range_writable(buffer, length))) return (uint64_t)-1;
    if (descriptor >= NET_FD_BASE) return (uint64_t)net_socket_recvfrom(descriptor, network_owner(), (void *)buffer, length, 0, 0, NULL, NULL);
    if (descriptor < 3) return (uint64_t)-1;
    return (uint64_t)vfs_read(descriptor, (void *)buffer, length);
}
static uint64_t sys_open(uint64_t path_address, int flags, uint32_t mode) {
    char user_path[USER_STRING_MAX + 1];
    char path[256];
    if (copy_user_string(user_path, path_address, sizeof(user_path)) != 0 || resolve_path(user_path, path) != 0) return (uint64_t)-1;
    return (uint64_t)vfs_open_flags(path, flags, mode);
}
static uint64_t sys_execve(uint64_t path_address, uint64_t argv_address, uint64_t *frame) {
    char user_path[USER_STRING_MAX + 1];
    char path[256];
    char arguments_storage[USER_ARG_MAX][USER_STRING_MAX + 1];
    const char *arguments[USER_ARG_MAX + 1];
    if (copy_user_string(user_path, path_address, sizeof(user_path)) != 0 || resolve_path(user_path, path) != 0) return (uint64_t)-1;
    size_t count = 0;
    if (argv_address) {
        for (; count < USER_ARG_MAX; ++count) {
            uint64_t pointer_address = argv_address + count * sizeof(uint64_t);
            if (!user_range_readable(pointer_address, sizeof(uint64_t))) return (uint64_t)-1;
            uint64_t string_address = *(const uint64_t *)pointer_address;
            if (!string_address) break;
            if (copy_user_string(arguments_storage[count], string_address, sizeof(arguments_storage[count])) != 0) return (uint64_t)-1;
            arguments[count] = arguments_storage[count];
        }
        if (count == USER_ARG_MAX) return (uint64_t)-1;
    }
    arguments[count] = NULL;
    uint64_t *pml4;
    uint64_t entry;
    uint64_t stack;
    uint64_t argc;
    uint64_t argv;
    if (elf_load_path(path, arguments, &pml4, &entry, &stack, &argc, &argv) != 0) return (uint64_t)-1;
    if (task_replace_address_space(pml4) != 0) {
        paging_free_pml4(pml4);
        return (uint64_t)-1;
    }
    struct vfs_stat status;
    if (vfs_stat_path(path, &status) == 0) {
        struct task *task = task_current();
        if (status.mode & 04000) task->uid = status.uid;
        if (status.mode & 02000) task->gid = status.gid;
    }
    for (size_t i = 0; i < 15; ++i) frame[i] = 0;
    frame[9] = argc;
    frame[10] = argv;
    frame[15] = entry;
    frame[16] = 0x23;
    frame[17] = 0x202;
    frame[18] = stack;
    frame[19] = 0x1B;
    return 0;
}
static int copy_stat_to_user(uint64_t address, const struct vfs_stat *status) {
    if (!user_range_writable(address, sizeof(struct user_stat))) return -1;
    struct user_stat output;
    output.inode = status->inode;
    output.size = status->size;
    output.mode = status->mode;
    output.reserved = 0;
    *(struct user_stat *)address = output;
    return 0;
}
static uint64_t sys_stat(uint64_t path_address, uint64_t status_address) {
    char user_path[USER_STRING_MAX + 1];
    char path[256];
    struct vfs_stat status;
    if (copy_user_string(user_path, path_address, sizeof(user_path)) != 0 || resolve_path(user_path, path) != 0 || vfs_stat_path(path, &status) != 0) return (uint64_t)-1;
    return copy_stat_to_user(status_address, &status) == 0 ? 0 : (uint64_t)-1;
}
static uint64_t sys_socket(uint64_t domain, uint64_t type, uint64_t protocol) {
    return (uint64_t)net_socket_create((int)domain, (int)type, (int)protocol, network_owner());
}
static uint64_t sys_bind(uint64_t descriptor, uint64_t address, uint64_t length) {
    uint32_t ipv4;
    uint16_t port;
    if (copy_sockaddr_from_user(address, length, &ipv4, &port) != 0) return (uint64_t)-1;
    return (uint64_t)net_socket_bind((int)descriptor, network_owner(), ipv4, port);
}
static uint64_t sys_listen(uint64_t descriptor, uint64_t backlog) {
    return (uint64_t)net_socket_listen((int)descriptor, network_owner(), (int)backlog);
}
static uint64_t sys_accept(uint64_t descriptor, uint64_t address, uint64_t length_address) {
    uint32_t capacity = 0;
    if (address) {
        if (!length_address || !user_range_readable(length_address, sizeof(uint32_t)) ||
            !user_range_writable(length_address, sizeof(uint32_t)) ||
            !user_range_writable(address, sizeof(struct net_sockaddr_in))) return (uint64_t)-1;
        capacity = *(const uint32_t *)length_address;
        if (capacity < sizeof(struct net_sockaddr_in)) return (uint64_t)-1;
    }
    uint32_t ipv4 = 0;
    uint16_t port = 0;
    int accepted = net_socket_accept((int)descriptor, network_owner(), 0, &ipv4, &port);
    if (accepted < 0) return (uint64_t)-1;
    if (address && (copy_sockaddr_to_user(address, ipv4, port) != 0)) {
        (void)net_socket_close(accepted, network_owner());
        return (uint64_t)-1;
    }
    if (address) *(uint32_t *)length_address = sizeof(struct net_sockaddr_in);
    return (uint64_t)accepted;
}
static uint64_t sys_connect(uint64_t descriptor, uint64_t address, uint64_t length) {
    uint32_t ipv4;
    uint16_t port;
    if (copy_sockaddr_from_user(address, length, &ipv4, &port) != 0) return (uint64_t)-1;
    return (uint64_t)net_socket_connect((int)descriptor, network_owner(), ipv4, port);
}
static uint64_t sys_sendto(uint64_t descriptor, uint64_t buffer, uint64_t length, uint64_t flags, uint64_t address) {
    uint32_t ipv4 = 0;
    uint16_t port = 0;
    if (length > USER_IO_MAX || (length && !user_range_readable(buffer, (size_t)length))) return (uint64_t)-1;
    if (address && copy_sockaddr_from_user(address, sizeof(struct net_sockaddr_in), &ipv4, &port) != 0) return (uint64_t)-1;
    return (uint64_t)net_socket_sendto((int)descriptor, network_owner(), (const void *)buffer, (size_t)length,
                                       (int)flags, address != 0, ipv4, port);
}
static uint64_t sys_recvfrom(uint64_t descriptor, uint64_t buffer, uint64_t length, uint64_t flags, uint64_t address) {
    if (length > USER_IO_MAX || (length && !user_range_writable(buffer, (size_t)length))) return (uint64_t)-1;
    if (address && !user_range_writable(address, sizeof(struct net_sockaddr_in))) return (uint64_t)-1;
    uint32_t ipv4 = 0;
    uint16_t port = 0;
    long result = net_socket_recvfrom((int)descriptor, network_owner(), (void *)buffer, (size_t)length,
                                      (int)flags, address != 0, &ipv4, &port);
    if (result >= 0 && address && copy_sockaddr_to_user(address, ipv4, port) != 0) return (uint64_t)-1;
    return (uint64_t)result;
}
static uint64_t sys_shutdown(uint64_t descriptor, uint64_t how) {
    return (uint64_t)net_socket_shutdown((int)descriptor, network_owner(), (int)how);
}
static uint64_t sys_get_net_config(uint64_t address) {
    struct net_config config;
    if (!user_range_writable(address, sizeof(config)) || net_get_config(&config) != 0) return (uint64_t)-1;
    *(struct net_config *)address = config;
    return 0;
}

static uint64_t sys_ioctl(int descriptor, unsigned long request, uint64_t argument) {
    if (request == ORION_FB_IOCTL_GET_INFO && !user_range_writable(argument, sizeof(struct orion_fb_info))) return (uint64_t)-1;
    return (uint64_t)vfs_ioctl(descriptor, request, (void *)argument);
}

static uint64_t sys_ipc_send(uint64_t receiver, uint64_t address, size_t size) {
    struct task *task = task_current();
    if (!task || size > IPC_MAX_MESSAGE || (size && !user_range_readable(address, size))) return (uint64_t)-1;
    return (uint64_t)ipc_send(task->pid, receiver, (const void *)address, size);
}

static uint64_t sys_ipc_receive(uint64_t sender_filter, uint64_t address, size_t capacity, uint64_t sender_address) {
    struct task *task = task_current();
    if (!task || !capacity || capacity > IPC_MAX_MESSAGE || !user_range_writable(address, capacity)) return (uint64_t)-1;
    if (sender_address && !user_range_writable(sender_address, sizeof(uint64_t))) return (uint64_t)-1;
    return (uint64_t)ipc_receive(task->pid, sender_filter, (void *)address, capacity, sender_address ? (uint64_t *)sender_address : NULL);
}
static uint64_t sys_ipc_try_receive(uint64_t sender_filter, uint64_t address, size_t capacity, uint64_t sender_address) {
    struct task *task = task_current();
    if (!task || !capacity || capacity > IPC_MAX_MESSAGE || !user_range_writable(address, capacity)) return (uint64_t)-1;
    if (sender_address && !user_range_writable(sender_address, sizeof(uint64_t))) return (uint64_t)-1;
    return (uint64_t)ipc_try_receive(task->pid, sender_filter, (void *)address, capacity, sender_address ? (uint64_t *)sender_address : NULL);
}

uint64_t syscall_dispatch(uint64_t number, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t *frame) {
    switch (number) {
        case SYS_WRITE: return sys_write((int)a1, a2, (size_t)a3);
        case SYS_READ: return sys_read((int)a1, a2, (size_t)a3);
        case SYS_OPEN: return sys_open(a1, (int)a2, (uint32_t)a3);
        case SYS_CLOSE: return (uint64_t)(a1 >= NET_FD_BASE ? net_socket_close((int)a1, network_owner()) : vfs_close((int)a1));
        case SYS_LSEEK: return (uint64_t)vfs_seek((int)a1, (int64_t)a2, (int)a3);
        case SYS_FORK: return task_fork(frame);
        case SYS_EXECVE: return sys_execve(a1, a2, frame);
        case SYS_WAIT4: {
            uint32_t *status = NULL;
            if (a2) {
                if (!user_range_writable(a2, sizeof(uint32_t))) return (uint64_t)-1;
                status = (uint32_t *)a2;
            }
            return (uint64_t)task_wait4((int64_t)a1, status, (int)a3);
        }
        case SYS_GETDENTS64:
            if ((size_t)a3 > USER_IO_MAX || !user_range_writable(a2, (size_t)a3)) return (uint64_t)-1;
            return (uint64_t)vfs_getdents((int)a1, (void *)a2, (size_t)a3);
        case SYS_CHDIR: {
            char user_path[USER_STRING_MAX + 1];
            char path[256];
            if (copy_user_string(user_path, a1, sizeof(user_path)) != 0 || resolve_path(user_path, path) != 0 || !vfs_is_directory(path) || !vfs_can_enter(path)) return (uint64_t)-1;
            return (uint64_t)task_set_cwd(path);
        }
        case SYS_GETCWD: {
            struct task *task = task_current();
            size_t length = string_length(task->cwd) + 1;
            if ((size_t)a2 < length || !user_range_writable(a1, length)) return (uint64_t)-1;
            for (size_t i = 0; i < length; ++i) ((char *)a1)[i] = task->cwd[i];
            return a1;
        }
        case SYS_STAT: return sys_stat(a1, a2);
        case SYS_FSTAT: {
            struct vfs_stat status;
            if (vfs_stat_fd((int)a1, &status) != 0 || copy_stat_to_user(a2, &status) != 0) return (uint64_t)-1;
            return 0;
        }
        case SYS_MKDIR: {
            char user_path[USER_STRING_MAX + 1];
            char path[256];
            if (copy_user_string(user_path, a1, sizeof(user_path)) != 0 || resolve_path(user_path, path) != 0) return (uint64_t)-1;
            return (uint64_t)vfs_mkdir(path);
        }
        case SYS_UNLINK: {
            char user_path[USER_STRING_MAX + 1];
            char path[256];
            if (copy_user_string(user_path, a1, sizeof(user_path)) != 0 || resolve_path(user_path, path) != 0) return (uint64_t)-1;
            return (uint64_t)vfs_unlink(path);
        }
        case SYS_GETPID: {
            struct task *task = task_current();
            return task ? task->pid : 0;
        }
        case SYS_GETPPID: return sys_getppid();
        case SYS_EXIT: task_exit((uint32_t)a1); return 0;
        case SYS_YIELD: sched_set_need_resched(); return 0;
        case SYS_DUP: return (uint64_t)vfs_dup((int)a1);
        case SYS_ACCESS: {
            char user_path[USER_STRING_MAX + 1];
            char path[256];
            struct vfs_stat status;
            if (copy_user_string(user_path, a1, sizeof(user_path)) != 0 || resolve_path(user_path, path) != 0) return (uint64_t)-1;
            (void)a2;
            return (uint64_t)vfs_stat_path(path, &status);
        }
        case SYS_GETUID: return sys_getuid();
        case SYS_GETGID: return sys_getgid();
        case SYS_SETUID: return sys_setuid(a1);
        case SYS_SETGID: return sys_setgid(a1);
        case SYS_GETEUID: return sys_geteuid();
        case SYS_GETEGID: return sys_getegid();
        case SYS_CHOWN: {
            char user_path[USER_STRING_MAX + 1];
            char path[256];
            struct task *task = task_current();
            if (!task || task->uid != 0) return (uint64_t)-1;
            if (copy_user_string(user_path, a1, sizeof(user_path)) != 0 || resolve_path(user_path, path) != 0) return (uint64_t)-1;
            return (uint64_t)vfs_chown(path, (uint32_t)a2, (uint32_t)a3);
        }
        case SYS_GETTICKS: return pit_ticks();
        case SYS_MMAP: return (uint64_t)user_mmap(a1, a2, a3, a4, (int)a5, a6);
        case SYS_MUNMAP: return (uint64_t)user_munmap(a1, a2);
        case SYS_SOCKET: return sys_socket(a1, a2, a3);
        case SYS_BIND: return sys_bind(a1, a2, a3);
        case SYS_LISTEN: return sys_listen(a1, a2);
        case SYS_ACCEPT: return sys_accept(a1, a2, a3);
        case SYS_CONNECT: return sys_connect(a1, a2, a3);
        case SYS_SENDTO: return sys_sendto(a1, a2, a3, a4, a5);
        case SYS_RECVFROM: return sys_recvfrom(a1, a2, a3, a4, a5);
        case SYS_SHUTDOWN: return sys_shutdown(a1, a2);
        case SYS_GET_NET_CONFIG: return sys_get_net_config(a1);
        case SYS_DHCP_RENEW: return (uint64_t)net_dhcp_renew();
        case SYS_IOCTL: return sys_ioctl((int)a1, (unsigned long)a2, a3);
        case SYS_IPC_SEND: return sys_ipc_send(a1, a2, (size_t)a3);
        case SYS_IPC_RECEIVE: return sys_ipc_receive(a1, a2, (size_t)a3, a4);
        case SYS_IPC_TRY_RECEIVE: return sys_ipc_try_receive(a1, a2, (size_t)a3, a4);
        case SYS_SHM_CREATE: return (uint64_t)shared_memory_create(task_current(), a1);
        case SYS_SHM_MAP: return (uint64_t)shared_memory_map(task_current(), (int64_t)a1);
        case SYS_SHM_CLOSE: return (uint64_t)shared_memory_close(task_current(), (int64_t)a1);
        default: (void)a4; (void)a5; (void)a6; return (uint64_t)-1;
    }
}
void syscall_init(void) {
    extern void syscall_entry(void);
    idt_set_gate_dpl(0x9E, syscall_entry, 3);
}
