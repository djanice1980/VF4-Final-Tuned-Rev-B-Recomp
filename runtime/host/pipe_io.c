/* pipe_io.c: see pipe_io.h */
#define _GNU_SOURCE     /* F_SETPIPE_SZ */
#include "pipe_io.h"

#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static HANDLE out = INVALID_HANDLE_VALUE;

int pipe_io_take(void)
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE), me = GetCurrentProcess();
    if (!h || h == INVALID_HANDLE_VALUE || !DuplicateHandle(me, h, me, &out, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        out = INVALID_HANDLE_VALUE;
        return -1;
    }
    fflush(stdout);
    if (!freopen("NUL", "w", stdout))
        return -1;
    return 0;
}

int pipe_io_write(const void *data, size_t n)
{
    const char *p = data;
    while (n) {
        DWORD done = 0, part = n > (1u << 20) ? (1u << 20) : (DWORD)n;
        if (out == INVALID_HANDLE_VALUE || !WriteFile(out, p, part, &done, NULL) || !done)
            return -1;
        p += done;
        n -= done;
    }
    return 0;
}

int pipe_io_read(void *buf, size_t n)
{
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD done = 0;
    if (!h || h == INVALID_HANDLE_VALUE)
        return -1;
    if (!ReadFile(h, buf, (DWORD)n, &done, NULL))
        return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;
    return (int)done;
}

#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

static int out = -1;

int pipe_io_take(void)
{
    fflush(stdout);
    out = dup(1);
    if (out < 0)
        return -1;
    signal(SIGPIPE, SIG_IGN);   /* a reader that has gone is pipe_io_write's -1, not the program's end */
#ifdef F_SETPIPE_SZ
    fcntl(out, F_SETPIPE_SZ, 1 << 20);      /* Linux: room for most of a picture, so a write seldom waits */
#endif
    if (!freopen("/dev/null", "w", stdout))
        return -1;
    return 0;
}

int pipe_io_write(const void *data, size_t n)
{
    const char *p = data;
    while (n) {
        ssize_t done = out < 0 ? -1 : write(out, p, n);
        if (done < 0 && errno == EINTR)
            continue;
        if (done <= 0)
            return -1;
        p += done;
        n -= (size_t)done;
    }
    return 0;
}

int pipe_io_read(void *buf, size_t n)
{
    for (;;) {
        ssize_t done = read(0, buf, n);
        if (done < 0 && errno == EINTR)
            continue;
        return (int)done;
    }
}
#endif
