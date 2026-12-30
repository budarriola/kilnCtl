# refuse_bench_only_image.cmake -- FATAL_ERROR when a SaftyFW build-info header
# says the image was built with any bench-only option (SAFTYFW_BENCH_ONLY_OPTIONS
# 1), or cannot be proven clean (header or marker missing), or when a slot .bin
# itself contains the bench marker string (L-2: the image, not just the header,
# carries the proof). Run at BUILD time by KilnFW's App/drivers/CMakeLists.txt
# (add_custom_command, writes STAMP); exercised directly by
# firmware/SaftyFW/test/check_saftyfw_bench_marker.ps1 via `cmake -P`.
function(kilnctl_refuse_bench_only_saftyfw header)
    if(NOT EXISTS "${header}")
        message(FATAL_ERROR "bench-only guard: missing ${header} next to the SaftyFW slot bins -- "
                             "cannot prove the embedded image has no bench-only options; rebuild SaftyFW.")
    endif()
    file(STRINGS "${header}" flag_line REGEX "^#define SAFTYFW_BENCH_ONLY_OPTIONS ")
    file(STRINGS "${header}" names_line REGEX "^#define SAFTYFW_BENCH_ONLY_OPTION_NAMES ")
    if(NOT flag_line MATCHES "SAFTYFW_BENCH_ONLY_OPTIONS 0$")
        message(FATAL_ERROR "bench-only guard: the SaftyFW build is BENCH-ONLY or unverifiable "
                             "(${flag_line} / ${names_line} in ${header}). Reconfigure SaftyFW with "
                             "SAFTYFW_THERMO_ASSUME_DRDY, SAFTYFW_HONOR_SIM_PLANT and SAFTYFW_ENABLE_USB_STDIO "
                             "OFF and rebuild before building/embedding it in KilnFW.")
    endif()
    # L-2: scan each image for the marker the bench builds compile in.
    string(HEX "KILNCTL_BENCH_ONLY_IMAGE" _marker_hex)
    foreach(bin ${ARGN})
        if(NOT EXISTS "${bin}")
            message(FATAL_ERROR "bench-only guard: missing image ${bin}; cannot prove it is not bench-only.")
        endif()
        file(READ "${bin}" _hex HEX)
        string(FIND "${_hex}" "${_marker_hex}" _pos)
        if(NOT _pos EQUAL -1)
            message(FATAL_ERROR "bench-only guard: ${bin} contains the bench-only image marker; "
                                 "rebuild SaftyFW with every bench option OFF.")
        endif()
    endforeach()
endfunction()

if(DEFINED CHECK_HEADER)
    set(_bins "")
    if(DEFINED CHECK_BINS)
        string(REPLACE "|" ";" _bins "${CHECK_BINS}")
    endif()
    kilnctl_refuse_bench_only_saftyfw("${CHECK_HEADER}" ${_bins})
    if(DEFINED STAMP)
        file(WRITE "${STAMP}" "ok\n")
    endif()
endif()
