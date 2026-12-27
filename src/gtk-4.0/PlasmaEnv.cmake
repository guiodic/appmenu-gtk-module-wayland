function(configure_plasma_env root output)
    string(REPLACE "'" "'\"'\"'" gtk4_root "${root}")
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/appmenu-gtk4.sh.in" "${output}" @ONLY)
endfunction()
