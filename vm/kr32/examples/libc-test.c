// KR32 libc demonstration: sizeof/offsetof, formatted output, and heap reuse.

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

struct Point {
    char tag;
    int x;
    double y;
};

_Static_assert(sizeof(struct Point) == 16, "Point layout changed");
_Static_assert(offsetof(struct Point, y) == 8, "Point.y moved");

int main(void) {
    struct Point point;
    point.tag = 'P';
    point.x = 7;
    point.y = 3.25;

    printf("Point size=%d y-offset=%d\n",
           sizeof(struct Point), offsetof(struct Point, y));
    printf("point x=%d y=%.2f\n", point.x, point.y);
    printf("float %.3f  exp %.2e  general %g\n", 3.14159, 12345.0, 0.000123);
    printf("hex=%#x  char=%c  text=%s\n", 255, 'K', "KR32");

    char *first = (char *)malloc(128);
    char *second = (char *)malloc(256);
    if (first == 0 || second == 0) {
        printf("allocation failed\n");
        return 1;
    }
    first[0] = 'A';
    second[0] = 'B';
    printf("first %h second %h\n",first,second);

    free(first);

    char *reused = (char *)malloc(64);
    
    if (reused != first) {
        printf("heap reuse failed\n");
        return 2;
    }
    
    free(second);
    
    free(reused);
    
    printf("heap reuse: ok\n");

    // Every block was freed, and the last free coalesced into the top cursor,
    // so the free list is empty while the whole top region is unallocated.
    struct heap_info empty;
    if (_heapwalk(&empty) != 0) {
        printf("heap walk failed\n");
        return 3;
    }
    printf("heap empty: %h..%h total=%u top=%u free=%u blocks=%u\n",
           (void *)empty.heap_start, (void *)empty.heap_limit,
           empty.total_bytes, empty.top_bytes, empty.free_bytes,
           empty.free_blocks);
    if (empty.total_bytes != empty.heap_limit - empty.heap_start ||
        empty.top_bytes != empty.total_bytes || empty.free_blocks != 0 ||
        empty.free_bytes != 0 || empty.smallest_free != 0 ||
        empty.largest_free != 0 || empty.average_free != 0) {
        printf("heap empty stats mismatch\n");
        return 4;
    }

    // Leave one free block between two allocations so the stats show a real
    // free-list entry: gap(48) sits below kept(32), so freeing gap does not
    // reach the top cursor and stays on the list. Each block is 8 header bytes
    // plus its request on KR32, so the two allocations consume 96 top bytes.
    char *gap = (char *)malloc(48);
    char *kept = (char *)malloc(32);
    if (gap == 0 || kept == 0) {
        printf("allocation failed\n");
        return 5;
    }
    free(gap);

    struct heap_info heap;
    int heap_status = _heapwalk(&heap);
    printf("heap walk=%d\n", heap_status);
    printf("heap %h..%h total=%u top=%u free=%u blocks=%u smallest=%u largest=%u average=%u\n",
           (void *)heap.heap_start, (void *)heap.heap_limit,
           heap.total_bytes, heap.top_bytes, heap.free_bytes, heap.free_blocks,
           heap.smallest_free, heap.largest_free, heap.average_free);
    if (heap_status != 0) {
        return 6;
    }
    if (heap.total_bytes != heap.heap_limit - heap.heap_start ||
        heap.top_bytes != empty.top_bytes - 96u) {
        printf("heap total mismatch\n");
        return 7;
    }
    if (heap.free_blocks != 1 || heap.free_bytes != 48 ||
        heap.smallest_free != 48 || heap.largest_free != 48 ||
        heap.average_free != 48) {
        printf("heap stats mismatch\n");
        return 8;
    }
    if (_heapwalk(0) != -1) {
        printf("heap null check failed\n");
        return 9;
    }
    free(kept);

    // Freeing kept merges it with gap and returns the merged block to the top,
    // so the empty view returns exactly.
    struct heap_info again;
    if (_heapwalk(&again) != 0 || again.free_blocks != 0 ||
        again.free_bytes != 0 || again.top_bytes != empty.top_bytes) {
        printf("heap top reclaim failed\n");
        return 10;
    }

    return 0;
}
