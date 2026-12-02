// A virtual method whose only reference is a global initializer: the vtable is
// the one place its address is written, and the call through a base pointer is
// indirect. The optimizer must not inline or clear such a function, because the
// vtable word would then name a symbol with no definition.
//
// The destructor slots have the same shape (the vtable names the member
// destructor, and `delete` reaches it through the slot), so the program also
// covers the destructor case when it exits.
class Plugin {
public:
    virtual int run(int value) const { return value + 1; }
    virtual ~Plugin() {}
};

class Doubler : public Plugin {
public:
    int run(int value) const override { return value * 2; }
};

int main() {
    Plugin* plugin = new Doubler();
    int result = plugin->run(20);
    delete plugin;
    return result == 40 ? 0 : 1;
}
