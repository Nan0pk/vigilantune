#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace vigilantune {
    // The one power plan VigilanTune owns: {7FBDC34D-3932-414F-8E34-4C5E095A6E4B}
    inline constexpr GUID VIGILANTUNE_PLAN = {
        0x7fbdc34d, 0x3932, 0x414f, {0x8e, 0x34, 0x4c, 0x5e, 0x09, 0x5a, 0x6e, 0x4b}};

    enum class PowerSource { AC, DC };

    class IPowerBackend {
      public:
        virtual ~IPowerBackend() = default;
        virtual DWORD active_scheme(GUID &scheme) = 0;
        virtual DWORD enumerate_schemes(std::vector<GUID> &schemes) = 0;
        virtual DWORD friendly_name(const GUID &scheme, std::wstring &name) = 0;
        virtual DWORD duplicate_scheme(const GUID &source, const GUID *destination, GUID &result) = 0;
        virtual DWORD set_active_scheme(const GUID &scheme) = 0;
        virtual DWORD delete_scheme(const GUID &scheme) = 0;
        virtual DWORD set_friendly_name(const GUID &scheme, const std::wstring &name) = 0;
        virtual DWORD read_value(const GUID &scheme, const GUID &subgroup, const GUID &setting, PowerSource source,
                                 DWORD &value) = 0;
        virtual DWORD write_value(const GUID &scheme, const GUID &subgroup, const GUID &setting, PowerSource source,
                                  DWORD value) = 0;
        virtual DWORD enumerate_settings(const GUID &scheme, const GUID &subgroup, std::vector<GUID> &settings) = 0;
    };

    enum class FailSafeResult { NotNeeded, Applied, Failed };
    // After the agent died: activates `fallback`, but only if our plan is the active one.
    // Any other plan belongs to the user and stays.
    FailSafeResult apply_fail_safe(IPowerBackend &backend, const GUID &fallback);

    class Win32PowerBackend final : public IPowerBackend {
      public:
        DWORD active_scheme(GUID &scheme) override;
        DWORD enumerate_schemes(std::vector<GUID> &schemes) override;
        DWORD friendly_name(const GUID &scheme, std::wstring &name) override;
        DWORD duplicate_scheme(const GUID &source, const GUID *destination, GUID &result) override;
        DWORD set_active_scheme(const GUID &scheme) override;
        DWORD delete_scheme(const GUID &scheme) override;
        DWORD set_friendly_name(const GUID &scheme, const std::wstring &name) override;
        DWORD read_value(const GUID &scheme, const GUID &subgroup, const GUID &setting, PowerSource source,
                         DWORD &value) override;
        DWORD write_value(const GUID &scheme, const GUID &subgroup, const GUID &setting, PowerSource source,
                          DWORD value) override;
        DWORD enumerate_settings(const GUID &scheme, const GUID &subgroup, std::vector<GUID> &settings) override;
    };
} // namespace vigilantune
