#ifndef _PTHREAD_H
#define _PTHREAD_H

/* Minimal pthreads-совместимый API DeltaOS (TODO 1.5.2).
 * Реализация — programs/common/libdelta.c поверх syscall/sysret; потоки
 * разделяют адресное пространство процесса, но имеют собственный стек,
 * TLS-слоты и задачу планировщика. */

#include <stdint.h>
#include <stddef.h>

typedef int pthread_t;
typedef int pthread_key_t;

typedef struct {
    unsigned stack_size;
} pthread_attr_t;

typedef struct {
    int handle;
} pthread_mutex_t;

#define PTHREAD_MUTEX_INITIALIZER { 0 }
#define PTHREAD_KEYS_MAX 16

int pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                   void *(*start_routine)(void *), void *arg);
void pthread_exit(void *retval) __attribute__((noreturn));
int pthread_join(pthread_t thread, void **retval);
int pthread_detach(pthread_t thread);
pthread_t pthread_self(void);
int pthread_equal(pthread_t t1, pthread_t t2);

int pthread_attr_init(pthread_attr_t *attr);
int pthread_attr_destroy(pthread_attr_t *attr);
int pthread_attr_setstacksize(pthread_attr_t *attr, size_t stacksize);

int pthread_mutex_init(pthread_mutex_t *mutex, const void *attr);
int pthread_mutex_lock(pthread_mutex_t *mutex);
int pthread_mutex_trylock(pthread_mutex_t *mutex);
int pthread_mutex_unlock(pthread_mutex_t *mutex);
int pthread_mutex_destroy(pthread_mutex_t *mutex);

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *));
int pthread_key_delete(pthread_key_t key);
int pthread_setspecific(pthread_key_t key, const void *value);
void *pthread_getspecific(pthread_key_t key);

#endif /* _PTHREAD_H */
