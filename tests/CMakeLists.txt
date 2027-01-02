# Headless unit tests for the GPU-independent logic of the component (issue #3):
# the scaling math, renderer-name matching and configuration resolution live in
# inline helpers under ogreqml/src (OverlayScaling.h, RendererSelection.h), so
# these executables link Qt only - no Ogre, no X11, no display, no GPU. They
# run under ctest in every CI build leg; the sonar leg runs them with gcov
# instrumentation and feeds the result to SonarCloud as coverage.

find_package(Qt6 REQUIRED COMPONENTS Test Gui Quick)

foreach(name IN ITEMS test_renderer_selection test_overlay_scaling test_hidpi_scaling test_sync_ack test_input_translation
             test_input_ownership test_direct_handover test_direct_fence_gate test_input_focus test_held_press_events
             test_scene_input_rules test_camera_move_rules test_smoke_rules
             test_backend_selection test_swapchain_log_filter test_primary_window_watch
             test_panel_material_rules test_overlay_naming test_target_registry
             test_host_pump_rules test_qml_source_resolution test_item_tree_lookup
             test_pixel_layout test_threaded_handover test_render_target_rules
             test_threaded_frame_slots test_threaded_frame_pump test_fused_readback)
    add_executable(${name} ${name}.cpp)
    set_target_properties(${name} PROPERTIES AUTOMOC ON)
    # The pure helpers are component-internal headers; tests include them from
    # the same tree (they are not part of the installed package). The demo-side
    # seams (SceneInputRules.h) live in demo/.
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../ogreqml/src
                                               ${CMAKE_CURRENT_SOURCE_DIR}/../demo)
    target_link_libraries(${name} PRIVATE Qt6::Test Qt6::Gui)
    if(name STREQUAL test_input_focus OR name STREQUAL test_item_tree_lookup)
        # The tests that need a real QQuickWindow/QQuickItem tree. The window
        # is never shown and QPA is forced offscreen by the test, so still no
        # display, no scene graph and no GPU - but Qt Quick itself has to link.
        target_link_libraries(${name} PRIVATE Qt6::Quick)
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${name} PRIVATE -Wall -Wextra)
    endif()
    if(OGREQML_COVERAGE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        # gcno/gcda next to the objects; gcovr turns them into Sonar's generic
        # coverage XML in the CI sonar leg.
        target_compile_options(${name} PRIVATE --coverage)
        target_link_options(${name} PRIVATE --coverage)
    endif()
    if(OGREQML_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        # The headless suites include the component's inline seams directly and
        # do not link ogreqml, so the sanitizer flags from the library target do
        # not reach them (issue #100).
        target_compile_options(${name} PRIVATE
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
            -g)
        target_link_options(${name} PRIVATE -fsanitize=address,undefined)
    endif()
    if(OGREQML_THREAD_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        # Same reason as the ASan/UBSan block above: these targets include the
        # inline seams directly and do not link ogreqml (issue #101).
        target_compile_options(${name} PRIVATE
            -fsanitize=thread
            -fno-omit-frame-pointer
            -g)
        target_link_options(${name} PRIVATE -fsanitize=thread)
    endif()
    add_test(NAME ${name} COMMAND ${name})
endforeach()

# One suite covers a demo class rather than a header-only seam: compile that one
# translation unit (Qt-only, no Ogre) straight into the test.
add_executable(test_input_mode_controls test_input_mode_controls.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../demo/InputModeControls.cpp)
set_target_properties(test_input_mode_controls PROPERTIES AUTOMOC ON)
target_include_directories(test_input_mode_controls PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../demo)
target_link_libraries(test_input_mode_controls PRIVATE Qt6::Test Qt6::Gui)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_input_mode_controls PRIVATE -Wall -Wextra)
endif()
if(OGREQML_COVERAGE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_input_mode_controls PRIVATE --coverage)
    target_link_options(test_input_mode_controls PRIVATE --coverage)
endif()
if(OGREQML_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_input_mode_controls PRIVATE
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
        -g)
    target_link_options(test_input_mode_controls PRIVATE -fsanitize=address,undefined)
endif()
if(OGREQML_THREAD_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_input_mode_controls PRIVATE
        -fsanitize=thread
        -fno-omit-frame-pointer
        -g)
    target_link_options(test_input_mode_controls PRIVATE -fsanitize=thread)
endif()
add_test(NAME test_input_mode_controls COMMAND test_input_mode_controls)

# The clang-tidy driver (issue #102) and the Sonar-parity gate (issue #101) are
# pure Python: they select first-party translation units from a compile database
# and filter diagnostics by path. Their tests use a fake clang-tidy (and a
# throwaway git repo), so they need no clang/Qt/Ogre toolchain.
# The nightly tracker script (issue #8) is POSIX sh around `gh`; its tests
# drive it against a fake gh, so they need no network access or token either.
# The script filters gh's JSON with jq, so jq is a real prerequisite: like the
# smoke matrix's xvfb-run gate (top-level CMakeLists.txt), the test is only
# registered when jq exists, with a status message instead of a silent gap.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME test_clang_tidy_check
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_clang_tidy_check.py)
    add_test(NAME test_sonar_parity_check
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_sonar_parity_check.py)
    find_program(OGREQML_JQ jq)
    if(OGREQML_JQ)
        add_test(NAME test_nightly_tracker
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_nightly_tracker.py)
    else()
        message(STATUS "ogreqml: jq was not found - test_nightly_tracker not registered")
    endif()
endif()
