/* KR32 member offset addressing: ordinary and nested member loads and stores,
 * a zero-offset member access through a pointer, and a short linked-list walk.
 * Exit status 42 means every member read and write matched. */
struct Inner {
    int a;
    int b;
};

struct Outer {
    int head;
    Inner inner;
    int tail;
};

struct Node {
    int value;
    Node* next;
};

int inner_b(Outer* outer) {
    return outer->inner.b;
}

void set_inner_b(Outer* outer, int value) {
    outer->inner.b = value;
}

int pointer_a(Inner* inner) {
    return inner->a;
}

int sum(Node* node) {
    int total = 0;
    while (node != 0) {
        total += node->value;
        node = node->next;
    }
    return total;
}

int main(void) {
    Outer outer;
    outer.head = 1;
    outer.inner.a = 2;
    outer.inner.b = 3;
    outer.tail = 4;
    if (outer.inner.b != 3) {
        return 1;
    }
    set_inner_b(&outer, 7);
    if (inner_b(&outer) != 7) {
        return 2;
    }
    if (outer.head != 1 || outer.inner.a != 2 || outer.tail != 4) {
        return 3;
    }
    Inner* inner = &outer.inner;
    if (pointer_a(inner) != 2) {
        return 4;
    }
    if (inner->b != 7) {
        return 5;
    }
    Node third;
    Node second;
    Node first;
    third.value = 30;
    third.next = 0;
    second.value = 20;
    second.next = &third;
    first.value = 10;
    first.next = &second;
    if (sum(&first) != 60) {
        return 6;
    }
    return 42;
}
