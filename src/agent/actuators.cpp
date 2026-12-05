#include "actuators.hpp"
#include <cmath>
#include <initguid.h>
#include <algorithm>
#include <vector>
#include <powrprof.h>
#include "../shared/config.hpp"
#include "../shared/scoped_handle.hpp"
#include "../shared/logger.hpp"

#pragma comment(lib, "PowrProf.lib")

// Processor Settings Subgroup
DEFINE_GUID(GUID_PROCESSOR_SETTINGS_SUBGROUP, 0x54533251, 0x82be, 0x4824, 0x96, 0xc1, 0x47, 0xb6, 0x0b, 0x74, 0x0d,
            0x00);
// Maximum Processor State
DEFINE_GUID(GUID_PROCESSOR_THROTTLE_MAX, 0xbcbb0383, 0x0504, 0x42db, 0x9a, 0x3c, 0x90, 0x43, 0xe0, 0x33, 0x8d, 0xd1);
// Minimum Processor State
DEFINE_GUID(GUID_PROCESSOR_THROTTLE_MIN, 0x893dee03, 0x5242, 0x4642, 0xbe, 0x5d, 0x0a, 0x7c, 0x4a, 0xf6, 0x43, 0xd4);

// VigilanTune Custom Scheme GUID
// {7FBDC34D-3932-414F-8E34-4C5E095A6E4B}
DEFINE_GUID(GUID_VIGILANTUNE_SCHEME, 0x7fbdc34d, 0x3932, 0x414f, 0x8e, 0x34, 0x4c, 0x5e, 0x09, 0x5a, 0x6e, 0x4b);

namespace vigilantune {
    ActuatorManager::ActuatorManager() : ActuatorManager(std::make_shared<Win32PowerBackend>()) {}

    ActuatorManager::ActuatorManager(std::shared_ptr<IPowerBackend> backend) : m_backend(std::move(backend)) {
        // Keep legacy scheme selection and behavior unchanged until T1.3/T1.4.
        bool found = false;
        std::vector<GUID> schemes;
        if (m_backend->enumerate_schemes(schemes) == ERROR_SUCCESS) {
            for (const auto &scheme : schemes) {
                std::wstring name;
                if (m_backend->friendly_name(scheme, name) == ERROR_SUCCESS && name == L"Nanoloop AI Optimized") {
                    m_active_scheme = scheme;
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            LOG_INFO("Actuator", "Custom VigilanTune scheme not found. Creating from Balanced base...");
            if (m_backend->duplicate_scheme(GUID_TYPICAL_POWER_SAVINGS, nullptr, m_active_scheme) == ERROR_SUCCESS) {
                m_backend->set_friendly_name(m_active_scheme, L"Nanoloop AI Optimized");
            } else {
                LOG_ERROR("Actuator", "Failed to duplicate scheme. Falling back to Active.");
                refresh_active_scheme();
            }
        }
        m_backend->set_active_scheme(m_active_scheme);
    }

    ActuatorManager::~ActuatorManager() {}

    void ActuatorManager::refresh_active_scheme() {
        GUID active{};
        const DWORD result = m_backend->active_scheme(active);
        if (result == ERROR_SUCCESS) {
            m_active_scheme = active;
        } else {
            LOG_ERROR("Actuator", "Failed to query active power scheme. Error: " << result);
        }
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

        // Implementation #4: Refresh before write to ensure target is valid
        refresh_active_scheme();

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

                    DWORD ac_res = m_backend->write_value(m_active_scheme, GUID_PROCESSOR_SETTINGS_SUBGROUP,
                                                          *setting_guid, PowerSource::AC, dwValue);
                    DWORD dc_res = m_backend->write_value(m_active_scheme, GUID_PROCESSOR_SETTINGS_SUBGROUP,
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
            GUID active{};
            DWORD res = m_backend->active_scheme(active);
            if (res == ERROR_SUCCESS) {
                res = m_backend->set_active_scheme(active);
            }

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

    bool ActuatorManager::set_active_scheme(const GUID *scheme_guid) {
        DWORD result = scheme_guid ? m_backend->set_active_scheme(*scheme_guid) : ERROR_INVALID_PARAMETER;
        if (result != ERROR_SUCCESS) {
            LOG_ERROR("Actuator", "Failed to set active power scheme. Error: " << result);
            return false;
        }
        return true;
    }

    bool ActuatorManager::update_setting(const GUID *sub_group_guid, const GUID *setting_guid, DWORD value) {
        if (!sub_group_guid || !setting_guid)
            return false;
        DWORD ac_res = m_backend->write_value(m_active_scheme, *sub_group_guid, *setting_guid, PowerSource::AC, value);
        DWORD dc_res = m_backend->write_value(m_active_scheme, *sub_group_guid, *setting_guid, PowerSource::DC, value);

        if (ac_res != ERROR_SUCCESS || dc_res != ERROR_SUCCESS) {
            return false;
        }
        return set_active_scheme(&m_active_scheme);
    }
} // namespace vigilantune
