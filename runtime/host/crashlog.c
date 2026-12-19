/* crashlog.c: see crashlog.h */
#include "crashlog.h"

#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
#include <string.h>

static void (*say_)(const char *line);
static LONG told;

/* 20 calls down in one module before the fault, as a driver's are */
static volatile int test_depth;
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static void test_down(int n)
{
    if (n > 0)
        test_down(n - 1);
    else
        RaiseException(0x80000003u, 0, 0, NULL);    /* a breakpoint no debugger takes, as a driver's own check raises it */
    test_depth++;       /* (work after the call: no jump in place of it) */
}

#define CALLS_MAX 64        /* a graphics driver's own calls go 12 deep and more before the game's show (issue 9) */

/* the module an address is in (NULL: none) and the address's offset in it (the address itself with none) */
static HMODULE module_of(void *at, unsigned long long *off)
{
    HMODULE m = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)at, &m))
        m = NULL;
    *off = m ? (unsigned long long)((char *)at - (char *)m) : (unsigned long long)(ULONG_PTR)at;
    return m;
}

/* a module's file name without its folder ("?" for none) */
static void name_of(HMODULE m, char *buf, size_t n)
{
    char path[MAX_PATH];
    if (m && GetModuleFileNameA(m, path, sizeof path)) {
        path[sizeof path - 1] = 0;
        const char *base = strrchr(path, '\\');
        snprintf(buf, n, "%s", base ? base + 1 : path);
    } else {
        snprintf(buf, n, "?");
    }
}

/* the fault's two lines: its code and place, and the calls that led there */
static void tell(EXCEPTION_POINTERS *e)
{
    char line[900], w[MAX_PATH];
    unsigned long long off;
    name_of(module_of(e->ExceptionRecord->ExceptionAddress, &off), w, sizeof w);
    snprintf(line, sizeof line, "crash: exception 0x%08lX at %s+0x%llX (thread %lu)",
             (unsigned long)e->ExceptionRecord->ExceptionCode, w, off, (unsigned long)GetCurrentThreadId());
    say_(line);
    /* the calls that led there, from the fault's own registers */
#if defined(_M_X64) || defined(__x86_64__)
    static HMODULE mods[CALLS_MAX];
    static unsigned long long offs[CALLS_MAX];
    int n = 0;
    CONTEXT c = *e->ContextRecord;
    while (n < CALLS_MAX) {
        DWORD64 base = 0;
        RUNTIME_FUNCTION *f = RtlLookupFunctionEntry(c.Rip, &base, NULL);
        if (f) {
            void *handler_data = NULL;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &handler_data, &frame, NULL);
        } else {
            if (!c.Rsp || IsBadReadPtr((void *)c.Rsp, sizeof(DWORD64)))
                break;
            c.Rip = *(DWORD64 *)c.Rsp;      /* a leaf: the return address is on top */
            c.Rsp += sizeof(DWORD64);
        }
        if (!c.Rip)
            break;
        mods[n] = module_of((void *)c.Rip, &offs[n]);
        n++;
    }
    /* calls in a row from one module are one entry: the first and the last of them and how many, so a
     * driver's long way down does not keep the game's own calls off the line. The game's own calls are
     * never folded: they are what the line is for (issue 9, 0.5.61: the fold hid which pipeline it was) */
    HMODULE game = GetModuleHandleW(NULL);
    size_t used = (size_t)snprintf(line, sizeof line, "crash: called from");
    for (int i = 0; i < n;) {
        int j = i;
        while (j + 1 < n && mods[j + 1] == mods[i] && mods[i] && mods[i] != game)
            j++;
        char one[MAX_PATH + 80];
        name_of(mods[i], w, sizeof w);
        if (j - i >= 3)
            snprintf(one, sizeof one, "%s+0x%llX .. +0x%llX (%d calls)", w, offs[i], offs[j], j - i + 1);
        else {
            j = i;
            snprintf(one, sizeof one, "%s+0x%llX", w, offs[i]);
        }
        if (used + strlen(one) + 3 >= sizeof line)
            break;
        used += (size_t)snprintf(line + used, sizeof line - used, "%s %s", i ? "," : "", one);
        i = j + 1;
    }
    say_(line);
