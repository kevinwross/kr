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

/*
 * The common display ABI (docs/display-abi.md). `command` is a display command
 * number, `block` the little-endian canonical 32-bit argument block and `length`
 * its exact byte length; the result is the family status or result: 0 and
 * non-negative results are success, -1 bad argument, -2 not ready, -3 unknown
 * command, -4 end of input, -5 grid fixed. The kernel validates the block and
 * every guest buffer it names against the user page tables before it forwards
 * the call to the host's display service, so a bad address is a status and never
 * a fault. A program that answers READ_LINE/GET_KEY must keep the same block and
 * prefill buffer valid for the whole poll sequence.
 */
int sys_display(int command, const void *block, int length);
