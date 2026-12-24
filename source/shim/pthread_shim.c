/*
 * pthread_shim.c -- bionic's pthread objects are 4 bytes each and may be
 * statically initialised.  Each one is treated as a slot holding a pointer
 * to the real object, created on first use.
 */
#include <pthread.h>
#include <semaphore.h>
#include <stdlib.h>
#include <string.h>
#include <sched.h>

#include "shim.h"

#define MIN_STACK (512 * 1024)

static pthread_mutex_t init_lock = PTHREAD_MUTEX_INITIALIZER;

/* bionic static initialisers */
#define BIONIC_MUTEX_NORMAL 0
#define BIONIC_MUTEX_RECURSIVE 0x4000
#define BIONIC_MUTEX_ERRORCHECK 0x8000

static pthread_mutex_t *new_mutex(int recursive) {
	pthread_mutex_t *m = malloc(sizeof(*m));
	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	if (recursive)
		pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(m, &attr);
	pthread_mutexattr_destroy(&attr);
	return m;
}

static pthread_mutex_t *get_mutex(uintptr_t *slot) {
	uintptr_t v = *slot;
	if (v == BIONIC_MUTEX_NORMAL || v == BIONIC_MUTEX_RECURSIVE || v == BIONIC_MUTEX_ERRORCHECK) {
		pthread_mutex_lock(&init_lock);
		v = *slot;
		if (v == BIONIC_MUTEX_NORMAL || v == BIONIC_MUTEX_RECURSIVE || v == BIONIC_MUTEX_ERRORCHECK)
			*slot = (uintptr_t)new_mutex(v == BIONIC_MUTEX_RECURSIVE);
		pthread_mutex_unlock(&init_lock);
	}
	return (pthread_mutex_t *)*slot;
}

int pthread_mutexattr_init_shim(int *attr) { *attr = 0; return 0; }
int pthread_mutexattr_settype_shim(int *attr, int type) { *attr = type; return 0; }

int pthread_mutex_init_shim(uintptr_t *slot, const int *attr) {
	*slot = (uintptr_t)new_mutex(attr && *attr == 1 /* PTHREAD_MUTEX_RECURSIVE */);
	return 0;
}

int pthread_mutex_destroy_shim(uintptr_t *slot) {
	uintptr_t v = *slot;
	if (v != BIONIC_MUTEX_NORMAL && v != BIONIC_MUTEX_RECURSIVE && v != BIONIC_MUTEX_ERRORCHECK) {
		pthread_mutex_destroy((pthread_mutex_t *)v);
		free((void *)v);
	}
	*slot = 0;
	return 0;
}

int pthread_mutex_lock_shim(uintptr_t *slot) { return pthread_mutex_lock(get_mutex(slot)); }
int pthread_mutex_trylock_shim(uintptr_t *slot) { return pthread_mutex_trylock(get_mutex(slot)); }
int pthread_mutex_unlock_shim(uintptr_t *slot) { return pthread_mutex_unlock(get_mutex(slot)); }

static pthread_cond_t *get_cond(uintptr_t *slot) {
	if (!*slot) {
		pthread_mutex_lock(&init_lock);
		if (!*slot) {
			pthread_cond_t *c = malloc(sizeof(*c));
			pthread_cond_init(c, NULL);
			*slot = (uintptr_t)c;
		}
		pthread_mutex_unlock(&init_lock);
	}
	return (pthread_cond_t *)*slot;
}

int pthread_cond_init_shim(uintptr_t *slot, const void *attr) {
	(void)attr;
	*slot = 0;
	get_cond(slot);
	return 0;
}

int pthread_cond_destroy_shim(uintptr_t *slot) {
	if (*slot) {
		pthread_cond_destroy((pthread_cond_t *)*slot);
		free((void *)*slot);
		*slot = 0;
	}
	return 0;
}

int pthread_cond_broadcast_shim(uintptr_t *slot) { return pthread_cond_broadcast(get_cond(slot)); }
int pthread_cond_wait_shim(uintptr_t *slot, uintptr_t *mutex) { return pthread_cond_wait(get_cond(slot), get_mutex(mutex)); }

int sem_init_shim(uintptr_t *slot, int pshared, unsigned value) {
	sem_t *s = malloc(sizeof(*s));
	(void)pshared;
	sem_init(s, 0, value);
	*slot = (uintptr_t)s;
	return 0;
}

int sem_destroy_shim(uintptr_t *slot) {
	if (*slot) {
		sem_destroy((sem_t *)*slot);
		free((void *)*slot);
		*slot = 0;
	}
	return 0;
}

