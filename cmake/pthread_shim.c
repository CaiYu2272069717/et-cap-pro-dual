#include "pthread.h"

#include <errno.h>
#include <process.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/timeb.h>

typedef struct thread_start {
  void *(*fn)(void *);
  void *arg;
  void *ret;
} thread_start_t;

static unsigned __stdcall pthread_entry(void *opaque) {
  thread_start_t *start = (thread_start_t *)opaque;
  start->ret = start->fn(start->arg);
  return 0;
}

int pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*start_routine)(void *), void *arg) {
  (void)attr;
  thread_start_t *start = (thread_start_t *)calloc(1, sizeof(*start));
  if (!start) {
    return ENOMEM;
  }
  start->fn = start_routine;
  start->arg = arg;

  uintptr_t handle = _beginthreadex(NULL, 0, pthread_entry, start, 0, NULL);
  if (!handle) {
    free(start);
    return errno ? errno : EAGAIN;
  }

  *thread = (HANDLE)handle;
  return 0;
}

int pthread_join(pthread_t thread, void **retval) {
  DWORD wait_result = WaitForSingleObject(thread, INFINITE);
  if (wait_result != WAIT_OBJECT_0) {
    return EINVAL;
  }
  if (retval) {
    *retval = NULL;
  }
  CloseHandle(thread);
  return 0;
}

int pthread_detach(pthread_t thread) {
  CloseHandle(thread);
  return 0;
}

int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr) {
  (void)attr;
  InitializeCriticalSection(mutex);
  return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *mutex) {
  DeleteCriticalSection(mutex);
  return 0;
}

int pthread_mutex_lock(pthread_mutex_t *mutex) {
  EnterCriticalSection(mutex);
  return 0;
}

int pthread_mutex_unlock(pthread_mutex_t *mutex) {
  LeaveCriticalSection(mutex);
  return 0;
}

int pthread_cond_init(pthread_cond_t *cond, const pthread_condattr_t *attr) {
  (void)attr;
  InitializeConditionVariable(cond);
  return 0;
}

int pthread_cond_destroy(pthread_cond_t *cond) {
  (void)cond;
  return 0;
}

int pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex) {
  return SleepConditionVariableCS(cond, mutex, INFINITE) ? 0 : (int)GetLastError();
}

static DWORD milliseconds_until(const struct timespec *abstime) {
  struct _timeb now;
  _ftime(&now);

  int64_t now_ms = ((int64_t)now.time * 1000) + now.millitm;
  int64_t target_ms = ((int64_t)abstime->tv_sec * 1000) + (abstime->tv_nsec / 1000000);
  if (target_ms <= now_ms) {
    return 0;
  }

  int64_t delta = target_ms - now_ms;
  return delta > (int64_t)INFINITE - 1 ? INFINITE - 1 : (DWORD)delta;
}

int pthread_cond_timedwait(pthread_cond_t *cond, pthread_mutex_t *mutex, const struct timespec *abstime) {
  DWORD timeout_ms = milliseconds_until(abstime);
  if (SleepConditionVariableCS(cond, mutex, timeout_ms)) {
    return 0;
  }

  DWORD err = GetLastError();
  return err == ERROR_TIMEOUT ? ETIMEDOUT : (int)err;
}

int pthread_cond_signal(pthread_cond_t *cond) {
  WakeConditionVariable(cond);
  return 0;
}

int pthread_cond_broadcast(pthread_cond_t *cond) {
  WakeAllConditionVariable(cond);
  return 0;
}

int sched_yield(void) {
  return (int)SwitchToThread();
}

unsigned int pcthread_get_num_procs(void) {
  SYSTEM_INFO sysinfo;
  GetSystemInfo(&sysinfo);
  return sysinfo.dwNumberOfProcessors;
}

void ms_to_timespec(struct timespec *ts, unsigned int ms) {
  if (ts == NULL) {
    return;
  }
  ts->tv_sec = (time_t)(ms / 1000) + time(NULL);
  ts->tv_nsec = (long)((ms % 1000) * 1000000);
}

unsigned int timespec_to_ms(const struct timespec *abstime) {
  if (abstime == NULL) {
    return INFINITE;
  }
  time_t now = time(NULL);
  if (abstime->tv_sec < now) {
    return 0;
  }
  uint64_t ms = (uint64_t)(abstime->tv_sec - now) * 1000ull + (uint64_t)(abstime->tv_nsec / 1000000);
  return ms > INFINITE ? INFINITE : (unsigned int)ms;
}
