#include "ota/target.h"
#include <cassert>
#include <string>

static_assert(ota_detail::validTarget("tinypico"), "a valid literal is accepted at compile time");

// The same names are checked by the Python tests; keep the two lists in step.
const std::string accepted[] = {
    "a", "7", "tinypico", "esp32-mini-1", "board_2", std::string(31, 'a'),
};
const std::string rejected[] = {
    "", std::string(32, 'a'), "TinyPICO", "-tinypico", "tinypico-", "_x", "x_",
    "tiny pico", "tiny.pico", "tiny/pico", "tinypico\n", "tiny\xff",
};

int main() {
    for (const std::string& name : accepted) assert(ota_detail::validTarget(name.c_str()));
    for (const std::string& name : rejected) assert(!ota_detail::validTarget(name.c_str()));
    assert(!ota_detail::validTarget(nullptr));
    return 0;
}
