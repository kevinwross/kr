#include "krcm/app/app.h"
#include "krcm/app/entry.h"

#include <memory>

// The process entry for every surface-2 machine. It contains no machine logic:
// the VM's `make_app()` decides what runs, and every stop path is mapped by
// krcm::app::run.
int main(int argc, char** argv) {
    std::unique_ptr<krcm::app::App> app = krcm::app::make_app();
    if (!app) {
        return 125;
    }
    return krcm::app::run(argc, argv, *app);
}
