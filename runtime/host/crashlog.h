/* A crash's own line in the log (docs/design.md section 188). On Windows a
 * program that dies of a fault writes nothing: the log just stops, and which
 * part of the PC's software stopped it is in Event Viewer only. This puts it
 * in vf4ft.log: the fault's code, and the module and the offset in it for the
 * faulting address and for the calls that led there. Nothing is handled: the
 * fault goes on to Windows as before, with the same exit code. */
#ifndef VF4FT_CRASHLOG_H
#define VF4FT_CRASHLOG_H

#include <stddef.h>

/* from now on a fault no one handles is told to `say`, a line at a time (file
 * names without their folders). Windows only: a no-op elsewhere */
void crashlog_start(void (*say)(const char *line));

/* a fault on purpose, for the test of the above (--crash-test) */
void crashlog_test(void);

/* The driver test's catch (docs/design.md section 190). fn(arg) is called; 0 when it came back. When a
 * fault ended it instead: the fault's two lines are told as above, `where` gets "module+0xOFFSET", and
 * the fault's code comes back, the thread going on from here. Nothing the faulting code held is given
 * back, so a program that used this is not one to play in: a test's run only. Windows only: elsewhere
 * fn is just called. */
unsigned crashlog_try(void (*fn)(void *arg), void *arg, char *where, size_t where_n);

/* the catch tried with a fault on purpose 21 calls deep: the fault's code (Windows), 0 elsewhere */
unsigned crashlog_try_test(char *where, size_t where_n);

#endif
