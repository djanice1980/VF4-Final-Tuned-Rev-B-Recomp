/* pipe_io.h: the program's own standard input and output as a link to the program that started it
 * (the launcher's card editor and the game's --room-serve: docs/design.md section 136).
 *
 * pipe_io_take: the standard output is kept aside for pipe_io_write and the program's own printing
 * (the log's lines) goes nowhere from then on, so that nothing but pipe_io_write's bytes reach the
 * other program. 0, or -1 when there is no output to take.
 * pipe_io_write: all n bytes, waiting for the reader; 0, or -1 when it has gone.
 * pipe_io_read: up to n bytes of the standard input, waiting for the first; how many, 0 at its end,
 * -1 on an error. */
#ifndef VF4FT_PIPE_IO_H
#define VF4FT_PIPE_IO_H

#include <stddef.h>

int pipe_io_take(void);
int pipe_io_write(const void *data, size_t n);
int pipe_io_read(void *buf, size_t n);

#endif
