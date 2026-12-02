#include "utest.h"

UTEST(Bootstrap, RunsATest){
    ASSERT_EQ(2,1+1);
}

UTEST(Bootstrap, KeepsGoingAfterAnExpect){
    EXPECT_EQ(2,1);
    EXPECT_EQ(3,4);
}
