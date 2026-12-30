#include <gtest/gtest.h>
#include "../src/agent/actuators.hpp"
#include "power_fixture.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>

using namespace vigilantune;

namespace {
    GUID user_plan(unsigned long variant = 0) {
        return {0x11111111 + variant, 0x2222, 0x3333, {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb}};
    }
    constexpr PowerBaseline SEEDED{33, 55, 2, 1};

    class PlanOwnership : public ::testing::Test {
      protected:
        TemporaryFolder folder;
        std::filesystem::path path = folder.state_file();
        StateFile file{path};
        std::shared_ptr<FakePowerBackend> backend = make_power_backend(user_plan(), L"My plan");

        GUID active() {
            GUID id{};
            backend->active_scheme(id);
            return id;
        }
        std::wstring name(const GUID &plan) {
            std::wstring text;
            backend->friendly_name(plan, text);
            return text;
        }
        size_t plan_count() {
            std::vector<GUID> plans;
            backend->enumerate_schemes(plans);
            return plans.size();
        }
        void write_text(const std::string &text) {
            std::filesystem::create_directories(path.parent_path());
            std::ofstream(path, std::ios::binary) << text;
        }
        // A folder in place of the temporary file: the state can still be read, but not saved.
        void block_saving() { std::filesystem::create_directories(path.wstring() + L".tmp"); }
        static bool apply(ActuatorManager &manager) { return manager.apply_profile({70, 90, 3, 0}); }
        // Nothing about the machine's power plans may have changed.
        void expect_untouched(const ActuatorManager &manager, size_t plans) {
            EXPECT_EQ(manager.status(), PlanStatus::Inactive);
            EXPECT_TRUE(manager.status_reason().starts_with("Inactive: "));
            EXPECT_TRUE(IsEqualGUID(active(), user_plan()));
            EXPECT_EQ(name(user_plan()), L"My plan");
            EXPECT_EQ(plan_count(), plans);
            EXPECT_EQ(backend->write_count(), 0u);
        }
    };
} // namespace

TEST_F(PlanOwnership, CreatesAndActivatesOnePlanFromTheOriginal) {
    ActuatorManager manager(backend, path);
    EXPECT_EQ(manager.status(), PlanStatus::Active);
    EXPECT_TRUE(IsEqualGUID(active(), VIGILANTUNE_PLAN));
    EXPECT_EQ(name(VIGILANTUNE_PLAN), L"VigilanTune");
    EXPECT_EQ(name(user_plan()), L"My plan");
    EXPECT_EQ(plan_count(), 2u);

    const auto state = file.load();
    ASSERT_TRUE(state);
    EXPECT_TRUE(IsEqualGUID(state->original_plan, user_plan()));
    EXPECT_TRUE(state->owns_plan);
    EXPECT_EQ(state->baseline, SEEDED);
}

TEST_F(PlanOwnership, RecordsTheOriginalBeforeActivatingOurPlan) {
    int activations = 0;
    backend->before_activate = [&](const GUID &plan) {
        ++activations;
        EXPECT_TRUE(IsEqualGUID(plan, VIGILANTUNE_PLAN));
        const auto state = file.load();
        ASSERT_TRUE(state);
        EXPECT_TRUE(IsEqualGUID(state->original_plan, user_plan()));
        EXPECT_TRUE(state->owns_plan);
    };
    ActuatorManager manager(backend, path);
    EXPECT_EQ(activations, 1);
}

// Invariant I1.
TEST_F(PlanOwnership, WritesOnlyToOurPlan) {
    ActuatorManager manager(backend, path);
    ASSERT_TRUE(apply(manager));
    ASSERT_EQ(backend->write_count(), 4u);
    for (const auto &target : backend->write_targets())
        EXPECT_TRUE(IsEqualGUID(target, VIGILANTUNE_PLAN));
    DWORD value = 0;
    ASSERT_EQ(backend->read_value(user_plan(), power_settings::processor_subgroup, power_settings::boost_mode,
                                  PowerSource::AC, value),
              ERROR_SUCCESS);
    EXPECT_EQ(value, SEEDED.boost_ac);
}

