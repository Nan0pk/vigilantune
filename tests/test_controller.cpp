#include <gtest/gtest.h>
#include "../src/agent/controller.hpp"
#include "../src/shared/config.hpp"
#include "../src/shared/types.hpp"

using namespace vigilantune;

class TestController : public Controller {
  public:
    using Controller::calculate_stress_score;
};

TEST(ControllerTest, SSSCalculation) {
    TestController controller;
    TagSnapshot db = {};

    // Case 1: Minimal load
    db.values[static_cast<size_t>(TagID::CPU_Utilization)] = 0.0;
    db.values[static_cast<size_t>(TagID::Thread_Queue_Length)] = 0.0;
    db.values[static_cast<size_t>(TagID::Thermal_Headroom)] = 40.0;

    // SSS = (0 * 0.35) + (log1p(0)/log1p(50)*100 * 0.5) + (max(0, (40-60)/40)*100 * 0.15) = 0
    EXPECT_NEAR(controller.calculate_stress_score(db), 0.0, 0.1);

    // Case 2: High load
    db.values[static_cast<size_t>(TagID::CPU_Utilization)] = 100.0;
    db.values[static_cast<size_t>(TagID::Thread_Queue_Length)] = 50.0;
    db.values[static_cast<size_t>(TagID::Thermal_Headroom)] = 100.0;
    db.values[static_cast<size_t>(TagID::GPU_Utilization)] = 100.0;
    db.values[static_cast<size_t>(TagID::Disk_Utilization)] = 100.0;

    // Total = 100
    EXPECT_NEAR(controller.calculate_stress_score(db), 100.0, 0.1);
}

TEST(ControllerTest, EvaluateScoresTheCurrentReadings) {
    Controller controller;
    TagDatabase db;
    EXPECT_NEAR(controller.evaluate(db).stress_score, 0.0, 0.1);
    EXPECT_EQ(controller.evaluate(db).recommended_interval_ms, config::MAX_CONTROL_LOOP_INTERVAL_MS);

    db.set(TagID::CPU_Utilization, 100.0);
    const auto loaded = controller.evaluate(db);
    EXPECT_NEAR(loaded.stress_score, 100.0 * config::SSS_CPU_WEIGHT, 0.1);
    EXPECT_LT(loaded.recommended_interval_ms, config::MAX_CONTROL_LOOP_INTERVAL_MS);
}
