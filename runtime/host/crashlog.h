/* A crash's own line in the log (docs/design.md section 188). On Windows a
 * program that dies of a fault writes nothing: the log just stops, and which
 * part of the PC's software stopped it is in Event Viewer only. This puts it
 * in vf4ft.log: the fault's code, and the module and the offset in it for the
 * faulting address and for the calls that led there. Nothing is handled: the
 * fault goes on to Windows as before, with the same exit code. */
#ifndef VF4FT_CRASHLOG_H
#define VF4FT_CRASHLOG_H

/* from now on a fault no one handles is told to `say`, a line at a time (file
 * names without their folders). Windows only: a no-op elsewhere */
void crashlog_start(void (*say)(const char *line));

/* a fault on purpose, for the test of the above (--crash-test) */
void crashlog_test(void);

#endif
