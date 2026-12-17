/*
 * Address constants in C++ constant expressions.
 *
 * `bool("abc")`, `static_assert("abc")`, `&global`, and comparisons against a
 * null pointer constant are address constants: the string literal's address is
 * non-null even when empty, an object/function address is non-null, and only
 * `nullptr`/zero is null. The evaluator used to have no pointer value at all,
 * so every string or object address failed as "not an integer constant
 * expression".
 *
 * Expected: exit 0; no output.
 */

static int global_value = 1;
static int global_array[2] = {2, 3};

int global_function() { return 4; }

static_assert(bool("abc"), "string literal truth");
static_assert("abc", "string literal condition");
static_assert(bool(""), "empty string literal has a non-null address");
static_assert("" != nullptr, "empty string is not null");
static_assert("abc" != nullptr, "string is not null");
static_assert("abc" != 0, "string compared with zero");
static_assert(bool(&global_value), "global object address");
static_assert(&global_value != nullptr, "global address compared with nullptr");
static_assert(bool(&global_array[0]), "array element address");
static_assert(bool(&global_function), "function address");
static_assert(!bool((int*)0), "null pointer is false");
static_assert((int*)0 == nullptr, "null pointer equals nullptr");
static_assert(!(int*)0, "null pointer condition");
static_assert(bool((void*)0) == false, "null void pointer");
static_assert((bool)"abc", "C-style cast of a string to bool");
static_assert(bool("abc") == true, "functional bool cast result");
static_assert(bool("abc") && !bool((int*)0), "address truth combination");

constexpr bool address_truth = bool("abc");
static_assert(address_truth, "constexpr bool from an address");
constexpr bool empty_address_truth = bool("");
static_assert(empty_address_truth, "constexpr bool from an empty string");
constexpr int* null_pointer = (int*)0;
static_assert(!bool(null_pointer), "constexpr null pointer variable");
static_assert(bool(&global_value), "constexpr global address truth");

int main() {
    return (bool("abc") && bool("") && !bool((int*)0) && bool(&global_value) &&
            bool(&global_array[0]) && bool(&global_function) &&
            (&global_function)() == 4)
               ? 0
               : 1;
}
