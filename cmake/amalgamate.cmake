# 将入口头文件及其引用的本地头文件合并为单个自包含头文件。
#
# 用法：
#   cmake -Damalgamate_entry=<入口头文件>
#         -Damalgamate_output=<输出头文件>
#         [-Damalgamate_root=<头文件根目录>]
#         -P cmake/amalgamate.cmake
#
# 相对路径基于当前工作目录解析。只有位于 amalgamate_root（默认为入口文件所在
# 目录）内的相对引号包含会被展开，每个文件只合并一次；系统与第三方包含保持
# 原样。源文件中的 #pragma once 会被移除，并在输出文件顶部写入一个。
#
# 脚本按整文件内容处理，不把代码行拆成 CMake 列表，避免分号、方括号或反斜杠
# 被 CMake 的列表处理改写。

if(NOT DEFINED amalgamate_entry OR "${amalgamate_entry}" STREQUAL "")
    message(FATAL_ERROR "未设置 amalgamate_entry")
endif()
if(NOT DEFINED amalgamate_output OR "${amalgamate_output}" STREQUAL "")
    message(FATAL_ERROR "未设置 amalgamate_output")
endif()

file(REAL_PATH "${amalgamate_entry}" entry_path)
if(NOT EXISTS "${entry_path}")
    message(FATAL_ERROR "未找到入口头文件：${amalgamate_entry}")
endif()

get_filename_component(output_path "${amalgamate_output}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
if(output_path STREQUAL entry_path)
    message(FATAL_ERROR "输出路径不能与入口头文件相同")
endif()

if(DEFINED amalgamate_root AND NOT "${amalgamate_root}" STREQUAL "")
    file(REAL_PATH "${amalgamate_root}" root_path)
    if(NOT IS_DIRECTORY "${root_path}")
        message(FATAL_ERROR "未找到头文件根目录：${amalgamate_root}")
    endif()
else()
    get_filename_component(root_path "${entry_path}" DIRECTORY)
endif()

string(TOLOWER "${root_path}" root_prefix)
string(REGEX REPLACE "/+$" "" root_prefix "${root_prefix}")
set(root_prefix "${root_prefix}/")

function(amalgamate_expand header_file out_var)
    get_property(emitted GLOBAL PROPERTY amalgamate_emitted)
    list(FIND emitted "${header_file}" emitted_index)
    if(NOT emitted_index EQUAL -1)
        set(${out_var} "" PARENT_SCOPE)
        return()
    endif()

    get_property(stack GLOBAL PROPERTY amalgamate_stack)
    list(FIND stack "${header_file}" stack_index)
    if(NOT stack_index EQUAL -1)
        message(FATAL_ERROR "检测到循环包含：${stack} -> ${header_file}")
    endif()
    set_property(GLOBAL APPEND PROPERTY amalgamate_stack "${header_file}")

    file(READ "${header_file}" content ENCODING UTF-8)
    string(REPLACE "\r\n" "\n" content "${content}")
    string(REPLACE "\r" "\n" content "${content}")
    string(REGEX REPLACE "(^|\n)[ \t]*#[ \t]*pragma[ \t]+once[ \t]*(\n|$)" "\\1" content "${content}")

    get_filename_component(directory "${header_file}" DIRECTORY)
    string(REGEX MATCHALL "#[ \t]*include[ \t]*\"[^\"]+\"" directives "${content}")
    foreach(directive IN LISTS directives)
        if(directive MATCHES "\"([^\"]+)\"")
            set(include_path "${CMAKE_MATCH_1}")
        else()
            continue()
        endif()
        cmake_path(ABSOLUTE_PATH include_path BASE_DIRECTORY "${directory}" NORMALIZE OUTPUT_VARIABLE candidate)
        string(TOLOWER "${candidate}" candidate_lower)
        string(FIND "${candidate_lower}" "${root_prefix}" root_position)
        if(NOT root_position EQUAL 0)
            continue()
        endif()
        if(NOT EXISTS "${candidate}")
            message(FATAL_ERROR "${header_file}：未找到内部包含文件 ${include_path}")
        endif()
        amalgamate_expand("${candidate}" child)

        # 只替换当前这一处，使同一文件被重复包含时仍能正确跳过已合并的内容。
        string(FIND "${content}" "${directive}" position)
        if(position EQUAL -1)
            continue()
        endif()
        string(LENGTH "${directive}" directive_length)
        string(SUBSTRING "${content}" 0 ${position} before)
        math(EXPR after_position "${position} + ${directive_length}")
        string(SUBSTRING "${content}" ${after_position} -1 after)
        set(content "${before}${child}${after}")
    endforeach()

    set_property(GLOBAL APPEND PROPERTY amalgamate_emitted "${header_file}")
    get_property(current_stack GLOBAL PROPERTY amalgamate_stack)
    list(REMOVE_ITEM current_stack "${header_file}")
    set_property(GLOBAL PROPERTY amalgamate_stack "${current_stack}")
    set(${out_var} "${content}" PARENT_SCOPE)
endfunction()

set_property(GLOBAL PROPERTY amalgamate_emitted "")
set_property(GLOBAL PROPERTY amalgamate_stack "")
amalgamate_expand("${entry_path}" generated_body)

string(CONCAT generated
    "// 由 cmake/amalgamate.cmake 生成，请勿直接修改。\n"
    "// 修改源头的头文件后重新生成。\n"
    "\n"
    "#pragma once\n"
    "\n"
    "${generated_body}")
string(REGEX REPLACE "\n+$" "\n" generated "${generated}")

get_filename_component(output_directory "${output_path}" DIRECTORY)
file(MAKE_DIRECTORY "${output_directory}")
file(WRITE "${output_path}" "${generated}")

get_property(merged_files GLOBAL PROPERTY amalgamate_emitted)
list(LENGTH merged_files merged_count)
message(STATUS "已生成 ${output_path}（合并 ${merged_count} 个文件）")

