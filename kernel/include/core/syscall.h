#ifndef MYOS_SYSCALL_H
#define MYOS_SYSCALL_H

#include <stddef.h>
#include <stdint.h>
#include <core/process.h>

/* 36 Unix-like system calls */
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

void syscall_init_cpu(uint32_t cpu_index);
void usermode_enter(uint64_t entry_rip, uint64_t user_rsp, uint64_t pml4_phys);
pid_t usermode_spawn(const char *name, const void *code, size_t code_size);

#endif
