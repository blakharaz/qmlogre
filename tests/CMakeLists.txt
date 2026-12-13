# Headless unit tests for the GPU-independent logic of the component (issue #3):
# the scaling math, renderer-name matching and configuration resolution live in
# inline helpers under ogreqml/src (OverlayScaling.h, RendererSelection.h), so
# these executables link Qt only - no Ogre, no X11, no display, no GPU. They
# run under ctest in every CI build leg; the sonar leg runs them with gcov
# instrumentation and feeds the result to SonarCloud as coverage.

find_package(Qt6 REQUIRED COMPONENTS Test Gui Quick)

foreach(name IN ITEMS test_renderer_selection test_overlay_scaling test_sync_ack test_input_translation
             test_input_ownership test_direct_handover test_input_focus
             test_held_press_events)
    add_executable(${name} ${name}.cpp)
    set_target_properties(${name} PROPERTIES AUTOMOC ON)
    # The pure helpers are component-internal headers; tests include them from
    # the same tree (they are not part of the installed package).
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../ogreqml/src)
    target_link_libraries(${name} PRIVATE Qt6::Test Qt6::Gui)
    if(name STREQUAL test_input_focus)
        # The one test that needs a real QQuickWindow (InputFocus.h). The
        # window is never shown and QPA is forced offscreen by the test, so
        # still no display, no scene graph and no GPU - but Qt Quick itself
        # has to link.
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
    add_test(NAME ${name} COMMAND ${name})
endforeach()
