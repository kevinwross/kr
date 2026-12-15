/* KR232 codegen fixture: constant GEP offsets fold into load addressing and
   allocated homes feed loads, ALU/compare operands and stores directly. Every
   check loads a number from initialized data, so a wrong address, a misplaced
   displacement or a stale register changes the exit status.

   The expected total is read_head() (10 + 12 + 4 + 6 = 32) plus the dynamic
   index read_index(2) (10), which returns 42. */
typedef struct node {
    int value;
    struct node *next;
    short tag;
    signed char flags[4];
} node;

static node nodes[3];
static node *head;
static int sink;

/* A pointer loaded from a frame/global home feeds several constant GEP loads,
   including one through a loaded `next` pointer. */
static int read_head(void) {
    node *p = head;
    return p->value + p->next->value + p->tag + p->flags[1];
}

/* A variable index keeps the address computation; only constant offsets fold. */
static int read_index(int index) {
    return nodes[index].value;
}

/* Local array elements are alloca-base constant GEP loads. */
static int local_array(void) {
    int values[4];
    values[0] = 3;
    values[1] = 5;
    values[2] = 7;
    values[3] = 11;
    return values[1] + values[2];
}

/* Threaded arithmetic feeds a compare and a store from an allocated home. */
static int combine(int a, int b, int c) {
    int x = a + b;
    int y = c + x;
    if (y == 42) {
        sink = y;
        return y;
    }
    return 0;
}

int main(void) {
    nodes[0].value = 10;
    nodes[0].tag = 4;
    nodes[0].flags[0] = 1;
    nodes[0].flags[1] = 6;
    nodes[0].next = &nodes[1];
    nodes[1].value = 12;
    nodes[1].tag = 2;
    nodes[1].flags[1] = 3;
    nodes[1].next = &nodes[2];
    nodes[2].value = 10;
    nodes[2].tag = 8;
    nodes[2].flags[1] = 9;
    head = &nodes[0];

    if (local_array() != 12) {
        return 1;
    }
    if (combine(10, 4, 28) != 42 || sink != 42) {
        return 2;
    }
    if (read_index(0) != 10 || read_index(2) != 10) {
        return 3;
    }
    return read_head() + read_index(2);
}
