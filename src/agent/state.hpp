#pragma once
#include <windows.h>
#include <filesystem>
#include <optional>
#include <string>

namespace vigilantune {
    // Energy preference and boost mode of the user's original plan.
    struct PowerBaseline {
        DWORD epp_ac = 0;
        DWORD epp_dc = 0;
        DWORD boost_ac = 0;
        DWORD boost_dc = 0;
        bool operator==(const PowerBaseline &) const = default;
    };

    // What must survive a restart. `owns_plan` is the only proof that a plan at our fixed
    // GUID is ours; a plan's name never is. It is set just before we create the plan, once the GUID is
    // known to be free.
    struct AgentState {
        GUID original_plan{};
        bool owns_plan = false;
        PowerBaseline baseline;
        // False from before our plan is activated until the user's plan is back in place.
        bool clean = false;
    };

    std::string format_guid(const GUID &guid);

    std::string serialize_state(const AgentState &state);
    // Returns nothing unless every field is present exactly once and valid. Only "clean" may be
    // absent, as in files written before it existed; that reads as not clean.
    std::optional<AgentState> parse_state(const std::string &text);

    // Keeps the state in one file, replaced atomically.
    class StateFile {
      public:
        explicit StateFile(std::filesystem::path path) : m_path(std::move(path)) {}

        // %LOCALAPPDATA%\VigilanTune\state.json, or an empty path if the folder is unknown.
        static std::filesystem::path default_path();

        // Returns nothing when the file is missing, unreadable or invalid.
        std::optional<AgentState> load() const;
        bool save(const AgentState &state) const;

      private:
        std::filesystem::path m_path;
    };
} // namespace vigilantune
