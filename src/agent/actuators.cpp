#include <initguid.h> // first, so this file defines the SDK power setting GUIDs
#include "actuators.hpp"
#include <cmath>
#include <algorithm>
#include <vector>
#include <powrprof.h>
#include "power_settings.hpp"
#include "../shared/config.hpp"
#include "../shared/scoped_handle.hpp"
#include "../shared/logger.hpp"

#pragma comment(lib, "PowrProf.lib")

// Maximum Processor State
DEFINE_GUID(GUID_PROCESSOR_THROTTLE_MAX, 0xbcbb0383, 0x0504, 0x42db, 0x9a, 0x3c, 0x90, 0x43, 0xe0, 0x33, 0x8d, 0xd1);
// Minimum Processor State
DEFINE_GUID(GUID_PROCESSOR_THROTTLE_MIN, 0x893dee03, 0x5242, 0x4642, 0xbe, 0x5d, 0x0a, 0x7c, 0x4a, 0xf6, 0x43, 0xd4);

namespace vigilantune {
    ActuatorManager::ActuatorManager()
        : ActuatorManager(std::make_shared<Win32PowerBackend>(), StateFile::default_path()) {}

    ActuatorManager::ActuatorManager(std::shared_ptr<IPowerBackend> backend, std::filesystem::path state_path)
        : m_backend(std::move(backend)), m_state_file(std::move(state_path)) {
        take_ownership();
    }

    ActuatorManager::~ActuatorManager() {}

    void ActuatorManager::take_ownership() {
        // Everything up to the first save only reads, so any failure leaves the machine as it was.
        GUID active{};
        std::vector<GUID> schemes;
        if (m_backend->active_scheme(active) != ERROR_SUCCESS || m_backend->enumerate_schemes(schemes) != ERROR_SUCCESS)
            return deactivate("the current power plans could not be read");

        const auto previous = m_state_file.load();
        const bool plan_exists = std::any_of(schemes.begin(), schemes.end(), [](const GUID &scheme) {
            return IsEqualGUID(scheme, VIGILANTUNE_PLAN) != 0;
        });
        if (plan_exists && !(previous && previous->owns_plan))
            return deactivate("a power plan already uses VigilanTune's ID and is not known to be ours");

        if (IsEqualGUID(active, VIGILANTUNE_PLAN)) {
            if (!plan_exists)
                return deactivate("the active power plan is missing from the plan list");
            // We did not get to restore last time. The user's plan is the recorded one, not ours.
            if (IsEqualGUID(previous->original_plan, VIGILANTUNE_PLAN))
                return deactivate("the original power plan is not known");
            m_state = *previous;
        } else {
            m_state.original_plan = active;
            if (!read_baseline(active, m_state.baseline))
                return deactivate("the current plan's processor settings could not be read");
        }
        m_state.owns_plan = plan_exists;
        if (!m_state_file.save(m_state))
            return deactivate("the original power plan could not be recorded");

        if (!plan_exists) {
            GUID created{};
            const DWORD result = m_backend->duplicate_scheme(m_state.original_plan, &VIGILANTUNE_PLAN, created);
            if (result != ERROR_SUCCESS)
                return deactivate("the VigilanTune plan could not be created, error " + std::to_string(result));
            m_state.owns_plan = true;
            if (!m_state_file.save(m_state)) {
                // Without the record the plan could not be recognised later. We made it just now, so undo it.
                m_backend->delete_scheme(VIGILANTUNE_PLAN);
                return deactivate("ownership of the VigilanTune plan could not be recorded");
            }
        }
        if (m_backend->set_friendly_name(VIGILANTUNE_PLAN, L"VigilanTune") != ERROR_SUCCESS)
            LOG_WARN("Actuator", "The VigilanTune plan could not be named.");

        const DWORD result = m_backend->set_active_scheme(VIGILANTUNE_PLAN);
        if (result != ERROR_SUCCESS)
            return deactivate("the VigilanTune plan could not be activated, error " + std::to_string(result));
        m_status = PlanStatus::Active;
        LOG_INFO("Actuator", "VigilanTune plan active. Original plan: " << format_guid(m_state.original_plan));
    }

    bool ActuatorManager::read_baseline(const GUID &scheme, PowerBaseline &baseline) {
        const auto read = [&](const GUID &setting, PowerSource source, DWORD &value) {
            return m_backend->read_value(scheme, power_settings::processor_subgroup, setting, source, value) ==
                   ERROR_SUCCESS;
        };
        return read(power_settings::energy_preference, PowerSource::AC, baseline.epp_ac) &&
               read(power_settings::energy_preference, PowerSource::DC, baseline.epp_dc) &&
               read(power_settings::boost_mode, PowerSource::AC, baseline.boost_ac) &&
               read(power_settings::boost_mode, PowerSource::DC, baseline.boost_dc);
    }

    void ActuatorManager::deactivate(const std::string &reason) {
        m_status = PlanStatus::Inactive;
        m_status_reason = "Inactive: " + reason;
        LOG_ERROR("Actuator", m_status_reason);
    }