TEST_F(PlanOwnership, AnOutsidePlanChangeStopsAllWritesForGood) {
    ActuatorManager manager(backend, path);
    backend->add_scheme(user_plan(1), L"Vendor plan");
    backend->switch_plan_externally(user_plan(1));

    EXPECT_FALSE(apply(manager));
    EXPECT_EQ(backend->write_count(), 0u);
    EXPECT_TRUE(IsEqualGUID(active(), user_plan(1)));
    EXPECT_EQ(manager.status(), PlanStatus::Paused);
    EXPECT_EQ(manager.status_reason(), "Paused: power plan changed outside VigilanTune");

    backend->switch_plan_externally(VIGILANTUNE_PLAN);
    EXPECT_FALSE(apply(manager));
    EXPECT_EQ(backend->write_count(), 0u);
}

TEST_F(PlanOwnership, APlanChangeDuringAWriteIsNotUndone) {
    ActuatorManager manager(backend, path);
    backend->after_write = [&] { backend->switch_plan_externally(user_plan()); };
    EXPECT_FALSE(apply(manager));
    EXPECT_TRUE(IsEqualGUID(active(), user_plan()));
    EXPECT_EQ(manager.status(), PlanStatus::Paused);
}

TEST_F(PlanOwnership, AForeignPlanAtOurIdIsLeftAlone) {
    backend->add_scheme(VIGILANTUNE_PLAN, L"VigilanTune");
    ActuatorManager manager(backend, path);
    expect_untouched(manager, 2);
    EXPECT_FALSE(apply(manager));
    EXPECT_EQ(backend->write_count(), 0u);
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST_F(PlanOwnership, AForeignActivePlanAtOurIdIsLeftAlone) {
    backend = make_power_backend(VIGILANTUNE_PLAN, L"Someone else's");
    ActuatorManager manager(backend, path);
    EXPECT_EQ(manager.status(), PlanStatus::Inactive);
    EXPECT_EQ(name(VIGILANTUNE_PLAN), L"Someone else's");
    EXPECT_EQ(plan_count(), 1u);
}

TEST_F(PlanOwnership, AStateFileWithoutTheClaimIsNotProofOfOwnership) {
    ASSERT_TRUE(file.save({user_plan(), false, SEEDED}));
    backend->add_scheme(VIGILANTUNE_PLAN, L"My plan");
    ActuatorManager manager(backend, path);
    expect_untouched(manager, 2);
}

TEST_F(PlanOwnership, ADamagedStateFileIsNotProofOfOwnership) {
    write_text("{\"version\": 1, \"owns_plan\": true}");
    backend->add_scheme(VIGILANTUNE_PLAN, L"VigilanTune");
    ActuatorManager manager(backend, path);
    expect_untouched(manager, 2);
}

TEST_F(PlanOwnership, ALegacyNamedPlanIsTheUsersOriginal) {
    backend = make_power_backend(user_plan(), L"Nanoloop AI Optimized");
    ActuatorManager manager(backend, path);
    ASSERT_EQ(manager.status(), PlanStatus::Active);
    EXPECT_EQ(name(user_plan()), L"Nanoloop AI Optimized");
    EXPECT_EQ(plan_count(), 2u);
    const auto state = file.load();
    ASSERT_TRUE(state);
    EXPECT_TRUE(IsEqualGUID(state->original_plan, user_plan()));
}

TEST_F(PlanOwnership, AfterACrashTheRecordedOriginalIsKept) {
    { ActuatorManager first(backend, path); }
    ASSERT_TRUE(IsEqualGUID(active(), VIGILANTUNE_PLAN));
    backend->write_value(VIGILANTUNE_PLAN, power_settings::processor_subgroup, power_settings::energy_preference,
                         PowerSource::AC, 99);

    ActuatorManager second(backend, path);
    EXPECT_EQ(second.status(), PlanStatus::Active);
    EXPECT_EQ(plan_count(), 2u);
    const auto state = file.load();
    ASSERT_TRUE(state);
    EXPECT_TRUE(IsEqualGUID(state->original_plan, user_plan()));
    EXPECT_EQ(state->baseline, SEEDED);
}

TEST_F(PlanOwnership, OurPlanIsCopiedAgainFromANewOriginal) {
    { ActuatorManager first(backend, path); }
    backend->add_scheme(user_plan(1), L"Other");
    backend->seed_setting(user_plan(1), power_settings::processor_subgroup, power_settings::energy_preference, 10, 20);
    backend->seed_setting(user_plan(1), power_settings::processor_subgroup, power_settings::boost_mode, 1, 0);
    backend->switch_plan_externally(user_plan(1));

    ActuatorManager second(backend, path);
    EXPECT_EQ(second.status(), PlanStatus::Active);
    EXPECT_EQ(plan_count(), 3u);
    const auto state = file.load();
    ASSERT_TRUE(state);
    EXPECT_TRUE(IsEqualGUID(state->original_plan, user_plan(1)));
    EXPECT_EQ(state->baseline, (PowerBaseline{10, 20, 1, 0}));
}

TEST_F(PlanOwnership, ADeletedPlanIsCreatedAgain) {
    { ActuatorManager first(backend, path); }
    backend->switch_plan_externally(user_plan());
    ASSERT_EQ(backend->delete_scheme(VIGILANTUNE_PLAN), ERROR_SUCCESS);
    ActuatorManager second(backend, path);
    EXPECT_EQ(second.status(), PlanStatus::Active);
    EXPECT_TRUE(backend->has_scheme(VIGILANTUNE_PLAN));
}

TEST_F(PlanOwnership, NothingChangesWhenTheStateCannotBeSaved) {
    std::filesystem::create_directories(path); // a folder where the file should be
    ActuatorManager blocked(backend, path);
    expect_untouched(blocked, 1);
    ActuatorManager no_folder(backend, {});
    expect_untouched(no_folder, 1);
}

TEST_F(PlanOwnership, OurPlanIsNotActivatedWhenANewOriginalCannotBeRecorded) {
    { ActuatorManager first(backend, path); }
    backend->switch_plan_externally(user_plan());
    block_saving();
    ActuatorManager second(backend, path);
    expect_untouched(second, 2);
}

TEST_F(PlanOwnership, AnIdTakenAtTheLastMomentIsNotClaimed) {
    backend->fail_duplicate = ERROR_ALREADY_EXISTS;
    ActuatorManager manager(backend, path);
    expect_untouched(manager, 1);
    ASSERT_TRUE(file.load());
    EXPECT_FALSE(file.load()->owns_plan);
}

TEST_F(PlanOwnership, AnOldCopyThatIsSlowToDisappearStaysOurs) {
    { ActuatorManager first(backend, path); }
    backend->switch_plan_externally(user_plan());
    backend->fail_duplicate = ERROR_ALREADY_EXISTS;
    {
        ActuatorManager second(backend, path);
        EXPECT_EQ(second.status(), PlanStatus::Inactive);
    }
    ASSERT_TRUE(file.load());
    EXPECT_TRUE(file.load()->owns_plan);
    backend->fail_duplicate = ERROR_SUCCESS;
    ActuatorManager third(backend, path);
    EXPECT_EQ(third.status(), PlanStatus::Active);
}

TEST_F(PlanOwnership, AnOldCopyThatCannotBeReplacedIsNotUsed) {
    { ActuatorManager first(backend, path); }
    backend->switch_plan_externally(user_plan());
    backend->fail_delete = ERROR_ACCESS_DENIED;
    ActuatorManager second(backend, path);
    expect_untouched(second, 2);

    // It is still ours, so a later start can replace it.
    backend->fail_delete = ERROR_SUCCESS;
    ActuatorManager third(backend, path);
    EXPECT_EQ(third.status(), PlanStatus::Active);
}

// Every setting must follow the user's plan, not only the two we change.
TEST_F(PlanOwnership, EveryStartTakesAFreshCopyOfTheUsersPlan) {
    const GUID sleep = {0x238c9fa8, 0x0aad, 0x41ed, {0x83, 0xf4, 0x97, 0xbe, 0x24, 0x2c, 0x8f, 0x20}};
    const GUID timeout = {0x29f6c1db, 0x86da, 0x48c5, {0x9f, 0xdb, 0xf2, 0xb6, 0x7b, 0x1f, 0x44, 0xda}};
    const auto timeout_in_ours = [&] {
        DWORD value = 12345;
        backend->read_value(VIGILANTUNE_PLAN, sleep, timeout, PowerSource::AC, value);
        return value;
    };
    backend->seed_setting(user_plan(), sleep, timeout, 600, 300);
    {
        ActuatorManager first(backend, path);
        EXPECT_EQ(timeout_in_ours(), 600u);
        ASSERT_TRUE(first.shutdown());
    }
    backend->seed_setting(user_plan(), sleep, timeout, 0, 0); // the user chooses "never sleep"
    ActuatorManager second(backend, path);
    EXPECT_EQ(second.status(), PlanStatus::Active);
    EXPECT_EQ(timeout_in_ours(), 0u);
    EXPECT_EQ(plan_count(), 2u);
}

TEST_F(PlanOwnership, NothingChangesWhenTheBaselineCannotBeRead) {
    backend = std::make_shared<FakePowerBackend>(user_plan(), L"My plan");
    ActuatorManager manager(backend, path);
    expect_untouched(manager, 1);
}

TEST_F(PlanOwnership, AFailedCreationNeverFallsBackToTheUsersPlan) {
    backend->fail_duplicate = ERROR_ACCESS_DENIED;
    ActuatorManager manager(backend, path);
    expect_untouched(manager, 1);
    EXPECT_FALSE(apply(manager));
    EXPECT_EQ(backend->write_count(), 0u);
}

TEST_F(PlanOwnership, AFailedActivationNeverFallsBackToTheUsersPlan) {
    backend->fail_activate = ERROR_ACCESS_DENIED;
    ActuatorManager manager(backend, path);
    expect_untouched(manager, 2);
    EXPECT_FALSE(apply(manager));
    EXPECT_EQ(backend->write_count(), 0u);
}

TEST_F(PlanOwnership, StateSurvivesARoundTripAndReplacesTheOldFile) {
    ASSERT_TRUE(file.save({user_plan(1), false, {}}));
    ASSERT_TRUE(file.save({user_plan(), true, SEEDED}));
    const auto state = file.load();
    ASSERT_TRUE(state);
    EXPECT_TRUE(IsEqualGUID(state->original_plan, user_plan()));
    EXPECT_TRUE(state->owns_plan);
    EXPECT_EQ(state->baseline, SEEDED);
    const auto folder_path = path.parent_path();
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator(folder_path), std::filesystem::directory_iterator{}),
              1);
}

