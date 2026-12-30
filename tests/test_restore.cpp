#include <gtest/gtest.h>
#include "../src/agent/actuators.hpp"
#include "power_fixture.hpp"
#include <chrono>
#include <memory>

using namespace vigilantune;

// Invariant I2, for the exits the agent can see. A manager destroyed without shutdown() stands for a crash.
namespace {
    constexpr GUID USER_PLAN = {0x11111111, 0x2222, 0x3333, {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb}};
    constexpr GUID OTHER_PLAN = {0x11111112, 0x2222, 0x3333, {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb}};
    constexpr Profile SAVING{70, 90, 3, 0};

    class Restore : public ::testing::Test {
      protected:
        TemporaryFolder folder;
        std::filesystem::path path = folder.state_file();
        StateFile file{path};
        std::shared_ptr<FakePowerBackend> backend = make_power_backend(USER_PLAN, L"My plan");

        void SetUp() override {
            for (const GUID &plan : {GUID_TYPICAL_POWER_SAVINGS, OTHER_PLAN}) {
                backend->add_scheme(plan, L"Another plan");
                seed_processor_settings(*backend, plan);
            }
        }
        bool is_active(const GUID &plan) {
            GUID active{};
            return backend->active_scheme(active) == ERROR_SUCCESS && IsEqualGUID(active, plan);
        }
        bool recorded_clean() { return file.load().value_or(AgentState{}).clean; }
        bool recorded_original(const GUID &plan) {
            return IsEqualGUID(file.load().value_or(AgentState{}).original_plan, plan) != 0;
        }
        void crash() {
            ActuatorManager manager(backend, path);
            ASSERT_TRUE(manager.apply_profile(SAVING));
        }
    };
} // namespace

TEST_F(Restore, ACleanExitPutsTheUsersPlanBack) {
    ActuatorManager manager(backend, path);
    ASSERT_TRUE(manager.apply_profile(SAVING));
    EXPECT_FALSE(recorded_clean());
    const size_t writes = backend->write_count();
    // The record may only say "clean" once the plan really is back.
    backend->before_activate = [&](const GUID &plan) {
        EXPECT_TRUE(IsEqualGUID(plan, USER_PLAN));
        EXPECT_FALSE(recorded_clean());
    };

    EXPECT_TRUE(manager.shutdown());
    EXPECT_TRUE(is_active(USER_PLAN));
    EXPECT_TRUE(recorded_clean());

    backend->before_activate = [](const GUID &) { FAIL() << "nothing may be activated after shutdown"; };
    EXPECT_TRUE(manager.shutdown());
    EXPECT_FALSE(manager.apply_profile(SAVING));
    EXPECT_EQ(backend->write_count(), writes);
}

TEST_F(Restore, StartsAgainAfterACleanExit) {
    {
        ActuatorManager first(backend, path);
        ASSERT_TRUE(first.shutdown());
    }
    backend->switch_plan_externally(GUID_TYPICAL_POWER_SAVINGS); // the user's choice, not a crash
    ActuatorManager second(backend, path);
    EXPECT_EQ(second.status(), PlanStatus::Active);
    EXPECT_FALSE(recorded_clean());
    EXPECT_TRUE(recorded_original(GUID_TYPICAL_POWER_SAVINGS));
}

TEST_F(Restore, UsesBalancedWhenTheOriginalWasDeleted) {
    ActuatorManager manager(backend, path);
    backend->remove_scheme(USER_PLAN);
    EXPECT_TRUE(manager.shutdown());
    EXPECT_TRUE(is_active(GUID_TYPICAL_POWER_SAVINGS));
    EXPECT_TRUE(recorded_clean());
}

TEST_F(Restore, KeepsAPlanTheUserSwitchedTo) {
    ActuatorManager manager(backend, path);
    backend->switch_plan_externally(OTHER_PLAN);
    EXPECT_TRUE(manager.shutdown());
    EXPECT_TRUE(is_active(OTHER_PLAN));
    EXPECT_TRUE(recorded_clean());
}

TEST_F(Restore, RestoresAfterAProfileFailure) {
    ActuatorManager manager(backend, path);
    backend->fail_write_number = 2;
    ASSERT_FALSE(manager.apply_profile(SAVING));
    ASSERT_TRUE(is_active(VIGILANTUNE_PLAN));
    EXPECT_TRUE(manager.shutdown());
    EXPECT_TRUE(is_active(USER_PLAN));
}

