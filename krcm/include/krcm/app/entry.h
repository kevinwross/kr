#pragma once

// `krcm::app_entry` — the one object that owns `main()`
// (`cli-contract.md` §6). A VM executable links this and defines
// `krcm::app::make_app()` (declared in <krcm/app/app.h>); a library (a VM core,
// the debugger) links neither, so gaining the application layer never adds a
// process entry point to it.

#include "krcm/app/app.h"