TEST_F(PlanOwnership, AStateFileFromBeforeCleanExistedIsNotClean) {
    std::string text = serialize_state({user_plan(), true, SEEDED, true});
    ASSERT_TRUE(parse_state(text)->clean);
    const std::string field = "\"clean\": true,";
    text.erase(text.find(field), field.size());
    const auto state = parse_state(text);
    ASSERT_TRUE(state);
    EXPECT_FALSE(state->clean);
    EXPECT_TRUE(state->owns_plan);
    EXPECT_EQ(state->baseline, SEEDED);
}

TEST_F(PlanOwnership, InvalidStateIsRejected) {
    const std::string valid = serialize_state({user_plan(), true, SEEDED});
    ASSERT_TRUE(parse_state(valid));
    EXPECT_FALSE(parse_state(""));
    EXPECT_FALSE(parse_state(valid.substr(0, valid.size() / 2)));
    EXPECT_FALSE(parse_state(valid + valid));
    const auto with = [&](const std::string &from, const std::string &to) {
        std::string text = valid;
        text.replace(text.find(from), from.size(), to);
        return text;
    };
    EXPECT_FALSE(parse_state(with("\"version\": 1", "\"version\": 2")));
    EXPECT_FALSE(parse_state(with("11111111-", "1111111-")));
    EXPECT_FALSE(parse_state(with("true", "1")));
    EXPECT_FALSE(parse_state(with("\"clean\": false", "\"clean\": 0")));
    EXPECT_FALSE(parse_state(with("\"clean\": false,", "\"clean\": false, \"clean\": true,")));
    EXPECT_FALSE(parse_state(with(": 33", ": -33")));
}