TEST_F(Restore, AFailedRestoreStaysUncleanAndIsRetried) {
    {
        ActuatorManager manager(backend, path);
        backend->fail_activate = ERROR_ACCESS_DENIED;
        EXPECT_FALSE(manager.shutdown());
        EXPECT_FALSE(recorded_clean());
        backend->fail_activate = ERROR_SUCCESS;
        backend->fail_active = ERROR_ACCESS_DENIED;
        EXPECT_FALSE(manager.shutdown());
        EXPECT_FALSE(recorded_clean());
        backend->fail_active = ERROR_SUCCESS;
    }
    ActuatorManager next(backend, path);
    EXPECT_TRUE(next.shutdown());
    EXPECT_TRUE(is_active(USER_PLAN));
}

TEST_F(Restore, ARestoreThatFailedAtStartIsRetriedAtExit) {
    crash();
    backend->fail_activate = ERROR_ACCESS_DENIED;
    ActuatorManager next(backend, path);
    ASSERT_EQ(next.status(), PlanStatus::Inactive);
    EXPECT_FALSE(next.shutdown());
    EXPECT_FALSE(recorded_clean());

    backend->fail_activate = ERROR_SUCCESS;
    EXPECT_TRUE(next.shutdown());
    EXPECT_TRUE(is_active(USER_PLAN));
    EXPECT_TRUE(recorded_clean());
}

TEST_F(Restore, TheOriginalIsNotForgottenWhenReplacingTheWatchdogsPlanFails) {
    crash();
    backend->switch_plan_externally(GUID_TYPICAL_POWER_SAVINGS);
    backend->fail_activate = ERROR_ACCESS_DENIED;
    {
        ActuatorManager blocked(backend, path);
        ASSERT_EQ(blocked.status(), PlanStatus::Inactive);
        blocked.shutdown();
    }
    backend->fail_activate = ERROR_SUCCESS;
    ActuatorManager next(backend, path);
    EXPECT_TRUE(next.shutdown());
    EXPECT_TRUE(is_active(USER_PLAN));
}

// Signing out, shutting down or closing the console does not call shutdown() yet.
TEST_F(Restore, BalancedChosenWhileRunningSurvivesAnUncleanExit) {
    {
        ActuatorManager manager(backend, path);
        backend->switch_plan_externally(GUID_TYPICAL_POWER_SAVINGS);
        manager.check_active_plan();
        EXPECT_EQ(manager.status(), PlanStatus::Paused);
    }
    ActuatorManager next(backend, path);
    EXPECT_TRUE(recorded_original(GUID_TYPICAL_POWER_SAVINGS));
    EXPECT_TRUE(next.shutdown());
    EXPECT_TRUE(is_active(GUID_TYPICAL_POWER_SAVINGS));
}

TEST_F(Restore, TheLastPlanChosenWhileRunningSurvivesACrash) {
    {
        ActuatorManager manager(backend, path);
        backend->switch_plan_externally(GUID_TYPICAL_POWER_SAVINGS);
        manager.check_active_plan();
        backend->switch_plan_externally(OTHER_PLAN);
        manager.check_active_plan();
    }
    backend->switch_plan_externally(GUID_TYPICAL_POWER_SAVINGS); // the watchdog
    ActuatorManager next(backend, path);
    EXPECT_TRUE(recorded_original(OTHER_PLAN));
    EXPECT_TRUE(next.shutdown());
    EXPECT_TRUE(is_active(OTHER_PLAN));
}

// A game booster or vendor tool switches to its own plan, then puts back the one it found: ours.
TEST_F(Restore, AToolThatSwitchesAwayAndBackDoesNotReplaceTheOriginal) {
    {
        ActuatorManager manager(backend, path);
        backend->switch_plan_externally(OTHER_PLAN);
        manager.check_active_plan();
        ASSERT_TRUE(recorded_original(OTHER_PLAN));
        backend->switch_plan_externally(VIGILANTUNE_PLAN);
        manager.check_active_plan();
        EXPECT_TRUE(recorded_original(USER_PLAN));
        EXPECT_EQ(manager.status(), PlanStatus::Paused);
    }
    ActuatorManager next(backend, path);
    EXPECT_TRUE(recorded_original(USER_PLAN));
    // The same, but exiting before the return is noticed.
    backend->switch_plan_externally(OTHER_PLAN);
    next.check_active_plan();
    backend->switch_plan_externally(VIGILANTUNE_PLAN);
    EXPECT_TRUE(next.shutdown());
    EXPECT_TRUE(is_active(USER_PLAN));
    EXPECT_TRUE(recorded_original(USER_PLAN));
}

