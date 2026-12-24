#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "thread.h"

#include <stdlib.h>
#ifndef _WIN32
#include <time.h>
#endif

typedef struct {
    s7_thread_fn fn;
    void *argument;
} start_info;

#ifdef _WIN32
void s7_mutex_init(s7_mutex *m) { InitializeCriticalSection(m); }
void s7_mutex_destroy(s7_mutex *m) { DeleteCriticalSection(m); }
void s7_mutex_lock(s7_mutex *m) { EnterCriticalSection(m); }
void s7_mutex_unlock(s7_mutex *m) { LeaveCriticalSection(m); }

static DWORD WINAPI trampoline(LPVOID p) {
    start_info info = *(start_info *)p;
    free(p);
    info.fn(info.argument);
    return 0;
}

bool s7_thread_start(s7_thread *t, s7_thread_fn fn, void *argument) {
    start_info *info = malloc(sizeof *info);
    if (!info) return false;
    info->fn = fn;
    info->argument = argument;
    *t = CreateThread(NULL, 0, trampoline, info, 0, NULL);
    if (!*t) {
        free(info);
        return false;
    }
    return true;
}

void s7_thread_join(s7_thread t) {
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}

uint64_t s7_now_ms(void) { return (uint64_t)GetTickCount64(); }
void s7_sleep_ms(unsigned ms) { Sleep(ms); }
#else
void s7_mutex_init(s7_mutex *m) { pthread_mutex_init(m, NULL); }
void s7_mutex_destroy(s7_mutex *m) { pthread_mutex_destroy(m); }
void s7_mutex_lock(s7_mutex *m) { pthread_mutex_lock(m); }
void s7_mutex_unlock(s7_mutex *m) { pthread_mutex_unlock(m); }

static void *trampoline(void *p) {
    start_info info = *(start_info *)p;
    free(p);
    info.fn(info.argument);
    return NULL;
}

bool s7_thread_start(s7_thread *t, s7_thread_fn fn, void *argument) {
    start_info *info = malloc(sizeof *info);
    if (!info) return false;
    info->fn = fn;
    info->argument = argument;
    if (pthread_create(t, NULL, trampoline, info) != 0) {
        free(info);
        return false;
    }
    return true;
}

void s7_thread_join(s7_thread t) { pthread_join(t, NULL); }

uint64_t s7_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

void s7_sleep_ms(unsigned ms) {
    struct timespec ts = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L};
    while (nanosleep(&ts, &ts) != 0) {
    }
}
#endif

int s7_ms_left(uint64_t started, int timeout_ms) {
    if (timeout_ms < 0) return -1;
    uint64_t passed = s7_now_ms() - started;
    return passed >= (uint64_t)timeout_ms ? 0 : timeout_ms - (int)passed;
}
