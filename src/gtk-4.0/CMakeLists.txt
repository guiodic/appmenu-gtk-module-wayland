pkg_check_modules(GTK4_DEPS REQUIRED IMPORTED_TARGET
    gtk4-wayland dbusmenu-glib-0.4 wayland-client)
set(protocol_dir "${PROJECT_SOURCE_DIR}/wayland/generated")
add_library(appmenu4 MODULE probe.c export.c "${protocol_dir}/appmenu.c")
target_compile_features(appmenu4 PRIVATE c_std_11)
target_include_directories(appmenu4 PRIVATE "${protocol_dir}")
target_link_libraries(appmenu4 PRIVATE PkgConfig::GTK4_DEPS)
set_target_properties(appmenu4 PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/immodules")
set(GTK4_MODULE_ROOT "${CMAKE_INSTALL_LIBDIR}/appmenu-gtk4" CACHE STRING
    "Private GTK_PATH directory for GTK4")
install(TARGETS appmenu4 LIBRARY DESTINATION "${GTK4_MODULE_ROOT}/immodules")

if(BUILD_TESTS)
    set(test_dir "${PROJECT_SOURCE_DIR}/tests/gtk4")
    add_executable(appmenu4-demo "${test_dir}/demo.c")
    target_link_libraries(appmenu4-demo PRIVATE PkgConfig::GTK4_DEPS)
    find_program(GTK4_DBUS_RUN_SESSION dbus-run-session REQUIRED)
    add_test(NAME gtk4-dbus COMMAND "${GTK4_DBUS_RUN_SESSION}" -- sh
        "${test_dir}/check.sh" "${CMAKE_CURRENT_BINARY_DIR}" $<TARGET_FILE:appmenu4-demo>)
    set_tests_properties(gtk4-dbus PROPERTIES TIMEOUT 20)
endif()