    bool ActuatorManager::own_plan_is_active() {
        if (m_status != PlanStatus::Active)
            return false;
        GUID active{};
        // If the active plan cannot be read, skip this write but do not call it an outside change.
        if (m_backend->active_scheme(active) != ERROR_SUCCESS)
            return false;
        if (IsEqualGUID(active, VIGILANTUNE_PLAN))
            return true;
        m_status = PlanStatus::Paused;
        m_status_reason = "Paused: power plan changed outside VigilanTune";
        LOG_WARN("Actuator", m_status_reason);
        return false;
    }

    void ActuatorManager::queue_adjustment(ActuatorID param, double value) {
        m_queued_adjustments.set(param, value);
    }

    void ActuatorManager::queue_adjustments(const ActuationSet &adjustments) {
        for (size_t i = 0; i < static_cast<size_t>(ActuatorID::MAX_ACTUATORS); ++i) {
            if (adjustments.has_value[i]) {
                m_queued_adjustments.set(static_cast<ActuatorID>(i), adjustments.values[i]);
            }
        }
    }

    bool ActuatorManager::commit_changes(double stress_score) {
        if (m_queued_adjustments.empty())
            return true;

        if (!own_plan_is_active()) {
            m_queued_adjustments.has_value.fill(false);
            return false;
        }

        double deadband = calculate_deadband(stress_score);
        bool any_change = false;

        for (size_t i = 0; i < static_cast<size_t>(ActuatorID::MAX_ACTUATORS); ++i) {
            if (!m_queued_adjustments.has_value[i])
                continue;

            ActuatorID param = static_cast<ActuatorID>(i);
            double value = m_queued_adjustments.values[i];

            if (should_apply(param, value, deadband)) {
                bool success = false;
                const GUID *setting_guid = nullptr;

                if (param == ActuatorID::PerformanceBoost) {
                    setting_guid = &GUID_PROCESSOR_THROTTLE_MAX;
                    LOG_INFO("Actuator", "Applying PerformanceBoost = " << value << " (Deadband: " << deadband << "%)");
                } else if (param == ActuatorID::ProcessorFloor) {
                    setting_guid = &GUID_PROCESSOR_THROTTLE_MIN;
                    LOG_INFO("Actuator", "Applying ProcessorFloor = " << value << " (Deadband: " << deadband << "%)");
                }

                if (setting_guid) {
                    DWORD dwValue = (DWORD)std::clamp(value, 0.0, 100.0);

                    DWORD ac_res = m_backend->write_value(VIGILANTUNE_PLAN, GUID_PROCESSOR_SETTINGS_SUBGROUP,
                                                          *setting_guid, PowerSource::AC, dwValue);
                    DWORD dc_res = m_backend->write_value(VIGILANTUNE_PLAN, GUID_PROCESSOR_SETTINGS_SUBGROUP,
                                                          *setting_guid, PowerSource::DC, dwValue);

                    if (ac_res != ERROR_SUCCESS)
                        LOG_ERROR("Actuator", "AC Write failed. Error: " << ac_res);
                    if (dc_res != ERROR_SUCCESS)
                        LOG_ERROR("Actuator", "DC Write failed. Error: " << dc_res);

                    success = (ac_res == ERROR_SUCCESS && dc_res == ERROR_SUCCESS);
                }

                if (success) {
                    m_last_applied_values.set(param, value);
                    any_change = true;
                }
            }
        }

        m_queued_adjustments.has_value.fill(false); // Reset queue

        if (any_change) {
            // The user may have switched plans since the check above; never switch back.
            if (!own_plan_is_active())
                return false;
            const DWORD res = m_backend->set_active_scheme(VIGILANTUNE_PLAN);
            if (res != ERROR_SUCCESS) {
                LOG_ERROR("Actuator", "Failed to re-activate scheme. Error: " << res);
                return false;
            }
        }

        return true;
    }

    double ActuatorManager::calculate_deadband(double stress_score) {
        if (stress_score >= 70.0)
            return config::DEADBAND_HIGH_STRESS;
        if (stress_score >= 30.0)
            return config::DEADBAND_MEDIUM_STRESS;
        return config::DEADBAND_LOW_STRESS;
    }

    bool ActuatorManager::should_apply(ActuatorID param, double new_value, double deadband) {
        size_t idx = static_cast<size_t>(param);
        if (!m_last_applied_values.has_value[idx]) {
            return true;
        }

        double last_value = m_last_applied_values.values[idx];
        double diff = std::abs(new_value - last_value);

        return diff >= deadband;
    }

    bool ActuatorManager::update_setting(const GUID *sub_group_guid, const GUID *setting_guid, DWORD value) {
        if (!sub_group_guid || !setting_guid || !own_plan_is_active())
            return false;
        const DWORD ac_res =
            m_backend->write_value(VIGILANTUNE_PLAN, *sub_group_guid, *setting_guid, PowerSource::AC, value);
        const DWORD dc_res =
            m_backend->write_value(VIGILANTUNE_PLAN, *sub_group_guid, *setting_guid, PowerSource::DC, value);

        if (ac_res != ERROR_SUCCESS || dc_res != ERROR_SUCCESS || !own_plan_is_active())
            return false;
        return m_backend->set_active_scheme(VIGILANTUNE_PLAN) == ERROR_SUCCESS;
    }
} // namespace vigilantune
