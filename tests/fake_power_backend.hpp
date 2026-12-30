#pragma once
#include "../src/agent/power_backend.hpp"
#include <algorithm>
#include <functional>
#include <utility>

namespace vigilantune {
    class FakePowerBackend final : public IPowerBackend {
        struct Setting {
            GUID subgroup;
            GUID id;
            DWORD ac;
            DWORD dc;
            bool enumerated;
        };
        struct Scheme {
            GUID id;
            std::wstring name;
            std::vector<Setting> settings;
        };
        std::vector<Scheme> schemes_;
        GUID active_;
        unsigned long next_id_ = 1;
        std::vector<GUID> write_targets_;

        Scheme *find_scheme(const GUID &id) {
            const auto it = std::find_if(schemes_.begin(), schemes_.end(),
                                         [&](const Scheme &scheme) { return IsEqualGUID(scheme.id, id); });
            return it == schemes_.end() ? nullptr : &*it;
        }
        static Setting *find_setting(Scheme &scheme, const GUID &subgroup, const GUID &setting) {
            const auto it = std::find_if(scheme.settings.begin(), scheme.settings.end(), [&](const Setting &entry) {
                return IsEqualGUID(entry.subgroup, subgroup) && IsEqualGUID(entry.id, setting);
            });
            return it == scheme.settings.end() ? nullptr : &*it;
        }

        void called() {
            if (on_call)
                on_call();
        }

      public:
        FakePowerBackend(const GUID &initial, const std::wstring &name) : active_(initial) {
            schemes_.push_back({initial, name, {}});
        }
        // Test controls. Each `fail_` code is returned while it is set.
        DWORD fail_duplicate = ERROR_SUCCESS;
        DWORD fail_activate = ERROR_SUCCESS;
        DWORD fail_enumerate = ERROR_SUCCESS;
        DWORD fail_active = ERROR_SUCCESS;
        // The write that fails, counted from 1. 0 means none.
        size_t fail_write_number = 0;
        size_t write_attempts = 0;
        std::function<void(const GUID &)> before_activate;
        std::function<void()> after_write;
        // Called first by every operation. Throwing stands for the process dying at that point.
        std::function<void()> on_call;
        DWORD fail_delete = ERROR_SUCCESS;

