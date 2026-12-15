#ifndef _SEMAPHORE_H
#define _SEMAPHORE_H

/* POSIX-подобные семафоры DeltaOS (TODO 1.5.2); handle — kernel-объект
 * из thread.c, ожидание блокирует поток через yield. */

typedef struct {
    int handle;
} sem_t;

int sem_init(sem_t *sem, int pshared, unsigned value);
int sem_destroy(sem_t *sem);
int sem_wait(sem_t *sem);
int sem_trywait(sem_t *sem);
int sem_post(sem_t *sem);

#endif /* _SEMAPHORE_H */
