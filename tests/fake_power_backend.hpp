#pragma once
#include "../src/agent/power_backend.hpp"
#include <algorithm>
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
        size_t write_count_ = 0;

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

      public:
        FakePowerBackend(const GUID &initial, const std::wstring &name) : active_(initial) {
            schemes_.push_back({initial, name, {}});
        }
        size_t write_count() const { return write_count_; }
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
            scheme = active_;
            return ERROR_SUCCESS;
        }
        DWORD enumerate_schemes(std::vector<GUID> &schemes) override {
            schemes.clear();
            for (const auto &scheme : schemes_)
                schemes.push_back(scheme.id);
            return ERROR_SUCCESS;
        }
        DWORD friendly_name(const GUID &scheme, std::wstring &name) override {
            const auto *plan = find_scheme(scheme);
            if (!plan)
                return ERROR_FILE_NOT_FOUND;
            name = plan->name;
            return ERROR_SUCCESS;
        }
        DWORD duplicate_scheme(const GUID &source, const GUID *destination, GUID &result) override {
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
            if (!find_scheme(scheme))
                return ERROR_FILE_NOT_FOUND;
            active_ = scheme;
            return ERROR_SUCCESS;
        }
        DWORD delete_scheme(const GUID &scheme) override {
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
            auto *plan = find_scheme(scheme);
            if (!plan)
                return ERROR_FILE_NOT_FOUND;
            plan->name = name;
            return ERROR_SUCCESS;
        }
        DWORD read_value(const GUID &scheme, const GUID &subgroup, const GUID &setting, PowerSource source,
                         DWORD &value) override {
            auto *plan = find_scheme(scheme);
            auto *entry = plan ? find_setting(*plan, subgroup, setting) : nullptr;
            if (!entry)
                return ERROR_FILE_NOT_FOUND;
            value = source == PowerSource::AC ? entry->ac : entry->dc;
            return ERROR_SUCCESS;
        }
        DWORD write_value(const GUID &scheme, const GUID &subgroup, const GUID &setting, PowerSource source,
                          DWORD value) override {
            auto *plan = find_scheme(scheme);
            if (!plan)
                return ERROR_FILE_NOT_FOUND;
            auto *entry = find_setting(*plan, subgroup, setting);
            if (!entry) {
                plan->settings.push_back({subgroup, setting, 0, 0, false});
                entry = &plan->settings.back();
            }
            (source == PowerSource::AC ? entry->ac : entry->dc) = value;
            ++write_count_;
            return ERROR_SUCCESS;
        }
        DWORD enumerate_settings(const GUID &scheme, const GUID &subgroup, std::vector<GUID> &settings) override {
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
