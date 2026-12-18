/* crashlog.c: see crashlog.h */
#include "crashlog.h"

#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
#include <string.h>

static void (*say_)(const char *line);
static LONG told;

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

static LONG WINAPI fault(EXCEPTION_POINTERS *e)
{
    if (!say_ || !e || !e->ExceptionRecord || InterlockedExchange(&told, 1))
        return EXCEPTION_CONTINUE_SEARCH;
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
    return EXCEPTION_CONTINUE_SEARCH;
}

void crashlog_start(void (*say)(const char *line))
{
    say_ = say;
    SetUnhandledExceptionFilter(fault);
}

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

void crashlog_test(void)
{
    test_down(20);
}

#else

void crashlog_start(void (*say)(const char *line)) { (void)say; }
void crashlog_test(void) {}

#endif
