#include <gtest/gtest.h>

#include <thread>

#include "moses/util/time_budget.h"

using namespace NMoses;

namespace {
    TEST(TimeBudget, NotExpiredImmediately) {
        TTimeBudget budget = TTimeBudget::FromSeconds(10.0);
        EXPECT_FALSE(budget.Expired());
        EXPECT_GT(budget.Remaining().count(), 0);
    }

    TEST(TimeBudget, ExpiresAfterLimit) {
        TTimeBudget budget(std::chrono::milliseconds(20));
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        EXPECT_TRUE(budget.Expired());
        EXPECT_EQ(budget.Remaining().count(), 0) << "remaining is clamped to zero";
    }
} // namespace
