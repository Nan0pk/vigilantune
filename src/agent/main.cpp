#include <windows.h>
#include <iostream>
#include <thread>
#include <chrono>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <tlhelp32.h>
#include <algorithm>
#include "../shared/config.hpp"
#include "../shared/logger.hpp"
#include "../shared/heartbeat.hpp"
#include "actuators.hpp"
#include "selftest.hpp"

using namespace vigilantune;

std::atomic<bool> g_running(true);
std::mutex g_shutdown_mutex;
std::condition_variable g_shutdown_cv;

// Anti-Throttling: Opt-out of Windows 11 Efficiency Mode (EcoQoS)
void DisableEfficiencyMode() {
    PROCESS_POWER_THROTTLING_STATE powerThrottling = {0};
    powerThrottling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    powerThrottling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    powerThrottling.StateMask = 0; // Turn OFF Power Throttling

    if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &powerThrottling,
                               sizeof(powerThrottling))) {
        // Fallback or log if unsupported (older Win10)
    }
}

// Architecture #1: Mutual Monitoring - Check if Watchdog is alive
bool IsWatchdogRunning() {
    bool running = false;
    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe32;
        pe32.dwSize = sizeof(pe32);
        if (Process32FirstW(hSnapshot, &pe32)) {
            do {
                if (std::wstring(pe32.szExeFile) == L"VigilanTune.Watchdog.exe") {
                    running = true;
                    break;
                }
            } while (Process32NextW(hSnapshot, &pe32));
        }
        CloseHandle(hSnapshot);
    }
    return running;
}

