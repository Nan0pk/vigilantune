#include <initguid.h> // first, so this file defines the SDK power setting GUIDs
#include "actuators.hpp"
#include <algorithm>
#include <vector>
#include <powrprof.h>
#include "power_settings.hpp"
#include "../shared/logger.hpp"

#pragma comment(lib, "PowrProf.lib")

namespace vigilantune {
    // Ranges from the reference table in docs/PLAN.md. Both start at 0.
    static constexpr DWORD MAX_ENERGY_PREFERENCE = 100;
    static constexpr DWORD MAX_BOOST_MODE = 4;

    Profile make_profile(ProfileName name, const Profile &baseline) {
        switch (name) {
        case ProfileName::Efficiency: // energy preference never faster than the user's own plan
            return {std::max<DWORD>(60, baseline.epp_ac), std::max<DWORD>(80, baseline.epp_dc), 3, 0};
        case ProfileName::Performance: // energy preference on battery never slower than the user's own plan
            return {0, std::min<DWORD>(25, baseline.epp_dc), 2, 2};
        case ProfileName::Balanced:
            break;
        }
        return baseline;
    }

    ActuatorManager::ActuatorManager()
        : ActuatorManager(std::make_shared<Win32PowerBackend>(), StateFile::default_path()) {}

    ActuatorManager::ActuatorManager(std::shared_ptr<IPowerBackend> backend, std::filesystem::path state_path)
        : m_backend(std::move(backend)), m_state_file(std::move(state_path)) {
        take_ownership();
    }

    bool ActuatorManager::take_ownership() {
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

        // Restore first if the last run did not. The watchdog leaves Balanced active after a crash, so that
        // counts too. Any other plan was chosen by the user since then, and stays.
        const bool ours_is_active = IsEqualGUID(active, VIGILANTUNE_PLAN) != 0;
        if (ours_is_active && !plan_exists)
            return deactivate("the active power plan is missing from the plan list");
        if (ours_is_active || (previous && !previous->clean && IsEqualGUID(active, GUID_TYPICAL_POWER_SAVINGS))) {
            if (ours_is_active) {
                // If this restore fails, shutdown() must know there is still something to undo.
                m_state = *previous;
                m_state.clean = false;
                m_original_at_start = previous->original_plan;
                m_restore_needed = true;
            }
            if (!restore(previous->original_plan) || m_backend->active_scheme(active) != ERROR_SUCCESS ||
                IsEqualGUID(active, VIGILANTUNE_PLAN))
                return deactivate("the original power plan could not be restored after the last run");
        }

        m_state.original_plan = m_original_at_start = active;
        if (!read_values(active, m_state.baseline))
            return deactivate("the current plan's processor settings could not be read");
        // The ID is free, or the plan there is ours. Claim it before touching it, so a crash at any point
        // below leaves a plan the next start recognises.
        m_state.owns_plan = true;
        if (!m_state_file.save(m_state))
            return deactivate("the original power plan could not be recorded");
        m_restore_needed = true;

        // Always start from a fresh copy. An old one would bring back outdated sleep and screen timeouts.
        if (plan_exists && m_backend->delete_scheme(VIGILANTUNE_PLAN) != ERROR_SUCCESS)
            return deactivate("the old VigilanTune plan could not be replaced");
        GUID created{};
        const DWORD created_result = m_backend->duplicate_scheme(active, &VIGILANTUNE_PLAN, created);
        if (created_result != ERROR_SUCCESS) {
            if (created_result == ERROR_ALREADY_EXISTS && !plan_exists) {
                // Someone else took the ID since we looked, so the claim is wrong. If our own old plan
                // was there, it is what is still in the way, and it stays ours.
                m_state.owns_plan = false;
                m_state_file.save(m_state);
            }
            return deactivate("the VigilanTune plan could not be created, error " + std::to_string(created_result));
        }
        if (m_backend->set_friendly_name(VIGILANTUNE_PLAN, L"VigilanTune") != ERROR_SUCCESS)
            LOG_WARN("Actuator", "The VigilanTune plan could not be named.");

        const DWORD result = m_backend->set_active_scheme(VIGILANTUNE_PLAN);
        if (result != ERROR_SUCCESS)
            return deactivate("the VigilanTune plan could not be activated, error " + std::to_string(result));
        m_status = PlanStatus::Active;
        LOG_INFO("Actuator", "VigilanTune plan active. Original plan: " << format_guid(m_state.original_plan));
        return true;
    }

    bool ActuatorManager::restore(const GUID &original) {
        std::vector<GUID> schemes;
        if (m_backend->enumerate_schemes(schemes) != ERROR_SUCCESS)
            return false;
        const bool exists = !IsEqualGUID(original, VIGILANTUNE_PLAN) &&
                            std::any_of(schemes.begin(), schemes.end(),
                                        [&](const GUID &scheme) { return IsEqualGUID(scheme, original) != 0; });
        if (!exists)
            LOG_WARN("Actuator", "The original power plan no longer exists. Using Balanced instead.");
        const GUID target = exists ? original : GUID_TYPICAL_POWER_SAVINGS;
        const DWORD result = m_backend->set_active_scheme(target);
        if (result != ERROR_SUCCESS) {
            LOG_ERROR("Actuator", "Could not restore power plan " << format_guid(target) << ". Error: " << result);
            return false;
        }
        LOG_INFO("Actuator", "Restored power plan " << format_guid(target));
        return true;
    }

