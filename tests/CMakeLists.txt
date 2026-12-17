if(KSHAR_BUILD_TESTS)
  kshar_add_populated_subdir(tests/cpp)
endif()

if(KSHAR_ENABLE_FUZZING)
  kshar_add_populated_subdir(tests/fuzz)
endif()
