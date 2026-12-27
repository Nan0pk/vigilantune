#include <gtest/gtest.h>
#include "../src/agent/sensors.hpp"
#include "../src/agent/actuators.hpp"
#include "power_fixture.hpp"
#include <powrprof.h>
#include <memory>
#include "../src/agent/controller.hpp"
#include "../src/shared/types.hpp"
#include <thread>
#include <chrono>

using namespace vigilantune;

TEST(PipelineTest, FullFlow) {
    TagDatabase db;
    SensorManager sensors(db);
    TemporaryFolder folder;
    auto backend = make_power_backend(GUID_TYPICAL_POWER_SAVINGS, L"Balanced");
    ActuatorManager actuators(backend, folder.state_file());
    Controller controller;

    // 1. Simulate Sensor Data
    db.set(TagID::CPU_Utilization, 85.0);
    db.set(TagID::Thread_Queue_Length, 10.0);
    db.set(TagID::Thermal_Headroom, 75.0);
    db.set(TagID::GPU_Utilization, 20.0);
    db.set(TagID::Disk_Utilization, 5.0);

    // 2. Run Controller
    auto result = controller.evaluate(db);

    // High stress (85% CPU + Queue + Thermal) should trigger adjustments
    EXPECT_GT(result.stress_score, 50.0);
    EXPECT_FALSE(result.adjustments.empty());

    // 3. Apply Actuations
    actuators.queue_adjustments(result.adjustments);

    // The injected fake records the writes without changing the host.
    bool committed = actuators.commit_changes(result.stress_score);
    EXPECT_TRUE(committed);
    EXPECT_GT(backend->write_count(), 0u);
}
