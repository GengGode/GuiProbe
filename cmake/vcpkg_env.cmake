# vcpkg 配置脚本，必须在 project() 之前 include。
#
# 所有 vcpkg 环境变量和 CMake 缓存变量都集中在 set_vcpkg_config 宏里。
# 下方代码只负责读取配置文件、计算宏里用到的变量，并在最后调用该宏。
#
# 项目根目录下的本地配置文件会覆盖同名环境变量：
#   .vcpkg-root
#   .vcpkg-target-triplet
#   .vcpkg-host-triplet
#   .vcpkg-binary-sources
#   .vcpkg-overlay-ports
#
# 未配置 VCPKG_ROOT 时直接跳过，不设置工具链也不请求安装依赖。
# 只需要 include 本脚本即可，不需要在 project() 之后调用其它函数。
#
# 注意：CMAKE_*、VCPKG_*、ENV{...} 是 CMake 和 vcpkg 规定的名字，
# 大小写和拼写必须保持原样，下面的自定义变量和函数使用小写蛇形命名。

# 集中设置所有 vcpkg 相关变量。
# 宏展开时使用文件下方计算出的 vcpkg_root、target_triplet 等变量。
macro(set_vcpkg_config)
    if(VCPKG_INSTALLED)
        set(VCPKG_MANIFEST_INSTALL OFF CACHE BOOL "跳过清单自动安装" FORCE)
    else()
        set(VCPKG_MANIFEST_INSTALL ON CACHE BOOL "配置时自动安装清单依赖" FORCE)
    endif()
    set(ENV{VCPKG_ROOT} "${vcpkg_root}")
    set(ENV{VCPKG_TARGET_TRIPLET} "${target_triplet}")
    set(ENV{VCPKG_HOST_TRIPLET} "${host_triplet}")
    set(ENV{VCPKG_BINARY_SOURCES} "${binary_sources}")
    set(ENV{VCPKG_OVERLAY_PORTS} "${overlay_ports}")
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE STRING "vcpkg 工具链文件" FORCE)
    set(VCPKG_APPLOCAL_DEPS ON CACHE BOOL "将依赖的 DLL 复制到可执行文件旁边")
    set(VCPKG_MANIFEST_MODE ON CACHE BOOL "使用 vcpkg 清单模式")
    set(VCPKG_MANIFEST_DIR "${manifest_dir}" CACHE PATH "存放 vcpkg.json 的目录")
    set(VCPKG_TARGET_TRIPLET "${target_triplet}" CACHE STRING "vcpkg 目标 triplet")
    set(VCPKG_HOST_TRIPLET "${host_triplet}" CACHE STRING "vcpkg 宿主 triplet")
    set(VCPKG_INSTALLED_DIR "${installed_dir}")
endmacro()

# 读取配置文件的第一行，并去掉首尾空白。
function(vcpkg_read_first_line config_path result_variable)
    set(line_content "")
    if(EXISTS "${config_path}")
        file(STRINGS "${config_path}" line_content LIMIT_COUNT 1)
        string(STRIP "${line_content}" line_content)
    endif()
    set(${result_variable} "${line_content}" PARENT_SCOPE)
endfunction()

# 计算 VCPKG_ROOT：优先读取项目根目录的 .vcpkg-root，其次使用环境变量。
vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-root" vcpkg_root)
if(NOT vcpkg_root)
    set(vcpkg_root "$ENV{VCPKG_ROOT}")
endif()
if(vcpkg_root STREQUAL "")
    message(STATUS "未配置 VCPKG_ROOT，跳过 vcpkg 设置")
    return()
endif()

# 计算目标 triplet：文件优先；其次环境变量；最后使用默认值。
vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-target-triplet" target_triplet)
if(NOT target_triplet)
    if(DEFINED ENV{VCPKG_TARGET_TRIPLET} AND NOT "$ENV{VCPKG_TARGET_TRIPLET}" STREQUAL "")
        set(target_triplet "$ENV{VCPKG_TARGET_TRIPLET}")
    else()
        set(target_triplet "x64-windows-static-md")
    endif()
endif()

# 计算宿主工具使用的 triplet，规则与目标 triplet 相同。
vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-host-triplet" host_triplet)
if(NOT host_triplet)
    if(DEFINED ENV{VCPKG_HOST_TRIPLET} AND NOT "$ENV{VCPKG_HOST_TRIPLET}" STREQUAL "")
        set(host_triplet "$ENV{VCPKG_HOST_TRIPLET}")
    else()
        set(host_triplet "x64-windows")
    endif()
endif()

# 计算二进制缓存源和 overlay ports：文件优先，其次环境变量。
set(binary_sources "$ENV{VCPKG_BINARY_SOURCES}")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-binary-sources")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-binary-sources" binary_sources)
    string(STRIP "${binary_sources}" binary_sources)
endif()
set(overlay_ports "$ENV{VCPKG_OVERLAY_PORTS}")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-overlay-ports")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-overlay-ports" overlay_ports)
    string(STRIP "${overlay_ports}" overlay_ports)
endif()

# 计算清单目录和安装目录。
if(DEFINED VCPKG_MANIFEST_DIR AND NOT "${VCPKG_MANIFEST_DIR}" STREQUAL "")
    set(manifest_dir "${VCPKG_MANIFEST_DIR}")
else()
    set(manifest_dir "${CMAKE_SOURCE_DIR}")
endif()
set(installed_dir "${CMAKE_BINARY_DIR}/vcpkg_installed")
set(manifest_file "${manifest_dir}/vcpkg.json")
set(install_status_file "${installed_dir}/vcpkg/status")
set(install_state_file "${CMAKE_BINARY_DIR}/vcpkg-installed-manifest.json")

if(EXISTS "${manifest_file}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest_file}")
endif()

# 判断能否跳过安装，和模板一样用 VCPKG_INSTALLED 表示“依赖已就绪”。
# 存在 .vcpkg-lock 时直接跳过；否则比较 vcpkg.json 与上次配置记录的内容。
set(VCPKG_INSTALLED OFF)
if(EXISTS "${installed_dir}")
    if(EXISTS "${CMAKE_SOURCE_DIR}/.vcpkg-lock")
        set(VCPKG_INSTALLED ON)
        message(STATUS "发现 .vcpkg-lock，跳过 vcpkg 安装")
    elseif(EXISTS "${install_state_file}"
           AND EXISTS "${install_status_file}"
           AND EXISTS "${manifest_file}"
           AND IS_DIRECTORY "${installed_dir}/${target_triplet}/share")
        file(READ "${manifest_file}" current_manifest)
        file(READ "${install_state_file}" recorded_manifest)
        if(current_manifest STREQUAL recorded_manifest)
            set(VCPKG_INSTALLED ON)
            message(STATUS "vcpkg 依赖未变化，跳过安装")
        endif()
    endif()
endif()

# 准备安装时先记录当前清单内容，下次配置再用安装状态和清单内容做延迟检测。
if(NOT VCPKG_INSTALLED AND EXISTS "${manifest_file}")
    file(READ "${manifest_file}" current_manifest)
    file(WRITE "${install_state_file}" "${current_manifest}")
endif()

# 所有值计算完毕后，调用文件开头定义的宏完成设置。
set_vcpkg_config()

