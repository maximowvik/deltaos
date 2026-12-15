/* Host tests for the process manager (TODO 1.5.1). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/process.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int entry_a(void *arg) { (void)arg; return 11; }
static int entry_b(void *arg) { (void)arg; return 22; }

static int test_init_fork_table(void)
{
    proc_init();
    CHECK(proc_count() == 1, "init count");
    const process_t *init = proc_find(PROC_PID_INIT);
    CHECK(init && init->pid == 1 && init->ppid == 0 && init->pgid == 1 &&
          init->state == PROC_STATE_RUNNING && init->task_id == 1 &&
          init->priority == 120 && strcmp(init->name, "init") == 0,
          "init process record");
    CHECK(proc_current_pid() == 1 && proc_last_exit_status() == 0,
          "init current/last status");
    CHECK(proc_find(2) == 0, "pid 2 absent initially");
    CHECK(proc_at(-1) == 0 && proc_at(PROC_MAX) == 0, "bad slot bounds");
    CHECK(proc_find(999) == 0 && proc_task_id(999) == -1, "unknown pid");
    CHECK(proc_fork(999) == -1, "fork unknown parent");

    int c = proc_fork(1);
    CHECK(c == 2, "fork child pid");
    const process_t *child = proc_find(c);
    CHECK(child && child->ppid == 1 && child->pgid == 1 &&
          child->state == PROC_STATE_READY && child->task_id == 0 &&
          child->priority == 120 && strcmp(child->name, "init") == 0,
          "forked child inherits parent metadata");

    while (proc_count() < PROC_MAX) {
        CHECK(proc_fork(1) > 0, "fill process table");
    }
    CHECK(proc_count() == PROC_MAX, "process table full");
    CHECK(proc_fork(1) == -1, "fork rejects full table");
    CHECK(proc_exit(2, 0) == 0, "exit child slot 2");
    int status = -1;
    CHECK(proc_wait(1, 2, &status) == 2 && status == 0, "reap child slot 2");
    CHECK(proc_count() == PROC_MAX - 1, "count after reap");
    CHECK(proc_fork(1) > 0, "slot reusable after reap");
    return 0;
}

static int test_exec_and_exit(void)
{
    proc_init();
    int p = proc_fork(1);
    CHECK(proc_exec(p, "worker", entry_a, (void *)0x1234) == 0, "exec child");
    const process_t *r = proc_find(p);
    CHECK(r && strcmp(r->name, "worker") == 0 && r->entry == entry_a &&
          r->arg == (void *)0x1234 && r->state == PROC_STATE_READY &&
          r->exit_code == 0 && r->ppid == 1 && r->pgid == 1,
          "exec replaces image, keeps identity");
    CHECK(proc_exec(p, "bad", 0, 0) == -1, "exec rejects NULL entry");
    CHECK(proc_exec(999, "bad", entry_a, 0) == -1, "exec unknown pid");

    CHECK(proc_exit(p, 37) == 0, "exit stores status");
    r = proc_find(p);
    CHECK(r && r->state == PROC_STATE_ZOMBIE && r->exit_code == 37,
          "zombie state/status");
    CHECK(proc_exec(p, "late", entry_b, 0) == -1,
          "exec rejects zombie process");
    int status = -1;
    CHECK(proc_wait(1, p, &status) == p && status == 37, "wait specific pid");
    CHECK(proc_find(p) == 0, "wait reaps zombie");
    CHECK(proc_wait(1, p, &status) == -1, "wait unknown pid");
    return 0;
}

static int test_reparent_and_any_wait(void)
{
    proc_init();
    int parent = proc_fork(1);
    int child = proc_fork(parent);
    CHECK(proc_getppid(parent) == 1 && proc_getppid(child) == parent,
          "parent/child ppids");
    CHECK(proc_exit(parent, 42) == 0, "parent exits");
    CHECK(proc_find(child)->ppid == 1, "child reparented to init");

    int status = -1;
    CHECK(proc_wait(1, 0, &status) == parent && status == 42,
          "init waits any and gets parent status");
    CHECK(proc_wait(1, 0, &status) == 0, "any wait blocks with live child");
    CHECK(proc_wait(1, parent, &status) == -1, "specific wait after reap");
    CHECK(proc_exit(child, 9) == 0, "child exits");
    CHECK(proc_wait(1, 0, &status) == child && status == 9,
          "init reaps reparented child");
    CHECK(proc_wait(1, 0, &status) == -1, "no children left");
    return 0;
}

static int test_process_groups(void)
{
    proc_init();
    int p2 = proc_fork(1);
    int p3 = proc_fork(1);
    int p4 = proc_fork(1);
    CHECK(proc_setpgid(1, p2, 0) == 0 && proc_getpgid(p2) == p2,
          "create own process group");
    CHECK(proc_group_count(p2) == 1, "group count 1");
    CHECK(proc_setpgid(1, p3, p2) == 0 && proc_getpgid(p3) == p2,
          "join existing group");
    CHECK(proc_group_count(p2) == 2, "group count 2");
    CHECK(proc_setpgid(1, p4, 99999) == -1, "join nonexistent group fails");
    CHECK(proc_setpgid(p2, p3, 0) == -1, "cannot change non-child pgid");
    CHECK(proc_setpgid(p3, 0, 0) == 0 && proc_getpgid(p3) == p3,
          "self creates own group");
    CHECK(proc_group_count(p2) == 1, "original group count back to 1");
    CHECK(proc_setpgid(1, p4, p2) == 0 && proc_getpgid(p4) == p2,
          "child joins parent-created group");
    CHECK(proc_getppid(1) == 0 && proc_getppid(999) == -1,
          "getppid values");
    CHECK(proc_getpgid(999) == -1 && proc_group_count(0) == 0,
          "invalid group queries");

    CHECK(proc_exit(p2, 7) == 0, "group member p2 exits");
    int status = 0;
    CHECK(proc_wait(1, -p2, &status) == p2 && status == 7,
          "wait by negative pgid reaps p2");
    CHECK(proc_wait(1, -p2, &status) == 0,
          "wait by pgid blocks while p4 lives");
    CHECK(proc_exit(p4, 8) == 0, "group member p4 exits");
    CHECK(proc_wait(1, -p2, &status) == p4 && status == 8,
          "wait by pgid reaps p4");
    CHECK(proc_wait(1, -p2, &status) == -1,
          "wait by empty group returns -1");
    CHECK(proc_group_count(p2) == 0, "empty group count");
    return 0;
}

static int test_binding_and_current(void)
{
    proc_init();
    int p = proc_fork(1);
    CHECK(proc_bind_task(p, 5) == 0 && proc_task_id(p) == 5,
          "bind task id");
    CHECK(proc_bind_task(999, 5) == -1 && proc_bind_task(p, -1) == -1,
          "bad bind rejected");

    proc_set_host_current(p);
    CHECK(proc_current_pid() == p, "host current pid");
    proc_exit_current(13);
    CHECK(proc_find(p)->state == PROC_STATE_ZOMBIE &&
          proc_find(p)->exit_code == 13, "worker exit via current");
    proc_set_host_current(1);
    proc_exit_current(5);
    CHECK(proc_last_exit_status() == 5, "init exit records last status");
    CHECK(proc_find(1)->state == PROC_STATE_RUNNING,
          "init process stays running");
    return 0;
}

int main(void)
{
    if (test_init_fork_table() != 0)
        return 1;
    if (test_exec_and_exit() != 0)
        return 1;
    if (test_reparent_and_any_wait() != 0)
        return 1;
    if (test_process_groups() != 0)
        return 1;
    if (test_binding_and_current() != 0)
        return 1;
    printf("PASS: process fork, exec, wait, exit, groups and reparenting\n");
    return 0;
}
