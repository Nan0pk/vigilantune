#include "controller.hpp"
#include <algorithm>
#include <cmath>
#include "../shared/config.hpp"

namespace vigilantune {
    ControlResult Controller::evaluate(const TagDatabase &db) {
        ControlResult result;
        auto db_snapshot = db.get_snapshot();

        result.stress_score = calculate_stress_score(db_snapshot);

        // Architecture #3: Adaptive Loop Interval
        // Higher stress -> lower interval (faster response)
        double stress_norm = result.stress_score / 100.0;
        result.recommended_interval_ms =
            (int)(config::MAX_CONTROL_LOOP_INTERVAL_MS -
                  (stress_norm * (config::MAX_CONTROL_LOOP_INTERVAL_MS - config::MIN_CONTROL_LOOP_INTERVAL_MS)));

        return result;
    }

    double Controller::calculate_stress_score(const TagSnapshot &db) {
        double cpu = db.values[static_cast<size_t>(TagID::CPU_Utilization)];
        int queue = (int)db.values[static_cast<size_t>(TagID::Thread_Queue_Length)];
        double thermal = db.values[static_cast<size_t>(TagID::Thermal_Headroom)];
        double gpu = db.values[static_cast<size_t>(TagID::GPU_Utilization)];
        double disk = db.values[static_cast<size_t>(TagID::Disk_Utilization)];

        double queue_norm = std::clamp(std::log1p(queue) / std::log1p(50.0) * 100.0, 0.0, 100.0);
        double thermal_pressure = std::clamp((thermal - 60.0) / 40.0, 0.0, 1.0) * 100.0;

        double sss = (cpu * config::SSS_CPU_WEIGHT) + (queue_norm * config::SSS_QUEUE_WEIGHT) +
                     (thermal_pressure * config::SSS_THERMAL_WEIGHT) + (gpu * config::SSS_GPU_WEIGHT) +
                     (disk * config::SSS_DISK_WEIGHT);

        return std::clamp(sss, 0.0, 100.0);
    }
} // namespace vigilantune
