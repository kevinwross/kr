struct T {
    int v;
    explicit T(int a);
};
T::T(int a) : v(a) {}
int main() { T object{5}; return object.v - 5; }
