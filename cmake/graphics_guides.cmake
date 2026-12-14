function(rrxx_guides target native)
    set(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/graphics")
    set(dxc "${native}/third_party/XenosRecomp/thirdparty/dxc-bin/bin/x64/dxc.exe")
    set(header "${CMAKE_CURRENT_BINARY_DIR}/rrxx_depth.h")
    add_custom_command(OUTPUT "${header}"
        COMMAND "${dxc}" -T cs_6_0 -E Depth -O3 -WX -Fh "${header}" -Vn rrxx_depth "${root}/guides.hlsl"
        DEPENDS "${root}/guides.hlsl" VERBATIM)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_sources(${target} PRIVATE "${root}/guides.cpp" "${header}")
endfunction()