#endif
}

static LONG WINAPI fault(EXCEPTION_POINTERS *e)
{
    if (!say_ || !e || !e->ExceptionRecord || InterlockedExchange(&told, 1))
        return EXCEPTION_CONTINUE_SEARCH;
    tell(e);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* crashlog_try (section 190): the registers as they are before the call are kept; a fault of this thread
 * while the call runs is told as any other, and then the thread goes on from the kept registers, in
 * crashlog_try's own frame, which is still there under the fault's. Nothing is unwound: what the faulting
 * code held (memory, a lock) stays as it was, which is why this is for a test's run alone. */
static CONTEXT try_ctx;
static volatile LONG try_armed;
static volatile DWORD try_thread, try_code;
static char try_where[MAX_PATH + 40];
static PVOID try_handler;

static LONG WINAPI try_fault(EXCEPTION_POINTERS *e)
{
    if (!try_armed || !e || !e->ExceptionRecord || !e->ContextRecord || GetCurrentThreadId() != try_thread)
        return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = e->ExceptionRecord->ExceptionCode;
    /* a fault that ends a program; not a C++ exception, a debugger's message or a name given to a thread */
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_BREAKPOINT &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_IN_PAGE_ERROR &&
        code != EXCEPTION_ARRAY_BOUNDS_EXCEEDED && code != EXCEPTION_DATATYPE_MISALIGNMENT)
        return EXCEPTION_CONTINUE_SEARCH;
    try_armed = 0;
    try_code = code;
    char w[MAX_PATH];
    unsigned long long off;
    name_of(module_of(e->ExceptionRecord->ExceptionAddress, &off), w, sizeof w);
    snprintf(try_where, sizeof try_where, "%s+0x%llX", w, off);
    if (say_)
        tell(e);
    *e->ContextRecord = try_ctx;
    return EXCEPTION_CONTINUE_EXECUTION;
}

#if defined(__GNUC__)
__attribute__((noinline))
#endif
unsigned crashlog_try(void (*fn)(void *arg), void *arg, char *where, size_t where_n)
{
    volatile int tried = 0;
    if (!try_handler)
        try_handler = AddVectoredExceptionHandler(1, try_fault);
    if (where && where_n)
        where[0] = 0;
    try_code = 0;
    RtlCaptureContext(&try_ctx);
    /* (twice here: after the capture, and again from try_fault with the registers as they were) */
    if (!tried) {
        tried = 1;
        try_thread = GetCurrentThreadId();
        try_armed = 1;
        fn(arg);
        try_armed = 0;
        return 0;
    }
    try_armed = 0;
    if (where && where_n)
        snprintf(where, where_n, "%s", try_where);
    return try_code ? try_code : 1;
}

static void try_test_fn(void *arg)
{
    (void)arg;
    test_down(20);
}

unsigned crashlog_try_test(char *where, size_t where_n)
{
    return crashlog_try(try_test_fn, NULL, where, where_n);
}

void crashlog_start(void (*say)(const char *line))
{
    say_ = say;
    SetUnhandledExceptionFilter(fault);
}

void crashlog_test(void)
{
    test_down(20);
}

#else

void crashlog_start(void (*say)(const char *line)) { (void)say; }
void crashlog_test(void) {}

unsigned crashlog_try(void (*fn)(void *arg), void *arg, char *where, size_t where_n)
{
    if (where && where_n)
        where[0] = 0;
    fn(arg);
    return 0;
}

unsigned crashlog_try_test(char *where, size_t where_n)
{
    if (where && where_n)
        where[0] = 0;
    return 0;
}

#endif
