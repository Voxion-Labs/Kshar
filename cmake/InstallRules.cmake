# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

include_guard(GLOBAL)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

function(kshar_configure_install_rules)
  if(NOT KSHAR_ENABLE_INSTALL)
    return()
  endif()

  set(_install_targets "")
  if(TARGET kshar_core)
    list(APPEND _install_targets kshar_core)
  endif()
  if(TARGET kshar_cli)
    list(APPEND _install_targets kshar_cli)
  endif()

  if(_install_targets)
    install(
      TARGETS ${_install_targets}
      EXPORT KsharTargets
      RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
      LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
      ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
      INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    )
  endif()

  install(
    DIRECTORY "${PROJECT_SOURCE_DIR}/core/include/kshar"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    FILES_MATCHING
      PATTERN "*.h"
      PATTERN "*.hpp"
  )

  if(EXISTS "${PROJECT_BINARY_DIR}/generated/include/kshar/version.hpp")
    install(
      FILES "${PROJECT_BINARY_DIR}/generated/include/kshar/version.hpp"
      DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/kshar"
    )
  endif()

  install(
    EXPORT KsharTargets
    FILE KsharTargets.cmake
    NAMESPACE Kshar::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Kshar"
  )

  configure_package_config_file(
    "${PROJECT_SOURCE_DIR}/cmake/KsharConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/KsharConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Kshar"
  )

  write_basic_package_version_file(
    "${PROJECT_BINARY_DIR}/KsharConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
  )

  install(
    FILES
      "${PROJECT_BINARY_DIR}/KsharConfig.cmake"
      "${PROJECT_BINARY_DIR}/KsharConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/Kshar"
  )

  install(
    FILES
      "${PROJECT_SOURCE_DIR}/LICENSE"
      "${PROJECT_SOURCE_DIR}/NOTICE"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/kshar"
  )
endfunction()
