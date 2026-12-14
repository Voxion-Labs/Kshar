# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

if(KSHAR_BUILD_TESTS)
  kshar_add_populated_subdir(tests/cpp)
endif()

if(KSHAR_ENABLE_FUZZING)
  kshar_add_populated_subdir(tests/fuzz)
endif()
