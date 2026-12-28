pkg_check_modules(GTK4_DEPS REQUIRED IMPORTED_TARGET
    gtk4-wayland dbusmenu-glib-0.4 wayland-client)
set(protocol_dir "${PROJECT_SOURCE_DIR}/wayland/generated")
add_library(appmenu4 MODULE probe.c editing.c export.c icons.c registrar.c "${protocol_dir}/appmenu.c")
target_compile_features(appmenu4 PRIVATE c_std_11)
target_include_directories(appmenu4 PRIVATE "${protocol_dir}")
target_link_libraries(appmenu4 PRIVATE PkgConfig::GTK4_DEPS)
set_target_properties(appmenu4 PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/immodules")
set(GTK4_MODULE_ROOT "${CMAKE_INSTALL_LIBDIR}/appmenu-gtk4" CACHE STRING
    "Private GTK_PATH directory for GTK4")
pkg_get_variable(gtk4_abi gtk4 gtk_binary_version)
if(NOT "${gtk4_abi}" MATCHES "^[0-9]+[.][0-9]+[.][0-9]+$")
    message(FATAL_ERROR "Invalid GTK4 binary version (expected major.minor.micro)")
endif()
install(TARGETS appmenu4 LIBRARY DESTINATION "${GTK4_MODULE_ROOT}/${gtk4_abi}/immodules")
get_filename_component(gtk4_root "${GTK4_MODULE_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_INSTALL_PREFIX}")
include(PlasmaEnv.cmake)
configure_plasma_env("${gtk4_root}" appmenu-gtk4.sh)
option(GTK4_PLASMA_ENV "Install the Plasma Wayland startup script" OFF)
if(GTK4_PLASMA_ENV)
    set(GTK4_PLASMA_ENV_DIR "/etc/xdg/plasma-workspace/env" CACHE STRING "Plasma startup directory")
    # Resolve relative module paths after cmake --install --prefix takes effect.
    # DESTDIR is a staging directory and must stay out of the runtime path.
    string(CONFIGURE [=[
        include("@CMAKE_CURRENT_SOURCE_DIR@/PlasmaEnv.cmake")
        set(gtk4_abi "@gtk4_abi@")
        get_filename_component(root "@GTK4_MODULE_ROOT@" ABSOLUTE BASE_DIR "${CMAKE_INSTALL_PREFIX}")
        configure_plasma_env("${root}" "@CMAKE_CURRENT_BINARY_DIR@/install/appmenu-gtk4.sh")
    ]=] install_env @ONLY)
    install(CODE "${install_env}")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/install/appmenu-gtk4.sh" DESTINATION "${GTK4_PLASMA_ENV_DIR}")
endif()

if(BUILD_TESTS)
    set(test_dir "${PROJECT_SOURCE_DIR}/tests/gtk4")
    add_executable(appmenu4-demo "${test_dir}/demo.c")
    target_link_libraries(appmenu4-demo PRIVATE PkgConfig::GTK4_DEPS)
    find_program(GTK4_DBUS_RUN_SESSION dbus-run-session REQUIRED)
    add_test(NAME gtk4-dbus COMMAND "${GTK4_DBUS_RUN_SESSION}" -- sh
        "${test_dir}/check.sh" "${CMAKE_CURRENT_BINARY_DIR}" $<TARGET_FILE:appmenu4-demo>)
    set_tests_properties(gtk4-dbus PROPERTIES TIMEOUT 20)

    add_executable(appmenu4-lifecycle "${test_dir}/lifecycle.c")
    target_link_libraries(appmenu4-lifecycle PRIVATE PkgConfig::GTK4_DEPS)
    set(lifecycle_command "${GTK4_DBUS_RUN_SESSION}" --
        "${CMAKE_COMMAND}" -E env "GTK_PATH=${CMAKE_CURRENT_BINARY_DIR}"
        APPMENU4_HIDE=1 APPMENU4_DISABLE=0 G_DEBUG=fatal-criticals
        $<TARGET_FILE:appmenu4-lifecycle>)
    add_test(NAME gtk4-lifecycle COMMAND ${lifecycle_command})
    add_test(NAME gtk4-hiding COMMAND ${lifecycle_command} --hiding)
    set_tests_properties(gtk4-lifecycle gtk4-hiding PROPERTIES TIMEOUT 20)
    set_tests_properties(gtk4-hiding PROPERTIES SKIP_RETURN_CODE 77)

    pkg_check_modules(GTK4_GIO REQUIRED IMPORTED_TARGET gio-2.0)
    add_executable(appmenu4-registrar "${test_dir}/registrar.c")
    target_link_libraries(appmenu4-registrar PRIVATE PkgConfig::GTK4_GIO)
    add_test(NAME gtk4-registrar COMMAND "${GTK4_DBUS_RUN_SESSION}" -- $<TARGET_FILE:appmenu4-registrar>)
    set_tests_properties(gtk4-registrar PROPERTIES TIMEOUT 20)

    add_executable(appmenu4-export-state editing.c registrar.c "${test_dir}/export-state.c" "${protocol_dir}/appmenu.c")
    target_include_directories(appmenu4-export-state PRIVATE "${protocol_dir}")
    target_link_libraries(appmenu4-export-state PRIVATE PkgConfig::GTK4_DEPS)
    add_test(NAME gtk4-export-state COMMAND "${GTK4_DBUS_RUN_SESSION}" --
        "${CMAKE_COMMAND}" -E env APPMENU4_DISABLE=1 APPMENU4_HIDE=0 G_DEBUG=fatal-criticals
        $<TARGET_FILE:appmenu4-export-state>)
    set_tests_properties(gtk4-export-state PROPERTIES TIMEOUT 20)

    # Exercise the generated startup script without requiring an installation.
    set(gtk4_root "${CMAKE_CURRENT_BINARY_DIR}/session-test")
    file(MAKE_DIRECTORY "${gtk4_root}/${gtk4_abi}/immodules")
    file(TOUCH "${gtk4_root}/${gtk4_abi}/immodules/libappmenu4.so")
    configure_plasma_env("${gtk4_root}" session-test/env.sh)
    add_test(NAME gtk4-session COMMAND sh "${test_dir}/session.sh"
        "${gtk4_root}/env.sh" "${gtk4_root}")
endif()
