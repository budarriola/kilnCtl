# refuse_bench_only_image.cmake -- FATAL_ERROR when a SaftyFW build-info header
# says the image was built with any bench-only option (SAFTYFW_BENCH_ONLY_OPTIONS
# 1), or cannot be proven clean (header or marker missing). Included by KilnFW's
# App/drivers/CMakeLists.txt before it embeds the slot bins; exercised directly
# by firmware/SaftyFW/test/check_saftyfw_bench_marker.ps1 via `cmake -P`.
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
endfunction()

if(DEFINED CHECK_HEADER)
    kilnctl_refuse_bench_only_saftyfw("${CHECK_HEADER}")
endif()
