#ifndef MYOS_PROCESS_H
#define MYOS_PROCESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int32_t pid_t;

#define PID_INVALID    (-1)
#define PID_KERNEL     0
#define PID_COMPOSITOR 1

#define PROCESS_MAX_COUNT 32
#define PROCESS_NAME_MAX  32

enum process_state {
    PROC_UNUSED = 0,
    PROC_READY,
    PROC_RUNNING,
    PROC_EXITED,
    PROC_KILLED
};

struct process {
    pid_t pid;
    pid_t ppid;
    char name[PROCESS_NAME_MAX];
    enum process_state state;
    int exit_code;
    bool critical;

    uint32_t uid;
    uint32_t gid;
    uint32_t euid;
    uint32_t egid;
    uint32_t umask;
    int64_t nice;
    uint32_t pending_signals;

    uint64_t pml4_phys;
    uint64_t brk_base;
    uint64_t brk_current;
    uint64_t mmap_next;
    uint64_t start_ticks;
    char cwd[128];
};

typedef void (*process_cleanup_hook_t)(pid_t pid);

void process_system_init(void);
void process_set_cleanup_hook(process_cleanup_hook_t hook);
pid_t process_create_with_pid(pid_t desired_pid, const char *name, bool critical);
pid_t process_create(const char *name, bool critical);
struct process *process_get(pid_t pid);
pid_t process_current_pid(void);
void process_set_current(pid_t pid);
bool process_is_alive(pid_t pid);
void process_exit(pid_t pid, int exit_code);
void process_kill(pid_t pid, int reason);
void process_panic(const char *message, pid_t pid, int code);

#endif
