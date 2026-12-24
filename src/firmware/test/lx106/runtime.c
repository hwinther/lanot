/* What newlib and libstdc++ need from a system, for one thread. Files and output go to the host through simcalls. */
#include <errno.h>
#include <reent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/lock.h>
#include <sys/stat.h>

enum { SYS_EXIT = 1, SYS_READ = 3, SYS_WRITE = 4, SYS_OPEN = 5, SYS_CLOSE = 6, SYS_LSEEK = 19 };

static int simcall(int number, int first, int second, int third)
{
    register int a2 asm("a2") = number;
    register int a3 asm("a3") = first;
    register int a4 asm("a4") = second;
    register int a5 asm("a5") = third;
    asm volatile("simcall" : "+r"(a2), "+r"(a3) : "r"(a4), "r"(a5) : "memory");
    if (a2 < 0) {
        errno = a3;
    }
    return a2;
}

void _exit(int code)
{
    simcall(SYS_EXIT, code, 0, 0);
    for (;;) {
    }
}

ssize_t _write_r(struct _reent *r, int file, const void *data, size_t size)
{
    (void)r;
    return simcall(SYS_WRITE, file, (int)data, (int)size);
}

ssize_t _read_r(struct _reent *r, int file, void *data, size_t size)
{
    (void)r;
    return simcall(SYS_READ, file, (int)data, (int)size);
}

/* Read only */
int _open_r(struct _reent *r, const char *path, int flags, int mode)
{
    (void)r, (void)flags, (void)mode;
    return simcall(SYS_OPEN, (int)path, 0, 0);
}

int _close_r(struct _reent *r, int file)
{
    (void)r;
    return simcall(SYS_CLOSE, file, 0, 0);
}

_off_t _lseek_r(struct _reent *r, int file, _off_t offset, int whence)
{
    (void)r;
    return simcall(SYS_LSEEK, file, offset, whence);
}

int _fstat_r(struct _reent *r, int file, struct stat *info)
{
    (void)r;
    memset(info, 0, sizeof *info);
    info->st_mode = file < 3 ? S_IFCHR : S_IFREG;
    return 0;
}

void *_sbrk_r(struct _reent *r, ptrdiff_t size)
{
    static char heap[4 << 20] __attribute__((aligned(16)));
    static char *end = heap;
    char *start = end;
    if (size > heap + sizeof heap - end) {
        r->_errno = ENOMEM;
        return (void *)-1;
    }
    end += size;
    return start;
}

static struct _reent reent = _REENT_INIT(reent);

struct _reent *__getreent(void)
{
    return &reent;
}

void abort(void)
{
    _exit(134);
}

void *__dso_handle;

extern void (*constructors_start[])(void);
extern void (*constructors_end[])(void);
extern int main(int argc, char **argv);
extern int test_argc;
extern char *test_argv[];

void run_test(void)
{
    _global_impure_ptr = &reent;
    for (void (**constructor)(void) = constructors_end; constructor-- != constructors_start;) {
        (*constructor)();
    }
    exit(main(test_argc, test_argv));
}
