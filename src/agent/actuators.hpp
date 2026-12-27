#pragma once
#include <windows.h>
#include <powersetting.h>
#include <string>
#include <array>
#include <filesystem>
#include <memory>
#include "power_backend.hpp"
#include "state.hpp"
#include "../shared/types.hpp"

namespace vigilantune {
    // The one power plan VigilanTune owns: {7FBDC34D-3932-414F-8E34-4C5E095A6E4B}
    inline constexpr GUID VIGILANTUNE_PLAN = {
        0x7fbdc34d, 0x3932, 0x414f, {0x8e, 0x34, 0x4c, 0x5e, 0x09, 0x5a, 0x6e, 0x4b}};

    enum class PlanStatus {
        Active,  // our plan is active and may be written
        Paused,  // another plan became active while running; no more writes
        Inactive // start-up could not establish a plan that is safely ours
    };

    // Writes only to the plan VigilanTune owns, and only while that plan is active.
    class ActuatorManager {
      public:
        ActuatorManager();
        ActuatorManager(std::shared_ptr<IPowerBackend> backend, std::filesystem::path state_path);
        ~ActuatorManager();

        // Queues an adjustment for the current cycle
        void queue_adjustment(ActuatorID param, double value);
        void queue_adjustments(const ActuationSet &adjustments);

        // Commits all queued adjustments and re-activates the scheme ONCE
        bool commit_changes(double stress_score);

        // Writes one mains and battery value to our plan and applies it
        bool update_setting(const GUID *sub_group_guid, const GUID *setting_guid, DWORD value);

        PlanStatus status() const { return m_status; }
        const std::string &status_reason() const { return m_status_reason; }

      protected:
        double calculate_deadband(double stress_score);
        bool should_apply(ActuatorID param, double new_value, double deadband);

        std::shared_ptr<IPowerBackend> m_backend;
        StateFile m_state_file;
        AgentState m_state;
        PlanStatus m_status = PlanStatus::Inactive;
        std::string m_status_reason;
        ActuationSet m_last_applied_values;
        ActuationSet m_queued_adjustments;

      private:
        void take_ownership();
        bool read_baseline(const GUID &scheme, PowerBaseline &baseline);
        void deactivate(const std::string &reason);
        // True while our plan is the active one. Pauses for good once it is not.
        bool own_plan_is_active();
    };
} // namespace vigilantune