TEST_F(Restore, StartingWithOurPlanSelectedAfterACleanExitIsNotCleanWhileRunning) {
    {
        ActuatorManager first(backend, path);
        ASSERT_TRUE(first.shutdown());
    }
    backend->switch_plan_externally(VIGILANTUNE_PLAN); // picked from the Windows plan list
    {
        ActuatorManager second(backend, path);
        ASSERT_EQ(second.status(), PlanStatus::Active);
        EXPECT_FALSE(recorded_clean());
    }
    backend->switch_plan_externally(GUID_TYPICAL_POWER_SAVINGS); // a crash, then the watchdog
    ActuatorManager third(backend, path);
    EXPECT_TRUE(recorded_original(USER_PLAN));
}

TEST_F(Restore, AFailedRecordIsRetriedAtTheNextCheck) {
    ActuatorManager manager(backend, path);
    const auto blocker = std::filesystem::path(path.wstring() + L".tmp");
    std::filesystem::create_directory(blocker);
    backend->switch_plan_externally(OTHER_PLAN);
    manager.check_active_plan();
    ASSERT_TRUE(recorded_original(USER_PLAN));
    std::filesystem::remove(blocker);
    manager.check_active_plan();
    EXPECT_TRUE(recorded_original(OTHER_PLAN));
}