// Until the event-driven policy lands (T2.1) the agent has nothing to decide while running,
// so this loop only tells the watchdog that it is alive and notices plan changes by the user.
void heartbeat_loop(ActuatorManager &actuators) {
    // Safety #1: Shared Memory Heartbeat IPC Writer
    vigilantune::HeartbeatWriter heartbeat;
    if (heartbeat.valid()) {
        LOG_INFO("Main", "Shared memory heartbeat writer initialized successfully.");
    } else {
        LOG_ERROR("Main", "Failed to initialize shared memory heartbeat writer.");
    }

    int ticks = 0;
    while (g_running) {
        if (heartbeat.valid()) {
            heartbeat.tick();
        }
        actuators.check_active_plan();

        // Architecture #1: Mutual Monitoring - Alert if watchdog is missing
        if (++ticks % 10 == 0 && !IsWatchdogRunning()) {
            LOG_WARN("Main", "Watchdog process not detected! System safety reduced.");
        }

        std::unique_lock<std::mutex> lock(g_shutdown_mutex);
        g_shutdown_cv.wait_for(lock, std::chrono::seconds(1), [] { return !g_running.load(); });
    }
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMSUSPEND) {
            LOG_INFO("System", "Suspend detected.");
        } else if (wParam == PBT_APMRESUMEAUTOMATIC) {
            LOG_INFO("System", "Resume detected.");
        } else if (wParam == PBT_POWERSETTINGCHANGE) {
            POWERBROADCAST_SETTING *setting = (POWERBROADCAST_SETTING *)lParam;
            if (setting->PowerSetting == GUID_POWER_SAVING_STATUS) {
                DWORD status = *(DWORD *)setting->Data;
                LOG_INFO("System", "Battery Saver: " << (status != 0 ? "ON" : "OFF"));
            }
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

std::string get_executable_directory() {
    char path[MAX_PATH];
    GetModuleFileNameA(NULL, path, MAX_PATH);
    std::string exe_path(path);
    auto pos = exe_path.find_last_of("\\/");
    if (pos != std::string::npos) {
        return exe_path.substr(0, pos);
    }
    return "";
}

int main(int argc, char *argv[]) {
    const auto has_argument = [&](const char *name) {
        return std::any_of(argv + 1, argv + argc, [&](const char *argument) { return std::string(argument) == name; });
    };
    // 1. Initialize Anti-Throttling & Priority
    DisableEfficiencyMode();
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);

    // 2. Load Configuration from INI file next to the executable
    std::string exe_dir = get_executable_directory();
    std::string config_path = exe_dir.empty() ? "vigilantune.ini" : (exe_dir + "\\vigilantune.ini");

    // Pre-initialize console mirror logging file next to executable
    std::string log_file_path = exe_dir.empty() ? "vigilantune_agent.log" : (exe_dir + "\\vigilantune_agent.log");
    log::LoggerState::instance().initFile(log_file_path);

    LOG_INFO("Main", "--- vigilantune Power Agent ---");

    std::string loaded_config_path;
    if (config::load_from_file(config_path, &loaded_config_path)) {
        LOG_INFO("Main", "Configuration loaded from: " << loaded_config_path);
    } else {
        LOG_WARN("Main", "Configuration file not found or invalid at: " << config_path << ". Using defaults.");
    }

    // Dynamic runtime logging level override
    std::string log_level = "INFO";
    ConfigLoader loader;
    if (loader.load(config_path)) {
        log_level = loader.get_string("general.log_level", "INFO");
    }
    log::Level level = log::Level::INFO;
    std::transform(log_level.begin(), log_level.end(), log_level.begin(), ::toupper);
    if (log_level == "TRACE")
        level = log::Level::TRACE;
    else if (log_level == "DEBUG")
        level = log::Level::DEBUG;
    else if (log_level == "INFO")
        level = log::Level::INFO;
    else if (log_level == "WARN")
        level = log::Level::WARN;
    else if (log_level == "ERROR")
        level = log::Level::ERROR_LVL;
    else if (log_level == "FATAL")
        level = log::Level::FATAL;
    log::LoggerState::instance().setLevel(level);

    if (has_argument("--selftest")) {
        ActuatorManager actuators;
        return run_selftest(actuators, std::cout, has_argument("--step") ? &std::cin : nullptr);
    }

    static DWORD s_mainThreadId = GetCurrentThreadId();

    // Balanced holds the user's own values, so this confirms the settings work without changing behaviour.
    // On failure the agent keeps running without writing; the reason is in the log.
    ActuatorManager actuators;
    actuators.apply_profile(make_profile(ProfileName::Balanced, actuators.baseline()));

    // 3. Setup Message Window for Power Events
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"VigilanTune_MessageWindow";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);

    HPOWERNOTIFY hBatteryNotify =
        RegisterPowerSettingNotification(hwnd, &GUID_POWER_SAVING_STATUS, DEVICE_NOTIFY_WINDOW_HANDLE);

    std::thread heartbeat(heartbeat_loop, std::ref(actuators));

    SetConsoleCtrlHandler(
        [](DWORD type) -> BOOL {
            if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
                LOG_INFO("Main", "Shutdown signal received...");
                if (g_running.exchange(false)) {
                    {
                        std::lock_guard<std::mutex> lock(g_shutdown_mutex);
                        g_shutdown_cv.notify_all();
                    }
                    PostThreadMessage(s_mainThreadId, WM_QUIT, 0, 0);
                }
                return TRUE;
            }
            return FALSE;
        },
        TRUE);

    LOG_INFO("Main", "System operational. Enter Win32 message loop...");

    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    LOG_INFO("Main", "Shutting down...");
    if (g_running.exchange(false)) {
        {
            std::lock_guard<std::mutex> lock(g_shutdown_mutex);
            g_shutdown_cv.notify_all();
        }
    }

    if (hBatteryNotify)
        UnregisterPowerSettingNotification(hBatteryNotify);

    if (heartbeat.joinable())
        heartbeat.join();

    if (actuators.shutdown()) {
        LOG_INFO("Main", "Graceful shutdown complete.");
    } else {
        // Still exit with 0: the user asked to stop, and the watchdog would restart us otherwise.
        LOG_ERROR("Main", "Stopped, but the original power plan was not restored. The next start will retry.");
    }
    return 0;
}
