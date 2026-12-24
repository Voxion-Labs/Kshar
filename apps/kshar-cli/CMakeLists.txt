# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

add_executable(kshar_cli
  main.cpp
  arg_parser.cpp
  console_sink.cpp
)

target_link_libraries(kshar_cli PRIVATE Kshar::kshar_core)

set_target_properties(kshar_cli PROPERTIES
  OUTPUT_NAME "kshar-cli"
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
)

kshar_apply_platform_definitions(kshar_cli)
kshar_apply_strict_fp(kshar_cli)
kshar_apply_warnings(kshar_cli)
kshar_apply_sanitizers(kshar_cli)
kshar_enable_lto(kshar_cli)
