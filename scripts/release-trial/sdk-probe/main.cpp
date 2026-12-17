#include <krc/version.h>
#include <krcm/display/text_display.h>

int main() {
    krcm::display::TextDisplay display;
    if (display.rows() != 30 || display.cols() != 80) return 1;
    return 0;
}
