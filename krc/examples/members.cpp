/*
 * members.cpp - a doubly linked list and an iterator for krc.
 *
 * KRList is an inheritable base that owns its nodes. Subclasses override the
 * virtual comparison hook to define the order; the base list uses it for
 * sorted insertion and lookup. KRListIterator walks a list without exposing
 * the node layout.
 *
 * Build for KR32 (from the repository root):
 *   krc -c examples/members.cpp -o build/members.kro
 *   krld build/members.kro build/windows-msvc-debug/stage/sysroot/kr32/lib/libkrcrt.kro \
 *        build/windows-msvc-debug/stage/sysroot/kr32/lib/display.kro \
 *        build/windows-msvc-debug/stage/sysroot/kr32/lib/display_call.s \
 *        targets/kr32/runtime/crt0.s targets/kr32/runtime/fileio.s \
 *        targets/kr32/runtime/eh.s -o build/members.kr32
 *
 * Run:
 *   ..\kr32\build\windows-msvc\Debug\kr32.exe vm build/members.kr32 --max-steps 20000000
 */

#include <stdio.h>
#include <stdlib.h>

struct KRListNode {
    int value;
    KRListNode* prev;
    KRListNode* next;
};

/* Doubly linked list base. Subclasses override compare() to define ordering;
 * the base uses it for sorted insertion and lookup. */
class KRList {
public:
    KRList() {
        head_ = 0;
        tail_ = 0;
        count_ = 0;
    }

    virtual ~KRList() {
        KRListNode* node = head_;
        while (node != 0) {
            KRListNode* next = node->next;
            delete node;
            node = next;
        }
        head_ = 0;
        tail_ = 0;
        count_ = 0;
    }

    /* Ordering hook: returns <0, 0, or >0. Subclasses override. */
    virtual int compare(int a, int b) const {
        if (a < b) return -1;
        if (a > b) return 1;
        return 0;
    }

    void push_front(int value) {
        KRListNode* node = new KRListNode;
        node->value = value;
        node->prev = 0;
        node->next = head_;
        if (head_ != 0) {
            head_->prev = node;
        } else {
            tail_ = node;
        }
        head_ = node;
        count_ = count_ + 1;
    }

    void push_back(int value) {
        KRListNode* node = new KRListNode;
        node->value = value;
        node->prev = tail_;
        node->next = 0;
        if (tail_ != 0) {
            tail_->next = node;
        } else {
            head_ = node;
        }
        tail_ = node;
        count_ = count_ + 1;
    }

    /* Insert in sorted order using the virtual comparison hook. */
    void insert_sorted(int value) {
        KRListNode* node = head_;
        while (node != 0 && compare(value, node->value) > 0) {
            node = node->next;
        }
        if (node == 0) {
            push_back(value);
            return;
        }
        KRListNode* created = new KRListNode;
        created->value = value;
        created->prev = node->prev;
        created->next = node;
        if (node->prev != 0) {
            node->prev->next = created;
        } else {
            head_ = created;
        }
        node->prev = created;
        count_ = count_ + 1;
    }

    /* Find the first node equal to value using the comparison hook. */
    int find(int value) const {
        KRListNode* node = head_;
        while (node != 0) {
            if (compare(value, node->value) == 0) {
                return node->value;
            }
            node = node->next;
        }
        return 0;
    }

    int size() const {
        return count_;
    }

    bool empty() const {
        return count_ == 0;
    }

    /* Start of the list, for the iterator. */
    KRListNode* begin() const {
        return head_;
    }

    void clear() {
        KRListNode* node = head_;
        while (node != 0) {
            KRListNode* next = node->next;
            delete node;
            node = next;
        }
        head_ = 0;
        tail_ = 0;
        count_ = 0;
    }

protected:
    KRListNode* head_;
    KRListNode* tail_;
    int count_;
};

/* Iterator that walks a list without exposing the node layout. */
class KRListIterator {
public:
    KRListIterator() {
        node_ = 0;
    }

    KRListIterator(KRListNode* node) {
        node_ = node;
    }

    bool valid() const {
        return node_ != 0;
    }

    int value() const {
        return node_->value;
    }

    void next() {
        if (node_ != 0) {
            node_ = node_->next;
        }
    }

    void reset(KRListNode* node) {
        node_ = node;
    }

private:
    KRListNode* node_;
};

/* Example subclass: orders by absolute value. */
class KRAbsList : public KRList {
protected:
    int compare(int a, int b) const override {
        int abs_a = a < 0 ? -a : a;
        int abs_b = b < 0 ? -b : b;
        if (abs_a < abs_b) return -1;
        if (abs_a > abs_b) return 1;
        return 0;
    }
};

int main(void) {
    printf("Doubly linked list example\n");

    KRList list;
    list.push_back(10);
    list.push_back(20);
    list.push_back(30);
    printf("List size: %d\n", list.size());

    KRAbsList abs_list;
    abs_list.insert_sorted(-5);
    abs_list.insert_sorted(3);
    abs_list.insert_sorted(-1);
    abs_list.insert_sorted(8);
    printf("Abs-sorted list size: %d\n", abs_list.size());

    KRListIterator it(list.begin());
    printf("List contents: ");
    while (it.valid()) {
        printf("%d ", it.value());
        it.next();
    }
    printf("\n");

    KRListIterator abs_it(abs_list.begin());
    printf("Abs-sorted contents: ");
    while (abs_it.valid()) {
        printf("%d ", abs_it.value());
        abs_it.next();
    }
    printf("\n");

    printf("Find 20: %d\n", list.find(20));
    printf("Find 99: %d\n", list.find(99));

    return 0;
}
