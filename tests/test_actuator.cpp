#include <gtest/gtest.h>
#include "../src/agent/actuators.hpp"
#include "power_fixture.hpp"
#include <memory>

using namespace vigilantune;
using namespace vigilantune::power_settings;

namespace {
    constexpr GUID USER_PLAN = {0x11111111, 0x2222, 0x3333, {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb}};
    constexpr Profile SAVING{70, 90, 3, 0};

    class ApplyProfile : public ::testing::Test {
      protected:
        TemporaryFolder folder;
        std::shared_ptr<FakePowerBackend> backend = make_power_backend(USER_PLAN, L"My plan");
        ActuatorManager manager{backend, folder.state_file()};
        int activations = 0;

        void SetUp() override {
            ASSERT_EQ(manager.status(), PlanStatus::Active);
            backend->before_activate = [this](const GUID &) { ++activations; };
        }
        Profile values(const GUID &plan) {
            Profile result;
            backend->read_value(plan, processor_subgroup, energy_preference, PowerSource::AC, result.epp_ac);
            backend->read_value(plan, processor_subgroup, energy_preference, PowerSource::DC, result.epp_dc);
            backend->read_value(plan, processor_subgroup, boost_mode, PowerSource::AC, result.boost_ac);
            backend->read_value(plan, processor_subgroup, boost_mode, PowerSource::DC, result.boost_dc);
            return result;
        }
        // The attempt fails, and so does everything after it, without another write.
        void expect_inactive_after(size_t writes) {
            EXPECT_FALSE(manager.apply_profile(SAVING));
            EXPECT_EQ(manager.status(), PlanStatus::Inactive);
            EXPECT_TRUE(manager.status_reason().starts_with("Inactive: "));
            EXPECT_EQ(backend->write_count(), writes);

            backend->fail_activate = backend->fail_enumerate = backend->fail_active = ERROR_SUCCESS;
            backend->fail_write_number = 0;
            backend->after_write = nullptr;
            const int before = activations;
            EXPECT_FALSE(manager.apply_profile(SAVING));
            EXPECT_EQ(backend->write_count(), writes);
            EXPECT_EQ(activations, before);
        }
    };
} // namespace

TEST_F(ApplyProfile, WritesAllFourValuesAndActivatesOnce) {
    EXPECT_TRUE(manager.apply_profile(SAVING));
    EXPECT_EQ(values(VIGILANTUNE_PLAN), SAVING);
    EXPECT_EQ(backend->write_count(), 4u);
    EXPECT_EQ(activations, 1);
    EXPECT_EQ(manager.status(), PlanStatus::Active);
}

TEST_F(ApplyProfile, BalancedKeepsTheUsersOwnValues) {
    const Profile original = values(USER_PLAN);
    ASSERT_TRUE(manager.apply_profile(SAVING));
    ASSERT_TRUE(manager.apply_profile(make_profile(ProfileName::Balanced, manager.baseline())));
    EXPECT_EQ(values(VIGILANTUNE_PLAN), original);
    EXPECT_EQ(values(USER_PLAN), original);
}

// Invariant I4.
TEST_F(ApplyProfile, ClampsEveryValueToItsRange) {
    EXPECT_TRUE(manager.apply_profile({101, 0xffffffff, 5, 6}));
    EXPECT_EQ(values(VIGILANTUNE_PLAN), (Profile{100, 100, 4, 4}));
    EXPECT_TRUE(manager.apply_profile({0, 100, 0, 4}));
    EXPECT_EQ(values(VIGILANTUNE_PLAN), (Profile{0, 100, 0, 4}));
}

// Invariant I3: a write to an unknown setting would succeed and read back, so it must not be tried.
TEST(ApplyProfileMissingSetting, WritesNothing) {
    for (const GUID *missing : {&energy_preference, &boost_mode}) {
        TemporaryFolder folder;
        auto backend = std::make_shared<FakePowerBackend>(USER_PLAN, L"My plan");
        for (const GUID *setting : {&energy_preference, &boost_mode}) {
            if (setting != missing) {
                backend->seed_setting(USER_PLAN, processor_subgroup, *setting, 1, 1);
                continue;
            }
            // Readable, but not listed by Windows.
            ASSERT_EQ(backend->write_value(USER_PLAN, processor_subgroup, *setting, PowerSource::AC, 1), ERROR_SUCCESS);
        }
        const size_t seeded = backend->write_count();
        ActuatorManager manager(backend, folder.state_file());
        ASSERT_EQ(manager.status(), PlanStatus::Active);
        EXPECT_FALSE(manager.apply_profile(SAVING));
        EXPECT_EQ(manager.status(), PlanStatus::Inactive);
        EXPECT_EQ(backend->write_count(), seeded);
    }
}

TEST_F(ApplyProfile, StopsWhenSettingsCannotBeListed) {
    backend->fail_enumerate = ERROR_ACCESS_DENIED;
    expect_inactive_after(0);
    EXPECT_EQ(activations, 0);
}

TEST_F(ApplyProfile, StopsAtTheFirstFailedWrite) {
    backend->fail_write_number = 3;
    expect_inactive_after(2);
    EXPECT_EQ(backend->write_attempts, 3u);
    EXPECT_EQ(activations, 0);
}

TEST_F(ApplyProfile, StopsWhenActivationFails) {
    backend->fail_activate = ERROR_ACCESS_DENIED;
    expect_inactive_after(4);
}

// Invariant I3: Windows or a vendor tool replaces a value we wrote.
TEST_F(ApplyProfile, StopsWhenAValueReadsBackDifferently) {
    backend->after_write = [this] {
        if (backend->write_count() == 4)
            backend->seed_setting(VIGILANTUNE_PLAN, processor_subgroup, energy_preference, 71, 90);
    };
    expect_inactive_after(4);
}

TEST_F(ApplyProfile, StopsWhenTheActivePlanCannotBeRead) {
    backend->fail_active = ERROR_ACCESS_DENIED;
    expect_inactive_after(0);
}

TEST(Profiles, UseTheStartingValuesFromThePlan) {
    const Profile balanced{50, 50, 2, 1};
    EXPECT_EQ(make_profile(ProfileName::Efficiency, balanced), (Profile{60, 80, 3, 0}));
    EXPECT_EQ(make_profile(ProfileName::Balanced, balanced), balanced);
    EXPECT_EQ(make_profile(ProfileName::Performance, balanced), (Profile{0, 25, 2, 2}));
}

TEST(Profiles, NeverWorkAgainstTheUsersOwnPlan) {
    // A plan already more frugal than Efficiency, and one already faster than Performance on battery.
    EXPECT_EQ(make_profile(ProfileName::Efficiency, {75, 95, 0, 0}), (Profile{75, 95, 3, 0}));
    EXPECT_EQ(make_profile(ProfileName::Performance, {0, 10, 2, 2}), (Profile{0, 10, 2, 2}));
}
