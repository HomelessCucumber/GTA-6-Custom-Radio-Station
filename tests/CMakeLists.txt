# Windows-only checks for code that needs Windows (Media Foundation): built and run by CI.
cmake_minimum_required(VERSION 3.20)
project(gta6cr_tests CXX)
add_executable(gta6cr_tests mf_test.cpp ../src/mf_audio.cpp ../src/loudness.cpp ../src/tags.cpp)
target_compile_features(gta6cr_tests PRIVATE cxx_std_20)
target_compile_definitions(gta6cr_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_link_libraries(gta6cr_tests PRIVATE mfplat mfreadwrite mfuuid ole32)
