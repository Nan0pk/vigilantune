#pragma once
#include <windows.h>
#include <powersetting.h>
#include <string>
#include <filesystem>
#include <memory>
#include "power_backend.hpp"
#include "state.hpp"

namespace vigilantune {
    // The one power plan VigilanTune owns: {7FBDC34D-3932-414F-8E34-4C5E095A6E4B}
    inline constexpr GUID VIGILANTUNE_PLAN = {
        0x7fbdc34d, 0x3932, 0x414f, {0x8e, 0x34, 0x4c, 0x5e, 0x09, 0x5a, 0x6e, 0x4b}};

    enum class PlanStatus {
        Active,  // our plan is active and may be written
        Paused,  // another plan became active while running; no more writes
        Inactive // no plan is safely ours, or a write could not be confirmed; no more writes
    };

    // Energy preference and boost mode, on mains and on battery.
    using Profile = PowerBaseline;

    enum class ProfileName { Efficiency, Balanced, Performance };

    // Starting values from docs/PLAN.md. Balanced is the user's own plan, unchanged.
    Profile make_profile(ProfileName name, const Profile &baseline);

    // Writes only to the plan VigilanTune owns, and only while that plan is active.
    class ActuatorManager {
      public:
        ActuatorManager();
        ActuatorManager(std::shared_ptr<IPowerBackend> backend, std::filesystem::path state_path);

        // Writes the four values to our plan, applies them once and reads them back.
        // Any failure stops all further writes and makes the status Inactive.
        bool apply_profile(const Profile &profile);

        // Call regularly. Notices a plan chosen outside VigilanTune, stops writing and
        // records it as the user's plan.
        void check_active_plan();

        // Puts the user's plan back and records a clean exit; nothing is written after this.
        // A plan the user has switched to since is kept. Returns false if ours may still be active.
        bool shutdown();

        // The values of the user's original plan. Meaningful unless start-up failed.
        const Profile &baseline() const { return m_state.baseline; }
        PlanStatus status() const { return m_status; }
        const std::string &status_reason() const { return m_status_reason; }

      private:
        bool take_ownership();
        // Activates the user's plan, or Balanced if it no longer exists.
        bool restore(const GUID &original);
        bool read_values(const GUID &scheme, Profile &values);
        bool deactivate(const std::string &reason); // always false, so callers can return it
        // True while our plan is the active one. Pauses for good once it is not.
        bool own_plan_is_active();
        void follow_outside_change(const GUID &active);
        void record_users_plan(const GUID &plan);

        std::shared_ptr<IPowerBackend> m_backend;
        StateFile m_state_file;
        AgentState m_state;
        GUID m_original_at_start{}; // what to restore while our plan is active
        bool m_save_failure_logged = false;
        bool m_restore_needed = false; // the state file says we may have changed the active plan
        PlanStatus m_status = PlanStatus::Inactive;
        std::string m_status_reason;
    };
} // namespace vigilantune