TEST_F(Restore, APlanChangeIsRecordedOnlyOnce) {
    ActuatorManager manager(backend, path);
    backend->switch_plan_externally(OTHER_PLAN);
    manager.check_active_plan();
    ASSERT_TRUE(recorded_original(OTHER_PLAN));
    std::filesystem::remove(path);
    manager.check_active_plan();
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST_F(Restore, CheckingAnUnchangedPlanDoesNothing) {
    ActuatorManager manager(backend, path);
    const auto before = std::filesystem::last_write_time(path);
    std::filesystem::last_write_time(path, before - std::chrono::hours(1));
    const auto marked = std::filesystem::last_write_time(path);
    backend->before_activate = [](const GUID &) { FAIL() << "checking must not activate a plan"; };
    manager.check_active_plan();
    EXPECT_EQ(manager.status(), PlanStatus::Active);
    EXPECT_EQ(std::filesystem::last_write_time(path), marked);

    // Nor does it record anything after shutdown.
    backend->before_activate = nullptr;
    ASSERT_TRUE(manager.shutdown());
    backend->switch_plan_externally(OTHER_PLAN);
    manager.check_active_plan();
    EXPECT_TRUE(recorded_original(USER_PLAN));
}

TEST_F(Restore, ShutdownLeavesAForeignPlanAlone) {
    backend->add_scheme(VIGILANTUNE_PLAN, L"Someone else's");
    backend->switch_plan_externally(VIGILANTUNE_PLAN);
    ActuatorManager manager(backend, path);
    ASSERT_EQ(manager.status(), PlanStatus::Inactive);
    EXPECT_TRUE(manager.shutdown());
    EXPECT_TRUE(is_active(VIGILANTUNE_PLAN));
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST_F(Restore, AnUncleanStartRestoresBeforeStarting) {
    crash();
    ASSERT_TRUE(is_active(VIGILANTUNE_PLAN));
    std::vector<GUID> activated;
    backend->before_activate = [&](const GUID &plan) { activated.push_back(plan); };

    ActuatorManager next(backend, path);
    EXPECT_EQ(next.status(), PlanStatus::Active);
    ASSERT_EQ(activated.size(), 2u);
    EXPECT_TRUE(IsEqualGUID(activated[0], USER_PLAN));
    EXPECT_TRUE(IsEqualGUID(activated[1], VIGILANTUNE_PLAN));
    EXPECT_TRUE(recorded_original(USER_PLAN));
    EXPECT_TRUE(next.shutdown());
    EXPECT_TRUE(is_active(USER_PLAN));
}

// After a crash the watchdog activates Balanced, which must not become the "original".
TEST_F(Restore, TheWatchdogsBalancedPlanDoesNotReplaceTheOriginal) {
    crash();
    backend->switch_plan_externally(GUID_TYPICAL_POWER_SAVINGS);
    ActuatorManager next(backend, path);
    EXPECT_EQ(next.status(), PlanStatus::Active);
    EXPECT_TRUE(recorded_original(USER_PLAN));
    EXPECT_TRUE(next.shutdown());
    EXPECT_TRUE(is_active(USER_PLAN));
}

TEST_F(Restore, AnUncleanStartKeepsAPlanTheUserChoseSince) {
    crash();
    backend->switch_plan_externally(OTHER_PLAN);
    ActuatorManager next(backend, path);
    EXPECT_EQ(next.status(), PlanStatus::Active);
    EXPECT_TRUE(recorded_original(OTHER_PLAN));
}

TEST_F(Restore, AnUncleanStartWithoutTheOriginalUsesBalanced) {
    crash();
    backend->remove_scheme(USER_PLAN);
    ActuatorManager next(backend, path);
    EXPECT_EQ(next.status(), PlanStatus::Active);
    EXPECT_TRUE(recorded_original(GUID_TYPICAL_POWER_SAVINGS));
}

TEST_F(Restore, AnUncleanStartThatCannotRestoreDoesNotStart) {
    crash();
    const size_t writes = backend->write_count();
    backend->fail_activate = ERROR_ACCESS_DENIED;
    ActuatorManager next(backend, path);
    EXPECT_EQ(next.status(), PlanStatus::Inactive);
    EXPECT_FALSE(next.apply_profile(SAVING));
    EXPECT_EQ(backend->write_count(), writes);
    EXPECT_FALSE(recorded_clean());
    EXPECT_TRUE(recorded_original(USER_PLAN)); // still there for the next attempt
}

TEST_F(Restore, TheFailSafeOnlyReplacesOurPlan) {
    EXPECT_EQ(apply_fail_safe(*backend, GUID_TYPICAL_POWER_SAVINGS), FailSafeResult::NotNeeded);
    EXPECT_TRUE(is_active(USER_PLAN));

    crash();
    backend->fail_active = ERROR_ACCESS_DENIED;
    EXPECT_EQ(apply_fail_safe(*backend, GUID_TYPICAL_POWER_SAVINGS), FailSafeResult::Failed);
    backend->fail_active = ERROR_SUCCESS;
    backend->fail_activate = ERROR_ACCESS_DENIED;
    EXPECT_EQ(apply_fail_safe(*backend, GUID_TYPICAL_POWER_SAVINGS), FailSafeResult::Failed);
    EXPECT_TRUE(is_active(VIGILANTUNE_PLAN));
    backend->fail_activate = ERROR_SUCCESS;
    EXPECT_EQ(apply_fail_safe(*backend, GUID_TYPICAL_POWER_SAVINGS), FailSafeResult::Applied);
    EXPECT_TRUE(is_active(GUID_TYPICAL_POWER_SAVINGS));
}

// Dies before every single power operation of a whole run, on a first and on a later run, with and
// without the watchdog stepping in. The next run must always end on the user's own, unchanged plan.
TEST(RestoreAfterACrash, WorksFromEveryPoint) {
    struct ProcessDied {};
    for (const bool earlier_run : {false, true}) {
        for (const bool watchdog : {false, true}) {
            bool finished = false;
            size_t point = 1;
            for (; !finished; ++point) {
                SCOPED_TRACE("earlier run " + std::to_string(earlier_run) + ", watchdog " + std::to_string(watchdog) +
                             ", dies before operation " + std::to_string(point));
                TemporaryFolder folder;
                const auto path = folder.state_file();
                auto backend = make_power_backend(USER_PLAN, L"My plan");
                backend->add_scheme(GUID_TYPICAL_POWER_SAVINGS, L"Balanced");
                seed_processor_settings(*backend, GUID_TYPICAL_POWER_SAVINGS);
                const auto run = [&] {
                    ActuatorManager manager(backend, path);
                    return manager.apply_profile(SAVING) && manager.shutdown();
                };
                if (earlier_run)
                    ASSERT_TRUE(run());

                size_t operations = 0;
                backend->on_call = [&] {
                    if (++operations == point)
                        throw ProcessDied{};
                };
                try {
                    finished = run();
                } catch (const ProcessDied &) {
                }
                backend->on_call = nullptr;
                if (watchdog && !finished)
                    apply_fail_safe(*backend, GUID_TYPICAL_POWER_SAVINGS);

                ASSERT_TRUE(run());
                GUID active{};
                backend->active_scheme(active);
                ASSERT_TRUE(IsEqualGUID(active, USER_PLAN));
                DWORD value = 0;
                backend->read_value(USER_PLAN, power_settings::processor_subgroup, power_settings::energy_preference,
                                    PowerSource::AC, value);
                ASSERT_EQ(value, 33u);
                std::vector<GUID> plans;
                backend->enumerate_schemes(plans);
                ASSERT_EQ(plans.size(), 3u);
            }
            EXPECT_GT(point, 15u); // it really did stop at many points
        }
    }
}