int sem_post_shim(uintptr_t *slot) { return sem_post((sem_t *)*slot); }
int sem_wait_shim(uintptr_t *slot) { return sem_wait((sem_t *)*slot); }

/* bionic's pthread_attr_t */
typedef struct {
	uint32_t flags;
	void *stack_base;
	uint32_t stack_size;
	uint32_t guard_size;
	int32_t sched_policy;
	int32_t sched_priority;
} bionic_attr;

int pthread_attr_init_shim(bionic_attr *attr) {
	memset(attr, 0, sizeof(*attr));
	attr->stack_size = 1024 * 1024;
	return 0;
}

int pthread_attr_setdetachstate_shim(bionic_attr *attr, int state) {
	attr->flags = (attr->flags & ~1u) | (state ? 1 : 0); /* PTHREAD_CREATE_DETACHED == 1 */
	return 0;
}

int pthread_attr_setstacksize_shim(bionic_attr *attr, uint32_t size) {
	attr->stack_size = size;
	return 0;
}

int pthread_create_shim(uint32_t *thread, const bionic_attr *battr, void *(*fn)(void *), void *arg) {
	pthread_attr_t attr;
	pthread_t t;
	size_t stack = battr ? battr->stack_size : 1024 * 1024;

	if (stack < MIN_STACK)
		stack = MIN_STACK;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, stack);
	if (battr && (battr->flags & 1))
		pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	int r = pthread_create(&t, &attr, fn, arg);
	pthread_attr_destroy(&attr);
	if (r == 0 && thread) {
		_Static_assert(sizeof(pthread_t) == sizeof(uint32_t), "pthread_t must fit bionic's");
		memcpy(thread, &t, sizeof(uint32_t));
	}
	return r;
}

uint32_t pthread_self_shim(void) {
	pthread_t t = pthread_self();
	uint32_t v;
	memcpy(&v, &t, sizeof(v));
	return v;
}

int pthread_key_create_shim(uint32_t *key, void (*dtor)(void *)) {
	pthread_key_t k;
	int r = pthread_key_create(&k, dtor);
	if (r == 0)
		*key = (uint32_t)k;
	return r;
}

void *pthread_getspecific_shim(uint32_t key) { return pthread_getspecific((pthread_key_t)key); }
int pthread_setspecific_shim(uint32_t key, const void *value) { return pthread_setspecific((pthread_key_t)key, value); }

typedef struct {
	void *prev;
	void (*routine)(void *);
	void *arg;
} bionic_cleanup;

void pthread_cleanup_push_shim(bionic_cleanup *c, void (*routine)(void *), void *arg) {
	c->prev = NULL;
	c->routine = routine;
	c->arg = arg;
}

void pthread_cleanup_pop_shim(bionic_cleanup *c, int execute) {
	if (execute && c->routine)
		c->routine(c->arg);
}

int sched_yield_shim(void) { return sched_yield(); }

int pthread_key_delete_shim(uint32_t key) { return pthread_key_delete((pthread_key_t)key); }

/* ---- what the newer games add -------------------------------------------- */

int pthread_mutexattr_destroy_shim(int *attr) { (void)attr; return 0; }
int pthread_equal_shim(uint32_t a, uint32_t b) { return a == b; }
int pthread_cond_signal_shim(uintptr_t *slot) { return pthread_cond_signal(get_cond(slot)); }

/* bionic's timespec is two 32-bit fields */
int pthread_cond_timedwait_shim(uintptr_t *slot, uintptr_t *mutex, const int32_t *until) {
	struct timespec ts;
	ts.tv_sec = until[0];
	ts.tv_nsec = until[1];
	return pthread_cond_timedwait(get_cond(slot), get_mutex(mutex), &ts);
}

static pthread_t to_thread(uint32_t v) {
	pthread_t t;
	memcpy(&t, &v, sizeof(v));
	return t;
}
int pthread_join_shim(uint32_t thread, void **ret) { return pthread_join(to_thread(thread), ret); }
int pthread_detach_shim(uint32_t thread) { return pthread_detach(to_thread(thread)); }

/* bionic's pthread_once_t is an int starting at 0 */
int pthread_once_shim(volatile int *once, void (*fn)(void)) {
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static pthread_cond_t done = PTHREAD_COND_INITIALIZER;
	pthread_mutex_lock(&lock);
	while (*once == 1)
		pthread_cond_wait(&done, &lock);
	if (*once == 0) {
		*once = 1;
		pthread_mutex_unlock(&lock);
		fn();
		pthread_mutex_lock(&lock);
		*once = 2;
		pthread_cond_broadcast(&done);
	}
	pthread_mutex_unlock(&lock);
	return 0;
}
