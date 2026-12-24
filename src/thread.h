/* Threads and mutexes on POSIX and Windows (C11 <threads.h> is missing on macOS and older MSVC). */
#ifndef S7_THREAD_H
#define S7_THREAD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
typedef CRITICAL_SECTION s7_mutex;
typedef HANDLE s7_thread;
#else
#include <pthread.h>
typedef pthread_mutex_t s7_mutex;
typedef pthread_t s7_thread;
#endif

typedef void (*s7_thread_fn)(void *argument);

void s7_mutex_init(s7_mutex *m);
void s7_mutex_destroy(s7_mutex *m);
void s7_mutex_lock(s7_mutex *m);
void s7_mutex_unlock(s7_mutex *m);
/* Start fn(argument) on a new thread; false when it could not start. */
bool s7_thread_start(s7_thread *t, s7_thread_fn fn, void *argument);
void s7_thread_join(s7_thread t);
/* A monotonic clock in milliseconds, and a sleep. */
uint64_t s7_now_ms(void);
/* What is left of timeout_ms since `started`, at least 0; a negative timeout never ends (-1). */
int s7_ms_left(uint64_t started, int timeout_ms);
void s7_sleep_ms(unsigned ms);

#endif
