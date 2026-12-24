#ifndef MYOS_SCHEDULER_H
#define MYOS_SCHEDULER_H

#include <stdbool.h>
#include <stdint.h>
#include <core/process.h>

#define SCHED_MAX_TASKS       64
#define SCHED_STACK_SIZE      16384
#define SCHED_ANY_CPU         0xFFFFFFFFu
#define SCHED_TIMESLICE_TICKS 5u

enum task_state {
    TASK_UNUSED = 0,
    TASK_READY,
    TASK_RUNNING,
    TASK_SWITCHING,
    TASK_BLOCKED,
    TASK_DEAD
};

typedef void (*task_entry_t)(void *arg);

struct sched_task {
    int32_t id;
    pid_t pid;
    char name[32];
    enum task_state state;
    uint32_t cpu_affinity;
    uint32_t running_on_cpu;
    uint64_t rsp;
    uint8_t *stack_base;
    task_entry_t entry;
    void *arg;
    uint64_t ticks_ran;
    uint64_t slice_ticks;
};

void scheduler_init(void);
int32_t scheduler_spawn(
    const char *name,
    pid_t pid,
    task_entry_t entry,
    void *arg,
    uint32_t cpu_affinity
);
void scheduler_yield(void);
void scheduler_ap_idle_loop(void);
uint32_t scheduler_active_task_count(void);
struct sched_task *scheduler_current_task(void);

#endif
