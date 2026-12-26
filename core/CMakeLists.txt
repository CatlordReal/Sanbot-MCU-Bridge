cmake_minimum_required(VERSION 3.16)
project(SanbotMCU LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(SQLite3 REQUIRED)

option(SANBOT_BUILD_USB "Build the USB transport library" ON)
option(SANBOT_BUILD_CLI "Build the smb CLI" ${SANBOT_BUILD_USB})
option(SANBOT_BUILD_COMMAND_DB_SMOKE "Build the offline database smoke test" ON)

set(command_database "${CMAKE_CURRENT_SOURCE_DIR}/../mcu-command-database/sanbot_mcu_commands.sqlite")
add_library(sanbot-mcu-core STATIC
  src/control-catalogue.cpp
  src/command-database.cpp
  src/packet-assembler.cpp)
add_library(Sanbot::Core ALIAS sanbot-mcu-core)
set_target_properties(sanbot-mcu-core PROPERTIES EXPORT_NAME Core POSITION_INDEPENDENT_CODE ON)
target_compile_features(sanbot-mcu-core PUBLIC cxx_std_20)
target_include_directories(sanbot-mcu-core PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/sanbot>")
target_link_libraries(sanbot-mcu-core PRIVATE SQLite::SQLite3)

if(SANBOT_BUILD_USB)
  find_package(PkgConfig REQUIRED)
  find_package(Threads REQUIRED)
  pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
  add_library(sanbot-mcu-usb STATIC src/usb-send.cpp)
  add_library(Sanbot::Usb ALIAS sanbot-mcu-usb)
  set_target_properties(sanbot-mcu-usb PROPERTIES EXPORT_NAME Usb POSITION_INDEPENDENT_CODE ON)
  target_link_libraries(sanbot-mcu-usb PUBLIC Sanbot::Core PRIVATE PkgConfig::LIBUSB Threads::Threads)
  install(TARGETS sanbot-mcu-usb EXPORT SanbotMCUUsbTargets)
  install(EXPORT SanbotMCUUsbTargets NAMESPACE Sanbot::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/SanbotMCU")
  install(FILES src/usb-send.h DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/sanbot")
endif()

if(SANBOT_BUILD_CLI)
  if(NOT SANBOT_BUILD_USB)
    message(FATAL_ERROR "SANBOT_BUILD_CLI requires SANBOT_BUILD_USB")
  endif()
  add_executable(smb src/main.cpp)
  file(RELATIVE_PATH installed_db_from_bin
    "${CMAKE_INSTALL_FULL_BINDIR}"
    "${CMAKE_INSTALL_FULL_DATADIR}/sanbot/sanbot_mcu_commands.sqlite")
  target_compile_definitions(smb PRIVATE SANBOT_DB_FROM_BIN="${installed_db_from_bin}")
  target_link_libraries(smb PRIVATE Sanbot::Usb)
  install(TARGETS smb)
endif()

if(SANBOT_BUILD_COMMAND_DB_SMOKE)
  enable_testing()
  add_executable(sanbot-command-db-smoke src/command-database-smoke.cpp)
  target_link_libraries(sanbot-command-db-smoke PRIVATE Sanbot::Core)
  add_test(NAME command-database-smoke COMMAND sanbot-command-db-smoke "${command_database}")
  if(TARGET Sanbot::Usb)
    add_executable(sanbot-usb-smoke src/usb-smoke.cpp)
    target_link_libraries(sanbot-usb-smoke PRIVATE Sanbot::Usb)
    add_test(NAME usb-validation-smoke COMMAND sanbot-usb-smoke)
  endif()
  if(TARGET smb)
    add_test(NAME cli-projector-dry-run
      COMMAND smb --db "${command_database}" --test --debug projector on)
    set_tests_properties(cli-projector-dry-run PROPERTIES
      PASS_REGULAR_EXPRESSION "04 04 03 01 B1 01")
  endif()
endif()

set(SANBOT_DATABASE_INSTALL_PATH "${CMAKE_INSTALL_DATADIR}/sanbot/sanbot_mcu_commands.sqlite")
set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/SanbotMCU")
configure_package_config_file(cmake/SanbotMCUConfig.cmake.in
  "${CMAKE_CURRENT_BINARY_DIR}/SanbotMCUConfig.cmake"
  INSTALL_DESTINATION "${package_dir}" PATH_VARS SANBOT_DATABASE_INSTALL_PATH)
install(TARGETS sanbot-mcu-core EXPORT SanbotMCUTargets)
install(FILES src/command-database.h src/control-catalogue.h
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/sanbot")
install(FILES "${command_database}" DESTINATION "${CMAKE_INSTALL_DATADIR}/sanbot")
install(EXPORT SanbotMCUTargets NAMESPACE Sanbot:: DESTINATION "${package_dir}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/SanbotMCUConfig.cmake" DESTINATION "${package_dir}")
