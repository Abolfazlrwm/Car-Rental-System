cmake_minimum_required(VERSION 3.10)
project(CarRentalSystem
        VERSION 3.14.0
        DESCRIPTION "Car Rental Management System — modern C++17 with hand-built data structures"
        LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CRS_WERROR "Treat compiler warnings as errors" OFF)
option(CRS_SANITIZE "Build everything with AddressSanitizer + UBSan (GCC/Clang)" OFF)

# Warnings: keep the codebase honest.
if(MSVC)
    add_compile_options(/W4 /utf-8)  # Persian UI literals are UTF-8
    if(CRS_WERROR)
        add_compile_options(/WX)
    endif()
else()
    add_compile_options(-Wall -Wextra)
    if(CRS_WERROR)
        add_compile_options(-Werror)
    endif()
    if(CRS_SANITIZE)
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        string(APPEND CMAKE_EXE_LINKER_FLAGS " -fsanitize=address,undefined")
    endif()
endif()

# ---------------------------------------------------------------- core
# Every module except the console entry point, compiled ONCE and shared
# by the app and the test runner (they used to compile the same sources
# twice).
add_library(crs_core STATIC
    manager_system/AtomicFile.cpp
    manager_system/Csv.cpp
    manager_system/Validation.cpp
    manager_system/SHA256.cpp
    manager_system/User.cpp
    manager_system/Car.cpp
    manager_system/Reservation.cpp
    manager_system/Date.cpp
    manager_system/I18n.cpp
    manager_system/Png.cpp
    manager_system/Pdf.cpp
    manager_system/RestServer.cpp
    manager_system/RentalManager.cpp
    manager_system/JsonExport.cpp
    manager_system/Analytics.cpp
    manager_system/AuditLog.cpp
    manager_system/WaitlistEntry.cpp
    manager_system/RentalHistory.cpp
    manager_system/MonthlyReport.cpp)
target_include_directories(crs_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# The REST server uses Winsock on Windows.
if(WIN32)
    target_link_libraries(crs_core PUBLIC ws2_32)
endif()

# ---------------------------------------------------------------- app
add_executable(car_rental mainApp.cpp)
target_link_libraries(car_rental PRIVATE crs_core)
install(TARGETS car_rental RUNTIME DESTINATION bin)

# ---------------------------------------------------------------- tests
enable_testing()
add_executable(unit_tests tests/test_main.cpp tests/test_hardening.cpp)
target_link_libraries(unit_tests PRIVATE crs_core)
add_test(NAME unit_tests COMMAND unit_tests)

# ---------------------------------------------------------------- benchmarks
# Built by `cmake --build` but never run automatically — benchmarks are
# for humans (`make bench`), not for CI gating.
add_executable(bench_containers benchmarks/bench_containers.cpp)
target_include_directories(bench_containers PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
