#include "state.hpp"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <regex>
#include <system_error>
#include <vector>
#include "../shared/scoped_handle.hpp"

namespace vigilantune {
    std::string format_guid(const GUID &guid) {
        char text[37];
        std::snprintf(text, sizeof(text), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                      static_cast<unsigned long>(guid.Data1), guid.Data2, guid.Data3, guid.Data4[0], guid.Data4[1],
                      guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
        return text;
    }

    // The caller has already matched the 8-4-4-4-12 hexadecimal form.
    static GUID to_guid(const std::string &text) {
        const auto field = [&](size_t offset, size_t length) {
            return std::stoul(text.substr(offset, length), nullptr, 16);
        };
        GUID guid{};
        guid.Data1 = field(0, 8);
        guid.Data2 = static_cast<unsigned short>(field(9, 4));
        guid.Data3 = static_cast<unsigned short>(field(14, 4));
        guid.Data4[0] = static_cast<unsigned char>(field(19, 2));
        guid.Data4[1] = static_cast<unsigned char>(field(21, 2));
        for (size_t i = 0; i < 6; ++i)
            guid.Data4[i + 2] = static_cast<unsigned char>(field(24 + 2 * i, 2));
        return guid;
    }

    std::string serialize_state(const AgentState &state) {
        const auto &base = state.baseline;
        return "{\n  \"version\": 1,\n  \"original_plan\": \"" + format_guid(state.original_plan) +
               "\",\n  \"owns_plan\": " + (state.owns_plan ? "true" : "false") +
               ",\n  \"clean\": " + (state.clean ? "true" : "false") +
               ",\n  \"epp_ac\": " + std::to_string(base.epp_ac) + ",\n  \"epp_dc\": " + std::to_string(base.epp_dc) +
               ",\n  \"boost_ac\": " + std::to_string(base.boost_ac) +
               ",\n  \"boost_dc\": " + std::to_string(base.boost_dc) + "\n}\n";
    }

    std::optional<AgentState> parse_state(const std::string &text) {
        // We are the only writer, so accept exactly the layout we write and nothing else.
        static const std::regex layout(
            R"re(\s*\{\s*"version"\s*:\s*1\s*,\s*"original_plan"\s*:\s*"([0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12})"\s*,)re"
            R"re(\s*"owns_plan"\s*:\s*(true|false)\s*,(?:\s*"clean"\s*:\s*(true|false)\s*,)?\s*"epp_ac"\s*:\s*([0-9]{1,9})\s*,\s*"epp_dc"\s*:\s*([0-9]{1,9})\s*,)re"
            R"re(\s*"boost_ac"\s*:\s*([0-9]{1,9})\s*,\s*"boost_dc"\s*:\s*([0-9]{1,9})\s*\}\s*)re");
        std::smatch match;
        if (!std::regex_match(text, match, layout))
            return std::nullopt;
        const auto number = [&](size_t group) { return static_cast<DWORD>(std::stoul(match[group].str())); };
        AgentState state;
        state.original_plan = to_guid(match[1].str());
        state.owns_plan = match[2].str() == "true";
        state.clean = match[3].matched && match[3].str() == "true";
        state.baseline = {number(4), number(5), number(6), number(7)};
        return state;
    }

    std::filesystem::path StateFile::default_path() {
        const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
        if (size == 0)
            return {};
        std::vector<wchar_t> folder(size);
        const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", folder.data(), size);
        if (length == 0 || length >= size)
            return {};
        return std::filesystem::path(folder.data()) / L"VigilanTune" / L"state.json";
    }

    std::optional<AgentState> StateFile::load() const {
        constexpr size_t max_size = 4096;
        std::ifstream file(m_path, std::ios::binary);
        if (!file)
            return std::nullopt;
        std::string text(max_size + 1, '\0');
        file.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<size_t>(file.gcount()));
        if (file.bad() || text.size() > max_size)
            return std::nullopt;
        return parse_state(text);
    }

    bool StateFile::save(const AgentState &state) const {
        if (m_path.empty())
            return false;
        std::error_code error;
        std::filesystem::create_directories(m_path.parent_path(), error);
        if (error)
            return false;

        const std::string text = serialize_state(state);
        std::filesystem::path temporary = m_path;
        temporary += L".tmp";
        bool written = false;
        {
            ScopedHandle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                          FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!file)
                return false;
            DWORD count = 0;
            written = WriteFile(file.get(), text.data(), static_cast<DWORD>(text.size()), &count, nullptr) &&
                      count == text.size() && FlushFileBuffers(file.get());
        }
        if (written &&
            MoveFileExW(temporary.c_str(), m_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
        DeleteFileW(temporary.c_str());
        return false;
    }
} // namespace vigilantune
