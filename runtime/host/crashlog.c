/* crashlog.c: see crashlog.h */
#include "crashlog.h"

#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
#include <string.h>

static void (*say_)(const char *line);
static LONG told;

/* "module.dll+0x1234" for an address ("?+address" where no module holds it) */
static void where(void *at, char *buf, size_t n)
{
    HMODULE m = NULL;
    char path[MAX_PATH];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)at, &m) &&
        m && GetModuleFileNameA(m, path, sizeof path)) {
        path[sizeof path - 1] = 0;
        const char *base = strrchr(path, '\\');
        snprintf(buf, n, "%s+0x%llX", base ? base + 1 : path,
                 (unsigned long long)((char *)at - (char *)m));
    } else {
        snprintf(buf, n, "?+0x%llX", (unsigned long long)(ULONG_PTR)at);
    }
}

static LONG WINAPI fault(EXCEPTION_POINTERS *e)
{
    if (!say_ || !e || !e->ExceptionRecord || InterlockedExchange(&told, 1))
        return EXCEPTION_CONTINUE_SEARCH;
    char line[600], w[MAX_PATH + 40];
    where(e->ExceptionRecord->ExceptionAddress, w, sizeof w);
    snprintf(line, sizeof line, "crash: exception 0x%08lX at %s (thread %lu)",
             (unsigned long)e->ExceptionRecord->ExceptionCode, w, (unsigned long)GetCurrentThreadId());
    say_(line);
    /* the calls that led there, from the fault's own registers */
#if defined(_M_X64) || defined(__x86_64__)
    CONTEXT c = *e->ContextRecord;
    size_t used = (size_t)snprintf(line, sizeof line, "crash: called from");
    for (int i = 0; i < 12; i++) {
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
        where((void *)c.Rip, w, sizeof w);
        if (used + strlen(w) + 3 >= sizeof line)
            break;
        used += (size_t)snprintf(line + used, sizeof line - used, "%s %s", i ? "," : "", w);
    }
    say_(line);
#endif
    return EXCEPTION_CONTINUE_SEARCH;
}

void crashlog_start(void (*say)(const char *line))
{
    say_ = say;
    SetUnhandledExceptionFilter(fault);
}

void crashlog_test(void)
{
    RaiseException(0x80000003u, 0, 0, NULL);     /* a breakpoint no debugger takes, as a driver's own check raises it */
}

#else

void crashlog_start(void (*say)(const char *line)) { (void)say; }
void crashlog_test(void) {}

#endif
