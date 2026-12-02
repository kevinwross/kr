// A `goto` cannot jump into a `catch` handler: the handler is entered by
// exception dispatch, which begins the catch; a direct branch never calls
// `__cxa_begin_catch`, so the handler would end a catch that was never begun.
// The front end rejects it and names the label. Returns nothing: it must not
// compile.

struct Error {
    int code;
};

int main() {
    goto handler;
    try {
        Error error;
        error.code = 1;
        throw error;
    } catch (Error &caught) {
    handler:
        return caught.code;
    }
}
