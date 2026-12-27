#include <gtest/gtest.h>
#include "../src/agent/actuators.hpp"
#include "power_fixture.hpp"
#include <powrprof.h>
#include <memory>
#include <iostream>

using namespace vigilantune;

class TestActuator : private TemporaryFolder, public ActuatorManager {
  public:
    TestActuator() : ActuatorManager(make_power_backend(GUID_TYPICAL_POWER_SAVINGS, L"Balanced"), state_file()) {}
    using ActuatorManager::calculate_deadband;
    using ActuatorManager::m_last_applied_values;
    using ActuatorManager::should_apply;
};

TEST(ActuatorTest, DeadbandCalculation) {
    TestActuator actuator;

    // High Stress
    EXPECT_DOUBLE_EQ(actuator.calculate_deadband(80.0), 1.0);
    // Medium Stress
    EXPECT_DOUBLE_EQ(actuator.calculate_deadband(50.0), 5.0);
    // Low Stress
    EXPECT_DOUBLE_EQ(actuator.calculate_deadband(10.0), 10.0);
}

TEST(ActuatorTest, AdaptiveFiltering) {
    TestActuator actuator;

    // Initial state (manual injection to bypass Win32 dependency)
    actuator.m_last_applied_values.set(ActuatorID::PerformanceBoost, 50.0);

    // Small change (3%) - should NOT apply with 5% deadband
    EXPECT_FALSE(actuator.should_apply(ActuatorID::PerformanceBoost, 53.0, 5.0));

    // Large change (6%) - should apply with 5% deadband
    EXPECT_TRUE(actuator.should_apply(ActuatorID::PerformanceBoost, 56.0, 5.0));

    // Switch to High Stress (1% deadband)
    // Small change (1.5%) - should apply now
    EXPECT_TRUE(actuator.should_apply(ActuatorID::PerformanceBoost, 51.5, 1.0));
}

TEST(ActuatorTest, WritesThroughInjectedBackend) {
    TemporaryFolder folder;
    auto backend = make_power_backend(GUID_TYPICAL_POWER_SAVINGS, L"Balanced");
    ActuatorManager actuator(backend, folder.state_file());
    const GUID subgroup = power_settings::processor_subgroup;
    const GUID setting = power_settings::energy_preference;
    ASSERT_TRUE(actuator.update_setting(&subgroup, &setting, 42));
    for (const auto source : {PowerSource::AC, PowerSource::DC}) {
        DWORD value = 0;
        ASSERT_EQ(backend->read_value(VIGILANTUNE_PLAN, subgroup, setting, source, value), ERROR_SUCCESS);
        EXPECT_EQ(value, 42u);
    }
    EXPECT_EQ(backend->write_count(), 2u);
}
