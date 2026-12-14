.text
.global entry
entry:
    LL   R1, [counter]
    ADD  R1, R1, #5
    SC   [counter], R1
    JNZ  fail
    FENCE
    LL   R3, [counter]
    JNZ  fail
    MOV  R0, R3
    SYSCALL #32
fail:
    MOV  R0, #1
    SYSCALL #32
.data
counter:
    .word 2
