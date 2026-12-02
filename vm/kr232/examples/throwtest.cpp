// Stack unwinding: every constructor and destructor prints the class name and
// the object's address, so the output shows the reverse destruction order after
// Boomy throws.

#include <stdio.h>

class Whiz {
public:
    Whiz() : Fizz(0.0), Gig(0) {
        printf("C:Whiz %p\n", static_cast<const void*>(this));
    }

    ~Whiz() {
        printf("D:Whiz %p\n", static_cast<const void*>(this));
    }

    double Fizz;
    int Gig;
};

class Bang {
public:
    Bang() : Fizz(0.0), Gig(0) {
        printf("C:Bang %p\n", static_cast<const void*>(this));
    }

    ~Bang() {
        printf("D:Bang %p\n", static_cast<const void*>(this));
    }

    double Fizz;
    int Gig;
};

class Boom {
public:
    Boom() : Fizz(0.0), Gig(0) {
        printf("C:Boom %p\n", static_cast<const void*>(this));
    }

    ~Boom() {
        printf("D:Boom %p\n", static_cast<const void*>(this));
    }

    double Fizz;
    int Gig;
};

void Whizzy();
void Bangy();
void Boomy();

void Whizzy() {
    Whiz whiz;
    Bangy();
}

void Bangy() {
    Bang bang;
    Boomy();
}

void Boomy() {
    Boom boom;
    throw boom;
}

int main() {
    try {
        Whiz whiz;
        Bang bang;
        Boom boom;
        Whizzy();
    } catch (Boom& boom) {
        printf("Caught exception (Gig=%d)\n", boom.Gig);
    }
    return 0;
}
