#include "ota/version.h"
#include "ota/maintenance.h"
#include "control/pulse_state.h"
#include <cassert>

int main() {
    relay::PulseState relay;
    relay.initialize();
    assert(!relay.ready());
    auto inhibit = [&]() { return relay.inhibit(0); };
    auto release = [&]() { relay.release(); };
    assert(ota_detail::acquireMaintenance(inhibit, [] { return true; }, release));
    assert(!relay.ready());
    assert(!ota_detail::acquireMaintenance(inhibit, [] { return true; }, release));
    relay.release();
    assert(!ota_detail::acquireMaintenance(inhibit, [] { return false; }, release));
    assert(inhibit());
    relay.release();
    assert(!relay.ready());
    assert(ota_detail::newerVersion("1.2.4", "1.2.3"));
    assert(ota_detail::newerVersion("2.0.0", "1.99.99"));
    assert(!ota_detail::newerVersion("1.2.3", "1.2.3"));
    assert(!ota_detail::newerVersion("1.2.2", "1.2.3"));
    assert(!ota_detail::newerVersion("01.2.4", "1.2.3"));
    assert(!ota_detail::newerVersion("1.2.4\n", "1.2.3"));
    assert(!ota_detail::newerVersion("1000000000.0.0", "1.2.3"));
}