        size_t write_count() const { return write_targets_.size(); }
        const std::vector<GUID> &write_targets() const { return write_targets_; }
        bool has_scheme(const GUID &id) { return find_scheme(id) != nullptr; }
        void add_scheme(const GUID &id, const std::wstring &name) { schemes_.push_back({id, name, {}}); }
        // The user deletes a plan in Windows' own settings, whatever its state.
        void remove_scheme(const GUID &id) {
            std::erase_if(schemes_, [&](const Scheme &plan) { return IsEqualGUID(plan.id, id) != 0; });
        }
        // The user or another program picks a plan, outside the code under test.
        void switch_plan_externally(const GUID &id) { active_ = id; }
        DWORD seed_setting(const GUID &scheme, const GUID &subgroup, const GUID &setting, DWORD ac, DWORD dc) {
            auto *plan = find_scheme(scheme);
            if (!plan)
                return ERROR_FILE_NOT_FOUND;
            auto *entry = find_setting(*plan, subgroup, setting);
            if (entry) {
                entry->ac = ac;
                entry->dc = dc;
                entry->enumerated = true;
            } else {
                plan->settings.push_back({subgroup, setting, ac, dc, true});
            }
            return ERROR_SUCCESS;
        }
        DWORD active_scheme(GUID &scheme) override {
            called();
            if (fail_active != ERROR_SUCCESS)
                return fail_active;
            scheme = active_;
            return ERROR_SUCCESS;
        }
        DWORD enumerate_schemes(std::vector<GUID> &schemes) override {
            called();
            schemes.clear();
            for (const auto &scheme : schemes_)
                schemes.push_back(scheme.id);
            return ERROR_SUCCESS;
        }
        DWORD friendly_name(const GUID &scheme, std::wstring &name) override {
            called();
            const auto *plan = find_scheme(scheme);
            if (!plan)
                return ERROR_FILE_NOT_FOUND;
            name = plan->name;
            return ERROR_SUCCESS;
        }
        DWORD duplicate_scheme(const GUID &source, const GUID *destination, GUID &result) override {
            called();
            if (fail_duplicate != ERROR_SUCCESS)
                return fail_duplicate;
            auto *source_plan = find_scheme(source);
            if (!source_plan)
                return ERROR_FILE_NOT_FOUND;
            GUID id = destination ? *destination : source;
            if (!destination) {
                do {
                    id.Data1 = source.Data1 ^ next_id_++;
                } while (find_scheme(id));
            }
            if (find_scheme(id))
                return ERROR_ALREADY_EXISTS;
            Scheme copy = *source_plan;
            copy.id = id;
            schemes_.push_back(std::move(copy));
            result = id;
            return ERROR_SUCCESS;
        }
        DWORD set_active_scheme(const GUID &scheme) override {
            called();
            if (before_activate)
                before_activate(scheme);
            if (fail_activate != ERROR_SUCCESS)
                return fail_activate;
            if (!find_scheme(scheme))
                return ERROR_FILE_NOT_FOUND;
            active_ = scheme;
            return ERROR_SUCCESS;
        }
        DWORD delete_scheme(const GUID &scheme) override {
            called();
            if (fail_delete != ERROR_SUCCESS)
                return fail_delete;
            if (IsEqualGUID(active_, scheme))
                return ERROR_ACCESS_DENIED;
            const auto it = std::find_if(schemes_.begin(), schemes_.end(),
                                         [&](const Scheme &plan) { return IsEqualGUID(plan.id, scheme); });
            if (it == schemes_.end())
                return ERROR_FILE_NOT_FOUND;
            schemes_.erase(it);
            return ERROR_SUCCESS;
        }
        DWORD set_friendly_name(const GUID &scheme, const std::wstring &name) override {
            called();
            auto *plan = find_scheme(scheme);
            if (!plan)
                return ERROR_FILE_NOT_FOUND;
            plan->name = name;
            return ERROR_SUCCESS;
        }
        DWORD read_value(const GUID &scheme, const GUID &subgroup, const GUID &setting, PowerSource source,
                         DWORD &value) override {
            called();
            auto *plan = find_scheme(scheme);
            auto *entry = plan ? find_setting(*plan, subgroup, setting) : nullptr;
            if (!entry)
                return ERROR_FILE_NOT_FOUND;
            value = source == PowerSource::AC ? entry->ac : entry->dc;
            return ERROR_SUCCESS;
        }
        DWORD write_value(const GUID &scheme, const GUID &subgroup, const GUID &setting, PowerSource source,
                          DWORD value) override {
            called();
            auto *plan = find_scheme(scheme);
            if (!plan)
                return ERROR_FILE_NOT_FOUND;
            auto *entry = find_setting(*plan, subgroup, setting);
            if (!entry) {
                plan->settings.push_back({subgroup, setting, 0, 0, false});
                entry = &plan->settings.back();
            }
            if (++write_attempts == fail_write_number)
                return ERROR_ACCESS_DENIED;
            (source == PowerSource::AC ? entry->ac : entry->dc) = value;
            write_targets_.push_back(scheme);
            if (after_write)
                after_write();
            return ERROR_SUCCESS;
        }
        DWORD enumerate_settings(const GUID &scheme, const GUID &subgroup, std::vector<GUID> &settings) override {
            called();
            if (fail_enumerate != ERROR_SUCCESS)
                return fail_enumerate;
            auto *plan = find_scheme(scheme);
            if (!plan)
                return ERROR_FILE_NOT_FOUND;
            settings.clear();
            for (const auto &entry : plan->settings) {
                if (entry.enumerated && IsEqualGUID(entry.subgroup, subgroup))
                    settings.push_back(entry.id);
            }
            return ERROR_SUCCESS;
        }
    };
} // namespace vigilantune
