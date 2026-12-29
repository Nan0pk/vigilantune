#pragma once
#include "../shared/types.hpp"

namespace vigilantune {
    struct ControlResult {
        double stress_score;
        int recommended_interval_ms; // Added for Adaptive Loop (Architecture #3)
    };

    // Scores the load. The score no longer decides any power setting; T2.1 replaces it with a profile policy.
    class Controller {
      public:
        ControlResult evaluate(const TagDatabase &db);

      protected:
        double calculate_stress_score(const TagSnapshot &db);
    };
} // namespace vigilantune
