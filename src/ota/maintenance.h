#pragma once

namespace ota_detail {
template <typename Inhibit, typename CanUpdate, typename Release>
bool acquireMaintenance(Inhibit inhibit, CanUpdate canUpdate, Release release) {
    if (!inhibit()) return false;
    if (canUpdate()) return true;
    release();
    return false;
}
}
