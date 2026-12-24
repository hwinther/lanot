/* The thread functions that libstdc++, libgcc and newlib refer to. There is one thread, so each has nothing to do. No header
 * declares them here, because the parameters do not matter. The ESP8266 ABI passes them in registers. */
#define NOTHING_TO_DO(name) \
    int name(void);         \
    int name(void)          \
    {                       \
        return 0;           \
    }

NOTHING_TO_DO(pthread_cond_broadcast)
NOTHING_TO_DO(pthread_cond_destroy)
NOTHING_TO_DO(pthread_cond_init)
NOTHING_TO_DO(pthread_cond_wait)
NOTHING_TO_DO(pthread_getspecific)
NOTHING_TO_DO(pthread_key_create)
NOTHING_TO_DO(pthread_mutex_destroy)
NOTHING_TO_DO(pthread_mutex_init)
NOTHING_TO_DO(pthread_mutex_lock)
NOTHING_TO_DO(pthread_mutex_unlock)
NOTHING_TO_DO(pthread_mutexattr_destroy)
NOTHING_TO_DO(pthread_mutexattr_init)
NOTHING_TO_DO(pthread_mutexattr_settype)
NOTHING_TO_DO(pthread_once)
NOTHING_TO_DO(pthread_setcancelstate)
NOTHING_TO_DO(pthread_setspecific)
