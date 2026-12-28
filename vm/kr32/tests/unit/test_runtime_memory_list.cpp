#include "doctest.h"

#include <cstdint>
#include <cstring>

// The family libc memory helpers are shared by every target. Compile the same
// memory.inc the guests compile, with a test stub for the SYS 6 trampoline, so
// the negative-hypercall-status fallback is tested at the entry point.
namespace {

struct RecordedRequest {
    unsigned int operation;
    unsigned int destination;
    unsigned int source;
    unsigned int count;
    unsigned int value;
    unsigned int element_size;
    unsigned int length;
    unsigned int calls;
};

RecordedRequest g_request{};
int g_status = 0;

} // namespace

extern "C" int __krc_memory_request(const struct krc_memory_block *block,
                                    unsigned int length);

#define memcpy krc_test_memcpy
#define memmove krc_test_memmove
#define memset krc_test_memset
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4302 4311 4312)
#else
// Guest pointers fit in unsigned int; the host test is 64-bit, so narrow
// through a pointer-width integer to keep the guest expression unchanged.
#define KRC_MEMORY_ADDRESS(pointer) ((unsigned int)(unsigned long)(pointer))
#endif
#include "../../../../krc/targets/common/runtime/memory.inc"
#if defined(_MSC_VER)
#pragma warning(pop)
#else
#undef KRC_MEMORY_ADDRESS
#endif
#undef memcpy
#undef memmove
#undef memset

extern "C" int __krc_memory_request(const struct krc_memory_block *block,
                                    unsigned int length) {
    g_request.operation = block->operation;
    g_request.destination = block->destination;
    g_request.source = block->source;
    g_request.count = block->count;
    g_request.value = block->value;
    g_request.element_size = block->element_size;
    g_request.length = length;
    g_request.calls++;
    return g_status;
}

TEST_CASE("shared memory helpers fall back when the hypercall refuses") {
    unsigned char source[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    unsigned char destination[8] = {0, 0, 0, 0, 0, 0, 0, 0};

    g_request = RecordedRequest{};
    g_status = -1;
    CHECK(krc_test_memcpy(destination, source, 8) == destination);
    CHECK(g_request.calls == 1);
    CHECK(g_request.operation == 0);
    CHECK(g_request.length == 24);
    CHECK(g_request.count == 8);
    CHECK(std::memcmp(destination, source, 8) == 0);

    unsigned char move_buffer[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    g_request = RecordedRequest{};
    CHECK(krc_test_memmove(move_buffer + 2, move_buffer, 6) == move_buffer + 2);
    CHECK(g_request.calls == 1);
    CHECK(g_request.operation == 1);
    CHECK(std::memcmp(move_buffer, "\x01\x02\x01\x02\x03\x04\x05\x06", 8) == 0);

    unsigned char fill[8];
    for (unsigned int index = 0; index < 8; index++) {
        fill[index] = 0;
    }
    g_request = RecordedRequest{};
    CHECK(krc_test_memset(fill, 0x5A, 8) == fill);
    CHECK(g_request.calls == 1);
    CHECK(g_request.operation == 2);
    CHECK(g_request.value == 0x5A);
    CHECK(fill[0] == 0x5A);
    CHECK(fill[7] == 0x5A);

    // A positive status still means the host did the work; the fallback must
    // not run a second time over a hypercall that succeeded.
    unsigned char host_done[4] = {0, 0, 0, 0};
    g_request = RecordedRequest{};
    g_status = 4;
    CHECK(krc_test_memset(host_done, 0x11, 4) == host_done);
    CHECK(g_request.calls == 1);
    CHECK(host_done[0] == 0);
    CHECK(host_done[3] == 0);
}
