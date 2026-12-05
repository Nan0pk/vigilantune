#include <initguid.h>
#include "../src/agent/power_settings.hpp"
#include <gtest/gtest.h>

using namespace vigilantune::power_settings;

// Reference values come from the power settings table in docs/PLAN.md.
TEST(PowerSettings, ProcessorSubgroupMatchesReference) {
    const GUID expected = {0x54533251, 0x82be, 0x4824, {0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d, 0x00}};
    EXPECT_TRUE(IsEqualGUID(processor_subgroup, expected));
}

TEST(PowerSettings, EnergyPreferenceMatchesReference) {
    const GUID expected = {0x36687f9e, 0xe3a5, 0x4dbf, {0xb1, 0xdc, 0x15, 0xeb, 0x38, 0x1c, 0x68, 0x63}};
    EXPECT_TRUE(IsEqualGUID(energy_preference, expected));
}

TEST(PowerSettings, BoostModeMatchesReference) {
    const GUID expected = {0xbe337238, 0x0d82, 0x4146, {0xa9, 0x60, 0x4f, 0x37, 0x49, 0xd4, 0x70, 0xc7}};
    EXPECT_TRUE(IsEqualGUID(boost_mode, expected));
}
