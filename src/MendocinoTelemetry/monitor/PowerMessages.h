#include <IOKit/IOMessage.h>

// Clang cannot import the function-like IOKit macros into Swift directly.
enum {
    MendocinoCanSystemSleep = kIOMessageCanSystemSleep,
    MendocinoSystemWillSleep = kIOMessageSystemWillSleep,
    MendocinoSystemHasPoweredOn = kIOMessageSystemHasPoweredOn
};
