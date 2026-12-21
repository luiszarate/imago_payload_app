add_executable(imago_core_tests
    test_main.cpp
    test_util.cpp
    test_rtp.cpp
    test_rtsp.cpp
    test_orus.cpp
    test_command_manager.cpp
    test_session.cpp
    test_video.cpp
    test_head_tracking.cpp
    test_fine_aim.cpp
    test_gimbal_mode.cpp
    test_radio_link.cpp
)
target_include_directories(imago_core_tests PRIVATE ../src)
target_include_directories(imago_core_tests SYSTEM PRIVATE ../third_party/doctest)
# doctest forward-declares std::basic_ostream, which newer MSVC STLs reject.
target_compile_definitions(imago_core_tests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)
target_link_libraries(imago_core_tests PRIVATE imago_core imago_mavlink orus_sim_lib)
imago_set_warnings(imago_core_tests)

# The head tracking cases drive a simulated gimbal for tens of seconds: on their own, so the
# rest keeps its limit (the macOS runner passed 120 s with both together, 2026-11-10). The
# video cases wait out holds, fallbacks and reconnections of several seconds each: on their
# own too, since the two NAT cases took the Windows runner past 120 s (2026-11-13).
add_test(NAME imago_core_tests COMMAND imago_core_tests "--test-case-exclude=*head*"
         "--source-file-exclude=*test_video*")
set_tests_properties(imago_core_tests PROPERTIES TIMEOUT 120)
add_test(NAME imago_head_tracking_tests COMMAND imago_core_tests "--test-case=*head*")
set_tests_properties(imago_head_tracking_tests PROPERTIES TIMEOUT 180)
add_test(NAME imago_video_tests COMMAND imago_core_tests "--source-file=*test_video*")
set_tests_properties(imago_video_tests PROPERTIES TIMEOUT 180)
