// A `goto` that leaves a scope owning destructors or a catch handler runs those
// cleanups before the jump, through the same scope/cleanup machinery a `return`
// uses (ADR 0027's exit path, ADR 0068 for a throwing destructor).
//
// Four scenarios, each returning 0 when it holds:
//   1. a forward goto out of a block destroys the block's object before the
//      jump and skips the statements it jumps over;
//   2. a backward goto within a scope does not destroy the object that is still
//      in scope (it is destroyed once, at scope exit);
//   3. a goto out of a catch handler destroys the handler's object and ends the
//      catch, so the exception object's destructor runs too;
//   4. a backward goto to a label before a declaration destroys the object each
//      time it leaves the declaration's scope and constructs a new one on
//      re-entry; a destroyed object is not left for scope exit to destroy again.
//
// Returns 42 when all four hold.

struct Payload {
    int code;
};

static int block_destroyed = 0;

struct BlockGuard {
    ~BlockGuard() { block_destroyed = block_destroyed + 1; }
};

static int goto_out_of_block() {
    block_destroyed = 0;
    int skipped = 0;
    {
        BlockGuard guard;
        goto after;
    }
    skipped = 1;
after:
    // The destructor ran as the jump left the block, and the skipped assignment
    // never ran.
    if (block_destroyed != 1) {
        return 1;
    }
    if (skipped != 0) {
        return 2;
    }
    return 0;
}

static int backward_destroyed = 0;

struct LoopGuard {
    ~LoopGuard() { backward_destroyed = backward_destroyed + 1; }
};

static int backward_goto() {
    backward_destroyed = 0;
    int i = 0;
    LoopGuard guard;
again:
    i = i + 1;
    if (i < 3) {
        goto again;
    }
    // The guard is still in scope at the label, so the backward jumps did not
    // destroy it; main checks the one destruction after the function returns.
    if (backward_destroyed != 0) {
        return 1;
    }
    return 0;
}

static int caught_destroyed = 0;

struct Caught {
    int code;
    ~Caught() { caught_destroyed = caught_destroyed + 1; }
};

static int handler_destroyed = 0;

struct HandlerGuard {
    ~HandlerGuard() { handler_destroyed = handler_destroyed + 1; }
};

static int goto_out_of_handler() {
    caught_destroyed = 0;
    handler_destroyed = 0;
    int seen = 0;
    try {
        Caught caught;
        caught.code = 3;
        throw caught;
    } catch (Caught& error) {
        HandlerGuard guard;
        seen = error.code;
        goto done;
    }
done:
    // The handler's object is destroyed and the catch is ended, so the thrown
    // local and the exception object are both destroyed: one and two,
    // respectively.
    if (seen != 3) {
        return 1;
    }
    if (handler_destroyed != 1) {
        return 2;
    }
    if (caught_destroyed != 2) {
        return 3;
    }
    return 0;
}

static int reentered_constructed = 0;
static int reentered_destroyed = 0;

struct Reentered {
    int value;
    Reentered() { reentered_constructed = reentered_constructed + 1; }
    ~Reentered() { reentered_destroyed = reentered_destroyed + 1; }
};

static int backward_over_declaration() {
    reentered_constructed = 0;
    reentered_destroyed = 0;
    int i = 0;
again:
    i = i + 1;
    Reentered object;
    object.value = i;
    if (i < 3) {
        goto again;
    }
    // Two backward jumps left the object's scope, so it was destroyed twice and
    // constructed three times; the third object is still alive at the return.
    if (reentered_constructed != 3) {
        return 1;
    }
    if (reentered_destroyed != 2) {
        return 2;
    }
    return 0;
}

int main() {
    if (goto_out_of_block() != 0) {
        return 1;
    }
    if (backward_goto() != 0) {
        return 2;
    }
    if (backward_destroyed != 1) {
        return 3;
    }
    if (goto_out_of_handler() != 0) {
        return 4;
    }
    if (backward_over_declaration() != 0) {
        return 5;
    }
    if (reentered_destroyed != 3) {
        return 6;
    }
    return 42;
}
