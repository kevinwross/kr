/*
 * Regression for KR232 indirect calls returning a floating-point value: both
 * virtual dispatch and an ordinary function pointer go through the indirect
 * call path, which must capture the f64 result from F0 rather than R2.
 *
 * Expected output: area_x100=625
 * Expected exit status: 42 (also on KR32 and KR216).
 */

#include <stdio.h>

class Shape {
public:
    virtual ~Shape() {}
    virtual double area() const = 0;
};

class Square : public Shape {
public:
    explicit Square(double side) : side_(side) {}
    double area() const override { return side_ * side_; }

private:
    double side_;
};

static double doubled(double value) {
    return value * 2.0;
}

int main() {
    Shape* shape = new Square(2.5);
    const double area = shape->area();
    printf("area_x100=%d\n", static_cast<int>(area * 100.0));
    delete shape;

    double (*call) (double) = doubled;
    const double twice = call(3.125);
    return area == 6.25 && twice == 6.25 ? 42 : 1;
}
