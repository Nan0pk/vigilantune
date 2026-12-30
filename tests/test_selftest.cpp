#include <gtest/gtest.h>
#include "../src/agent/selftest.hpp"
#include "power_fixture.hpp"
#include <sstream>

using namespace vigilantune;

namespace {
    constexpr GUID USER_PLAN = {0x11111111, 0x2222, 0x3333, {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb}};

    class SelfTest : public ::testing::Test {
      protected:
        TemporaryFolder folder;
        std::shared_ptr<FakePowerBackend> backend = make_power_backend(USER_PLAN, L"My plan");
        std::ostringstream out;

        int run(std::istream *step = nullptr) {
            ActuatorManager manager(backend, folder.state_file());
            return run_selftest(manager, out, step);
        }
        bool users_plan_is_active() {
            GUID active{};
            return backend->active_scheme(active) == ERROR_SUCCESS && IsEqualGUID(active, USER_PLAN);
        }
    };
} // namespace

TEST_F(SelfTest, PrintsEveryProfileAndRestores) {
    EXPECT_EQ(run(), 0);
    EXPECT_EQ(out.str(), "PROFILE Efficiency PASS epp_ac=60 epp_dc=80 boost_ac=3 boost_dc=0\n"
                         "PROFILE Balanced PASS epp_ac=33 epp_dc=55 boost_ac=2 boost_dc=1\n"
                         "PROFILE Performance PASS epp_ac=0 epp_dc=25 boost_ac=2 boost_dc=2\n"
                         "RESTORE PASS\n");
    EXPECT_TRUE(users_plan_is_active());
}

TEST_F(SelfTest, StepsOneLineAtATimeAndSurvivesClosedInput) {
    std::istringstream input("next\n"); // then the input ends
    EXPECT_EQ(run(&input), 0);
    EXPECT_TRUE(users_plan_is_active());
}

TEST_F(SelfTest, AFailedProfileStopsButStillRestores) {
    backend->fail_write_number = 6; // in the second profile
    EXPECT_EQ(run(), 1);
    EXPECT_NE(out.str().find("PROFILE Efficiency PASS"), std::string::npos);
    EXPECT_NE(out.str().find("PROFILE Balanced FAIL Inactive: "), std::string::npos);
    EXPECT_EQ(out.str().find("Performance"), std::string::npos);
    EXPECT_NE(out.str().find("RESTORE PASS"), std::string::npos);
    EXPECT_TRUE(users_plan_is_active());
}

TEST_F(SelfTest, AFailedStartIsReported) {
    backend->fail_duplicate = ERROR_ACCESS_DENIED;
    EXPECT_EQ(run(), 1);
    EXPECT_TRUE(out.str().starts_with("START FAIL Inactive: "));
    EXPECT_TRUE(users_plan_is_active());
}

TEST_F(SelfTest, AFailedRestoreFailsTheTest) {
    ActuatorManager manager(backend, folder.state_file());
    int activations = 0;
    backend->before_activate = [&](const GUID &) {
        if (++activations == 4) // three profiles, then the restore
            backend->fail_activate = ERROR_ACCESS_DENIED;
    };
    EXPECT_EQ(run_selftest(manager, out), 1);
    EXPECT_TRUE(out.str().ends_with("RESTORE FAIL\n"));
}
