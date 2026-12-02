#pragma once

// Guest syscall declarations, read by krc through the include path the OS build
// passes.

enum { KR32_STDIN = 0, KR32_STDOUT = 1, KR32_STDERR = 2 };
int sys_write(int descriptor, const void *buffer, int length);
int sys_read(int descriptor, char *buffer, int length);
int sys_getpid(void);
int sys_yield(void);
int sys_brk(unsigned int address);
void sys_exit(int status);
void sys_halt(void);
void sys_shutdown(int status);

/*
 * Host bulk-memory services. `destination` and `source` are guest virtual
 * addresses in the caller's address space; the host validates every page of
 * both ranges before it moves a byte, so a rejected range changes nothing.
 * Copy has memmove semantics. Fill repeats the low `element_size` bytes of
 * `pattern` (1, 2 or 4). Both return the byte count, or a negative errno:
 * -EFAULT (14) for a bad range, -EINVAL (22) for a bad element size or a range
 * that overflows the 32-bit address space.
 */
int sys_mem_copy(void *destination, const void *source, unsigned int count);
int sys_mem_fill(void *destination, unsigned int pattern, unsigned int count,
                 unsigned int element_size);
