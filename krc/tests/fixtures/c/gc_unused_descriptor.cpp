// The std::string header emits an inline operator+ (`_op_add`) in this
// translation unit even though main never calls it. Its cleanup pads give it a
// `.cpp_except` descriptor, while its `.text._op_add` section is unreachable
// from the entry. `--gc-sections` drops the function and must prune the
// descriptor with it; keeping the descriptor failed the link with
// `symbol '_op_add' is defined but has no address in the image`.
#include <string>
#include <string.h>

int main() {
    std::string text;
    text.push_back('a');
    text.push_back('b');
    return strcmp(text.c_str(), "ab") == 0 ? 42 : 1;
}
