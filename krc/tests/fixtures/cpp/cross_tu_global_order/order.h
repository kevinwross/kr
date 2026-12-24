// A probe that records construction and destruction order across translation
// units. The last destructor (the one for the main unit's first object) verifies
// both logs and exits 42 on success, so a missing constructor/destructor or a
// wrong cross-TU order fails the row.
void on_ctor(int id);
void on_dtor(int id);

struct Probe {
    int id;
    Probe(int value) : id(value) { on_ctor(id); }
    ~Probe() { on_dtor(id); }
};

extern int ctor_log[8];
extern int ctor_count;
extern int dtor_log[8];
extern int dtor_count;
