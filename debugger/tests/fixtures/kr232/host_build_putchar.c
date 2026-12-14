/* A kr232 source-chain fixture whose only runtime need is fileio_full.s:
   putchar lives there, not in libc_full.c. */
int putchar(int ch);

int main(void) {
    putchar('A');
    return 7;
}
