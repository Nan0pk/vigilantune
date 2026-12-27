#pragma once
#include "fake_power_backend.hpp"
#include "../src/agent/power_settings.hpp"
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>

namespace vigilantune {
    // A folder for one test's state file, removed afterwards.
    class TemporaryFolder {
      public:
        TemporaryFolder() {
            static std::atomic<unsigned> next{0};
            m_path = std::filesystem::temp_directory_path() /
                     (L"vigilantune-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(next++));
            std::filesystem::create_directories(m_path);
        }
        ~TemporaryFolder() {
            std::error_code ignored;
            std::filesystem::remove_all(m_path, ignored);
        }
        TemporaryFolder(const TemporaryFolder &) = delete;
        TemporaryFolder &operator=(const TemporaryFolder &) = delete;
        // Not created up front, and not ASCII, so saving has to handle both.
        std::filesystem::path state_file() const { return m_path / L"\u00dcser \u6570\u636e" / L"state.json"; }

      private:
        std::filesystem::path m_path;
    };

    inline void seed_processor_settings(FakePowerBackend &backend, const GUID &plan) {
        using namespace power_settings;
        backend.seed_setting(plan, processor_subgroup, energy_preference, 33, 55);
        backend.seed_setting(plan, processor_subgroup, boost_mode, 2, 1);
    }

    inline std::shared_ptr<FakePowerBackend> make_power_backend(const GUID &plan, const std::wstring &name) {
        auto backend = std::make_shared<FakePowerBackend>(plan, name);
        seed_processor_settings(*backend, plan);
        return backend;
    }
} // namespace vigilantune
