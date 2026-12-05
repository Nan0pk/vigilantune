#pragma once
#include <windows.h>

namespace vigilantune::power_settings {
    // These are SDK identifiers only. This header does not read or write power settings.
    inline const GUID &processor_subgroup = GUID_PROCESSOR_SETTINGS_SUBGROUP;
    inline const GUID &energy_preference = GUID_PROCESSOR_PERF_ENERGY_PERFORMANCE_PREFERENCE;
    inline const GUID &boost_mode = GUID_PROCESSOR_PERF_BOOST_MODE;
} // namespace vigilantune::power_settings
