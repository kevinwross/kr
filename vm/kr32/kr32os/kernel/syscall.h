#pragma once

/*
 * Shared syscall scratch page. User-mode stubs write the syscall vector and
 * result here before entering the kernel dispatcher.
 */
#define SYSCALL_SCRATCH_PHYS 0x0006F000U

struct syscall_scratch {
    volatile unsigned int result;
    volatile unsigned int vector;
};

#define SYSCALL_FD_STDIN 0U
#define SYSCALL_FD_STDOUT 1U
#define SYSCALL_FD_STDERR 2U

#define SYSCALL_EXIT 64U
#define SYSCALL_WRITE 65U
#define SYSCALL_READ 66U
#define SYSCALL_YIELD 67U
#define SYSCALL_GETPID 68U
#define SYSCALL_BRK 69U
#define SYSCALL_GFX 70U
#define SYSCALL_GFX_ALLOC 71U
#define SYSCALL_INPUT_POLL 72U
#define SYSCALL_INPUT_PENDING 73U
#define SYSCALL_CON 74U
#define SYSCALL_HALT 75U
#define SYSCALL_SHUTDOWN 76U
/*
 * The common display ABI (docs/display-abi.md). The reserved user vector 79 is
 * the kernel-mediated form of the family's SYS 60 hypercall: user R0 is the
 * command, R1 the canonical 32-bit argument block and R2 its byte length, the
 * same registers the direct-guest binding uses. The kernel validates the block
 * and every buffer address it names against the user page tables, then issues
 * the host hypercall SYS 60 from kernel mode, so the host never acts on a user
 * address the process could not legitimately have mapped, and a user cannot aim
 * the service at kernel memory. The answer is the family status/result in R0.
 */
#define SYSCALL_DISPLAY 79U
/*
 * Bulk guest memory. These are guest-visible through the same SYSCALL vectors
 * as the kernel calls, but the VM host services them through the emulated MMU
 * before delivery, so syscall.c does not dispatch them. The contract is
 * <kr32/sys.h>.
 */
#define SYSCALL_MEM_COPY 77U
#define SYSCALL_MEM_FILL 78U
