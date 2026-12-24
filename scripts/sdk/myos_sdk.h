#ifndef MYOS_SDK_H
#define MYOS_SDK_H

#include <stddef.h>
#include <stdint.h>

#define SYS_EXIT            0ULL
#define SYS_WRITE           1ULL
#define SYS_READ            2ULL
#define SYS_OPEN            3ULL
#define SYS_CLOSE           4ULL
#define SYS_GETPID          5ULL
#define SYS_GETPPID         6ULL
#define SYS_YIELD           7ULL
#define SYS_SLEEP_MS        8ULL
#define SYS_BRK             9ULL
#define SYS_MMAP            10ULL
#define SYS_MUNMAP          11ULL
#define SYS_KILL            12ULL
#define SYS_WAITPID         13ULL
#define SYS_GETUID          14ULL
#define SYS_SETUID          15ULL
#define SYS_GETGID          16ULL
#define SYS_SETGID          17ULL
#define SYS_GETEUID         18ULL
#define SYS_GETEGID         19ULL
#define SYS_UNAME           20ULL
#define SYS_UPTIME          21ULL
#define SYS_GETTIMEOFDAY    22ULL
#define SYS_GETCWD          23ULL
#define SYS_CHDIR           24ULL
#define SYS_UMASK           25ULL
#define SYS_SYSINFO         26ULL
#define SYS_GETCPU          27ULL
#define SYS_NICE            28ULL
#define SYS_SIGPENDING      29ULL
#define SYS_SPAWN_ELF       30ULL
#define SYS_GUI_WIN_CREATE  31ULL
#define SYS_GUI_WIN_DESTROY 32ULL
#define SYS_GUI_WIN_MOVE    33ULL
#define SYS_REBOOT          34ULL
#define SYS_SHUTDOWN        35ULL

struct myos_utsname {
    char sysname[32];
    char nodename[32];
    char release[32];
    char version[32];
    char machine[32];
};

struct myos_timeval {
    uint64_t tv_sec;
    uint64_t tv_usec;
};

struct myos_sysinfo {
    uint64_t total_ram_bytes;
    uint64_t free_ram_bytes;
    uint64_t heap_used_bytes;
    uint32_t cpu_count;
    uint32_t online_cpus;
    uint32_t active_tasks;
    uint64_t uptime_ms;
};

static inline uint64_t syscall0(uint64_t num)
{
    uint64_t ret;
    __asm__ volatile(
        "syscall"
        : "=a"(ret)
        : "a"(num)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t syscall1(uint64_t num, uint64_t a1)
{
    uint64_t ret;
    __asm__ volatile(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t syscall2(uint64_t num, uint64_t a1, uint64_t a2)
{
    uint64_t ret;
    __asm__ volatile(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t syscall3(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3)
{
    uint64_t ret;
    __asm__ volatile(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline uint64_t syscall4(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4)
{
    uint64_t ret;
    register uint64_t r10 __asm__("r10") = a4;
    __asm__ volatile(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3), "r"(r10)
        : "rcx", "r11", "memory"
    );
    return ret;
}

static inline void sys_exit(int code)
{
    syscall1(SYS_EXIT, (uint64_t)code);
    for (;;) {}
}

static inline long sys_write(int fd, const void *buf, size_t len)
{
    return (long)syscall3(SYS_WRITE, (uint64_t)fd, (uint64_t)(uintptr_t)buf, (uint64_t)len);
}

static inline int32_t sys_getpid(void)
{
    return (int32_t)syscall0(SYS_GETPID);
}

static inline int32_t sys_getppid(void)
{
    return (int32_t)syscall0(SYS_GETPPID);
}

static inline void sys_yield(void)
{
    (void)syscall0(SYS_YIELD);
}

static inline void sys_sleep_ms(uint64_t ms)
{
    (void)syscall1(SYS_SLEEP_MS, ms);
}

static inline uint64_t sys_brk(uint64_t addr)
{
    return syscall1(SYS_BRK, addr);
}

static inline void *sys_mmap(void *addr, size_t len, uint64_t prot)
{
    return (void *)(uintptr_t)syscall3(SYS_MMAP, (uint64_t)(uintptr_t)addr, (uint64_t)len, prot);
}

static inline int sys_munmap(void *addr, size_t len)
{
    return (int)syscall2(SYS_MUNMAP, (uint64_t)(uintptr_t)addr, (uint64_t)len);
}

static inline int sys_uname(struct myos_utsname *u)
{
    return (int)syscall1(SYS_UNAME, (uint64_t)(uintptr_t)u);
}

static inline int sys_sysinfo(struct myos_sysinfo *info)
{
    return (int)syscall1(SYS_SYSINFO, (uint64_t)(uintptr_t)info);
}

static inline uint32_t sys_getcpu(void)
{
    return (uint32_t)syscall0(SYS_GETCPU);
}

static inline uint64_t sys_uptime(void)
{
    return syscall0(SYS_UPTIME);
}

static inline uint32_t sys_gui_win_create(int x, int y, uint16_t w, uint16_t h, const char *title)
{
    uint64_t wh = ((uint64_t)h << 16) | (uint64_t)w;
    return (uint32_t)syscall4(SYS_GUI_WIN_CREATE, (uint64_t)x, (uint64_t)y, wh, (uint64_t)(uintptr_t)title);
}

static inline int sys_gui_win_destroy(uint32_t win_id)
{
    return (int)syscall1(SYS_GUI_WIN_DESTROY, (uint64_t)win_id);
}

static inline int sys_gui_win_move(uint32_t win_id, int x, int y)
{
    return (int)syscall3(SYS_GUI_WIN_MOVE, (uint64_t)win_id, (uint64_t)x, (uint64_t)y);
}

static inline void sdk_print(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    sys_write(1, s, n);
}

static inline void sdk_print_dec(uint64_t val)
{
    char buf[24];
    int i = 0;
    if (val == 0) {
        sdk_print("0");
        return;
    }
    while (val > 0 && i < 23) {
        buf[i++] = (char)('0' + (val % 10));
        val /= 10;
    }
    char out[24];
    for (int j = 0; j < i; j++)
        out[j] = buf[i - 1 - j];
    out[i] = '\0';
    sdk_print(out);
}

#endif
