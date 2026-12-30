#include "power_backend.hpp"
#include <powrprof.h>
#include <limits>
#include <utility>
#include <vector>

namespace vigilantune {
    FailSafeResult apply_fail_safe(IPowerBackend &backend, const GUID &fallback) {
        GUID active{};
        if (backend.active_scheme(active) != ERROR_SUCCESS)
            return FailSafeResult::Failed;
        if (!IsEqualGUID(active, VIGILANTUNE_PLAN))
            return FailSafeResult::NotNeeded;
        return backend.set_active_scheme(fallback) == ERROR_SUCCESS ? FailSafeResult::Applied : FailSafeResult::Failed;
    }

    DWORD Win32PowerBackend::active_scheme(GUID &scheme) {
        GUID *value = nullptr;
        const DWORD result = PowerGetActiveScheme(nullptr, &value);
        if (result == ERROR_SUCCESS && value)
            scheme = *value;
        else if (result == ERROR_SUCCESS)
            return ERROR_INVALID_DATA;
        if (value)
            LocalFree(value);
        return result;
    }

    static DWORD enumerate(const GUID *scheme, const GUID *subgroup, POWER_DATA_ACCESSOR type,
                           std::vector<GUID> &output) {
        std::vector<GUID> found;
        for (ULONG index = 0;; ++index) {
            GUID id{};
            DWORD size = sizeof(id);
            const DWORD status =
                PowerEnumerate(nullptr, scheme, subgroup, type, index, reinterpret_cast<UCHAR *>(&id), &size);
            if (status == ERROR_NO_MORE_ITEMS) {
                output = std::move(found);
                return ERROR_SUCCESS;
            }
            if (status != ERROR_SUCCESS)
                return status;
            if (size != sizeof(id))
                return ERROR_INVALID_DATA;
            found.push_back(id);
        }
    }

    DWORD Win32PowerBackend::enumerate_schemes(std::vector<GUID> &schemes) {
        return enumerate(nullptr, nullptr, ACCESS_SCHEME, schemes);
    }
    DWORD Win32PowerBackend::friendly_name(const GUID &scheme, std::wstring &name) {
        DWORD size = 0;
        DWORD status = PowerReadFriendlyName(nullptr, &scheme, nullptr, nullptr, nullptr, &size);
        if (status != ERROR_SUCCESS && status != ERROR_MORE_DATA)
            return status;
        if (size == 0 || size % sizeof(wchar_t) != 0)
            return ERROR_INVALID_DATA;
        std::vector<wchar_t> buffer(size / sizeof(wchar_t), L'\0');
        status =
            PowerReadFriendlyName(nullptr, &scheme, nullptr, nullptr, reinterpret_cast<UCHAR *>(buffer.data()), &size);
        if (status == ERROR_SUCCESS) {
            if (buffer.empty() || buffer.back() != L'\0')
                return ERROR_INVALID_DATA;
            name.assign(buffer.data());
        }
        return status;
    }
    DWORD Win32PowerBackend::duplicate_scheme(const GUID &source, const GUID *destination, GUID &result) {
        GUID requested{};
        if (destination)
            requested = *destination;
        GUID *value = destination ? &requested : nullptr;
        const DWORD status = PowerDuplicateScheme(nullptr, &source, &value);
        if (status == ERROR_SUCCESS && value)
            result = *value;
        if (!destination && value)
            LocalFree(value);
        return status == ERROR_SUCCESS && !value ? ERROR_INVALID_DATA : status;
    }
    DWORD Win32PowerBackend::set_active_scheme(const GUID &scheme) {
        return PowerSetActiveScheme(nullptr, &scheme);
    }
    DWORD Win32PowerBackend::delete_scheme(const GUID &scheme) {
        return PowerDeleteScheme(nullptr, &scheme);
    }
    DWORD Win32PowerBackend::set_friendly_name(const GUID &scheme, const std::wstring &name) {
        if (name.size() >= (std::numeric_limits<DWORD>::max)() / sizeof(wchar_t))
            return ERROR_INVALID_PARAMETER;
        const auto bytes = static_cast<DWORD>((name.size() + 1) * sizeof(wchar_t));
        std::wstring buffer = name;
        return PowerWriteFriendlyName(nullptr, &scheme, nullptr, nullptr, reinterpret_cast<UCHAR *>(buffer.data()),
                                      bytes);
    }
    DWORD Win32PowerBackend::read_value(const GUID &scheme, const GUID &subgroup, const GUID &setting,
                                        PowerSource source, DWORD &value) {
        return source == PowerSource::AC ? PowerReadACValueIndex(nullptr, &scheme, &subgroup, &setting, &value)
                                         : PowerReadDCValueIndex(nullptr, &scheme, &subgroup, &setting, &value);
    }
    DWORD Win32PowerBackend::write_value(const GUID &scheme, const GUID &subgroup, const GUID &setting,
                                         PowerSource source, DWORD value) {
        return source == PowerSource::AC ? PowerWriteACValueIndex(nullptr, &scheme, &subgroup, &setting, value)
                                         : PowerWriteDCValueIndex(nullptr, &scheme, &subgroup, &setting, value);
    }
    DWORD Win32PowerBackend::enumerate_settings(const GUID &scheme, const GUID &subgroup, std::vector<GUID> &settings) {
        return enumerate(&scheme, &subgroup, ACCESS_INDIVIDUAL_SETTING, settings);
    }
} // namespace vigilantune