    bool ActuatorManager::shutdown() {
        m_status = PlanStatus::Inactive;
        m_status_reason = "Inactive: shut down";
        if (!m_restore_needed)
            return true;
        // On any failure the state stays unclean, so the next start tries again.
        GUID active{};
        if (m_backend->active_scheme(active) != ERROR_SUCCESS) {
            LOG_ERROR("Actuator", "Could not read the active power plan, so it was not restored.");
            return false;
        }
        if (!IsEqualGUID(active, VIGILANTUNE_PLAN)) {
            LOG_INFO("Actuator", "Another power plan is active. Leaving it in place.");
        } else {
            if (!restore(m_original_at_start))
                return false;
            m_state.original_plan = m_original_at_start;
        }
        m_restore_needed = false;
        m_state.clean = true;
        if (!m_state_file.save(m_state))
            LOG_WARN("Actuator", "The clean exit could not be recorded.");
        return true;
    }

    bool ActuatorManager::read_values(const GUID &scheme, Profile &values) {
        const auto read = [&](const GUID &setting, PowerSource source, DWORD &value) {
            return m_backend->read_value(scheme, power_settings::processor_subgroup, setting, source, value) ==
                   ERROR_SUCCESS;
        };
        return read(power_settings::energy_preference, PowerSource::AC, values.epp_ac) &&
               read(power_settings::energy_preference, PowerSource::DC, values.epp_dc) &&
               read(power_settings::boost_mode, PowerSource::AC, values.boost_ac) &&
               read(power_settings::boost_mode, PowerSource::DC, values.boost_dc);
    }

    bool ActuatorManager::deactivate(const std::string &reason) {
        m_status = PlanStatus::Inactive;
        m_status_reason = "Inactive: " + reason;
        LOG_ERROR("Actuator", m_status_reason);
        return false;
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
        follow_outside_change(active);
        return false;
    }

    void ActuatorManager::check_active_plan() {
        GUID active{};
        if (!m_restore_needed || m_backend->active_scheme(active) != ERROR_SUCCESS)
            return;
        if (IsEqualGUID(active, VIGILANTUNE_PLAN))
            record_users_plan(m_original_at_start); // a tool may switch away and back again
        else
            follow_outside_change(active);
    }

    void ActuatorManager::follow_outside_change(const GUID &active) {
        if (m_status == PlanStatus::Active) {
            m_status = PlanStatus::Paused;
            m_status_reason = "Paused: power plan changed outside VigilanTune";
            LOG_WARN("Actuator", m_status_reason);
        }
        // Record the choice, so a start after an unclean exit does not undo it.
        record_users_plan(active);
    }

    void ActuatorManager::record_users_plan(const GUID &plan) {
        if (IsEqualGUID(plan, m_state.original_plan))
            return;
        AgentState next = m_state;
        next.original_plan = plan;
        read_values(plan, next.baseline); // only informative here; every start reads it again
        if (m_state_file.save(next)) {
            m_state = next;
            m_save_failure_logged = false;
        } else if (!m_save_failure_logged) {
            // m_state still holds what is on disk, so the next check tries again.
            LOG_WARN("Actuator", "The user's power plan could not be recorded. Retrying.");
            m_save_failure_logged = true;
        }
    }

    bool ActuatorManager::apply_profile(const Profile &requested) {
        using namespace power_settings;
        const auto plan_is_ours = [&] {
            if (own_plan_is_active())
                return true;
            // Still Active means the check itself failed; Paused and Inactive already have their reason.
            return m_status == PlanStatus::Active ? deactivate("the active power plan could not be read") : false;
        };
        if (!plan_is_ours())
            return false;

        // Writing and reading back an unknown setting can succeed, so ask Windows whether it exists.
        std::vector<GUID> known;
        if (m_backend->enumerate_settings(VIGILANTUNE_PLAN, processor_subgroup, known) != ERROR_SUCCESS)
            return deactivate("the processor power settings could not be listed");
        for (const GUID *setting : {&energy_preference, &boost_mode}) {
            if (std::none_of(known.begin(), known.end(),
                             [&](const GUID &id) { return IsEqualGUID(id, *setting) != 0; }))
                return deactivate("this system has no processor power setting " + format_guid(*setting));
        }

        const Profile profile{
            (std::min)(requested.epp_ac, MAX_ENERGY_PREFERENCE), (std::min)(requested.epp_dc, MAX_ENERGY_PREFERENCE),
            (std::min)(requested.boost_ac, MAX_BOOST_MODE), (std::min)(requested.boost_dc, MAX_BOOST_MODE)};
        const auto write = [&](const GUID &setting, PowerSource source, DWORD value) {
            return m_backend->write_value(VIGILANTUNE_PLAN, processor_subgroup, setting, source, value) ==
                   ERROR_SUCCESS;
        };
        if (!write(energy_preference, PowerSource::AC, profile.epp_ac) ||
            !write(energy_preference, PowerSource::DC, profile.epp_dc) ||
            !write(boost_mode, PowerSource::AC, profile.boost_ac) ||
            !write(boost_mode, PowerSource::DC, profile.boost_dc))
            return deactivate("a processor power setting could not be written");

        // The user may have switched plans since the check above; never switch back.
        if (!plan_is_ours())
            return false;
        const DWORD result = m_backend->set_active_scheme(VIGILANTUNE_PLAN);
        if (result != ERROR_SUCCESS)
            return deactivate("the new settings could not be applied, error " + std::to_string(result));

        Profile actual;
        if (!read_values(VIGILANTUNE_PLAN, actual))
            return deactivate("the new settings could not be read back");
        if (actual != profile)
            return deactivate("the settings read back differ from the ones written");
        LOG_INFO("Actuator", "Applied energy preference " << profile.epp_ac << "/" << profile.epp_dc << ", boost mode "
                                                          << profile.boost_ac << "/" << profile.boost_dc
                                                          << " (mains/battery)");
        return true;
    }
} // namespace vigilantune
