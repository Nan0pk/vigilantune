#pragma once
#include <istream>
#include <ostream>
#include <string>
#include "actuators.hpp"

namespace vigilantune {
    // Applies each profile, prints the values read back, restores the user's plan and returns 0 or 1.
    // With `step`, waits for one line after each profile, so a script can inspect Windows meanwhile.
    // The lines are read by scripts/verify-hardware.ps1.
    inline int run_selftest(ActuatorManager &actuators, std::ostream &out, std::istream *step = nullptr) {
        bool passed = actuators.status() == PlanStatus::Active;
        if (!passed)
            out << "START FAIL " << actuators.status_reason() << std::endl;

        constexpr struct {
            ProfileName name;
            const char *label;
        } profiles[] = {{ProfileName::Efficiency, "Efficiency"},
                        {ProfileName::Balanced, "Balanced"},
                        {ProfileName::Performance, "Performance"}};
        for (const auto &profile : profiles) {
            if (!passed)
                break;
            Profile values;
            passed = actuators.apply_profile(make_profile(profile.name, actuators.baseline())) &&
                     actuators.read_applied(values);
            if (!passed) {
                out << "PROFILE " << profile.label << " FAIL " << actuators.status_reason() << std::endl;
                break;
            }
            out << "PROFILE " << profile.label << " PASS epp_ac=" << values.epp_ac << " epp_dc=" << values.epp_dc
                << " boost_ac=" << values.boost_ac << " boost_dc=" << values.boost_dc << std::endl;
            std::string line;
            if (step)
                std::getline(*step, line);
        }

        const bool restored = actuators.shutdown();
        out << (restored ? "RESTORE PASS" : "RESTORE FAIL") << std::endl;
        return passed && restored ? 0 : 1;
    }
} // namespace vigilantune
