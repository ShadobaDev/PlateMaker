cmake_minimum_required(VERSION 3.21)

# ---------------------------------------------------------------------------
# libplatemaker's first use of libvips, from several threads at once. An
# executable of its own: it links no libvips and starts none, as a consumer,
# while lib-unit-tests starts it for the whole run. CTest runs each case in a
# process of its own, so each is a first use.
# ---------------------------------------------------------------------------

# lib-unit-tests found or fetched GTest; a found one's targets are visible in its directory only.
if(NOT TARGET GTest::gtest)
    find_package(GTest REQUIRED)
endif()

add_executable(platemaker-lib-start-tests test_first_use.cpp)

target_link_libraries(platemaker-lib-start-tests
    PRIVATE
        Platemaker::platemaker
        GTest::gtest
        GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(platemaker-lib-start-tests
    DISCOVERY_TIMEOUT 30
)
