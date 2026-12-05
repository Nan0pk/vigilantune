#pragma once
#include <windows.h>
#include <powersetting.h>
#include <string>
#include <array>
#include <memory>
#include "power_backend.hpp"
#include "../shared/types.hpp"

namespace vigilantune {
    class ActuatorManager {
      public:
        ActuatorManager();
        explicit ActuatorManager(std::shared_ptr<IPowerBackend> backend);
        ~ActuatorManager();

        // Queues an adjustment for the current cycle
        void queue_adjustment(ActuatorID param, double value);
        void queue_adjustments(const ActuationSet &adjustments);

        // Commits all queued adjustments and re-activates the scheme ONCE
        bool commit_changes(double stress_score);

        // Low-level Win32 Power API wrappers
        bool set_active_scheme(const GUID *scheme_guid);
        bool update_setting(const GUID *sub_group_guid, const GUID *setting_guid, DWORD value);

        // Refresh the active scheme from the OS (detect manual user changes)
        void refresh_active_scheme();

      protected:
        double calculate_deadband(double stress_score);
        bool should_apply(ActuatorID param, double new_value, double deadband);

        std::shared_ptr<IPowerBackend> m_backend;
        GUID m_active_scheme{};
        ActuationSet m_last_applied_values;
        ActuationSet m_queued_adjustments;
    };
} // namespace vigilantune
