if(KSHAR_BUILD_TESTS)
  kshar_add_populated_subdir(cpp)
endif()

if(KSHAR_ENABLE_FUZZING)
  kshar_add_populated_subdir(fuzz)
endif()
