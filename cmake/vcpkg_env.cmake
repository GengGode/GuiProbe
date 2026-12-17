# vcpkg 配置脚本，必须在 project() 之前 include。
#
# 项目根目录下的本地配置文件会覆盖同名环境变量：
#   .vcpkg-root
#   .vcpkg-target-triplet
#   .vcpkg-host-triplet
#   .vcpkg-binary-sources
#   .vcpkg-overlay-ports
#
# 如果既没有 .vcpkg-root 也没有环境变量 VCPKG_ROOT，本脚本不做任何事：
# 不选择工具链，也不请求安装依赖。
# 在 project() 和所有 find_package() 成功之后调用 vcpkg_record_dependencies()，
# 下次配置时如果 vcpkg.json 没有变化，就可以跳过 vcpkg install。
#
# 注意：CMAKE_*、VCPKG_*、ENV{...} 是 CMake 和 vcpkg 规定的名字，
# 大小写和拼写必须保持原样，下面的自定义变量和函数使用小写蛇形命名。

set(vcpkg_active OFF)

# 读取配置文件的第一行，并去掉首尾空白。
function(vcpkg_read_first_line config_path result_variable)
    set(line_content "")
    if(EXISTS "${config_path}")
        file(STRINGS "${config_path}" line_content LIMIT_COUNT 1)
        string(STRIP "${line_content}" line_content)
    endif()
    set(${result_variable} "${line_content}" PARENT_SCOPE)
endfunction()

# 优先读取项目根目录的 .vcpkg-root，其次使用环境变量。
vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-root" local_vcpkg_root)
if(local_vcpkg_root)
    set(ENV{VCPKG_ROOT} "${local_vcpkg_root}")
    message(STATUS "VCPKG_ROOT 来自 .vcpkg-root：${local_vcpkg_root}")
elseif(DEFINED ENV{VCPKG_ROOT} AND NOT "$ENV{VCPKG_ROOT}" STREQUAL "")
    message(STATUS "VCPKG_ROOT 来自环境变量：$ENV{VCPKG_ROOT}")
else()
    message(STATUS "未配置 VCPKG_ROOT，跳过 vcpkg 设置")
endif()

if(local_vcpkg_root OR (DEFINED ENV{VCPKG_ROOT} AND NOT "$ENV{VCPKG_ROOT}" STREQUAL ""))
    set(vcpkg_active ON)

    # 目标依赖使用的 triplet；未指定时默认使用静态库加动态运行库的版本。
    vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-target-triplet" target_triplet_from_file)
    if(target_triplet_from_file)
        set(ENV{VCPKG_TARGET_TRIPLET} "${target_triplet_from_file}")
    elseif(NOT DEFINED ENV{VCPKG_TARGET_TRIPLET} OR "$ENV{VCPKG_TARGET_TRIPLET}" STREQUAL "")
        set(ENV{VCPKG_TARGET_TRIPLET} "x64-windows-static-md")
    endif()

    # 构建期宿主工具使用的 triplet；与最终依赖的静态/动态无关。
    vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-host-triplet" host_triplet_from_file)
    if(host_triplet_from_file)
        set(ENV{VCPKG_HOST_TRIPLET} "${host_triplet_from_file}")
    elseif(NOT DEFINED ENV{VCPKG_HOST_TRIPLET} OR "$ENV{VCPKG_HOST_TRIPLET}" STREQUAL "")
        set(ENV{VCPKG_HOST_TRIPLET} "x64-windows")
    endif()

    # 二进制缓存源和 overlay ports 也支持写在项目根目录的文本文件里。
    foreach(pair IN ITEMS "VCPKG_BINARY_SOURCES;.vcpkg-binary-sources" "VCPKG_OVERLAY_PORTS;.vcpkg-overlay-ports")
        list(GET pair 0 var_name)
        list(GET pair 1 file_name)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${file_name}")
            file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${file_name}" file_content)
            string(STRIP "${file_content}" file_content)
            set(ENV{${var_name}} "${file_content}")
        endif()
    endforeach()

    # CMake 只接受一个 CMAKE_TOOLCHAIN_FILE，不能直接追加多个文件。
    # 如果已经指定了外部工具链，就把它交给 vcpkg 的链式加载机制，让两个工具链都生效。
    file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" vcpkg_toolchain_file)
    if(NOT EXISTS "${vcpkg_toolchain_file}")
        message(FATAL_ERROR "找不到 vcpkg 工具链文件：${vcpkg_toolchain_file}")
    endif()

    if(NOT CMAKE_TOOLCHAIN_FILE AND DEFINED ENV{CMAKE_TOOLCHAIN_FILE} AND NOT "$ENV{CMAKE_TOOLCHAIN_FILE}" STREQUAL "")
        set(CMAKE_TOOLCHAIN_FILE "$ENV{CMAKE_TOOLCHAIN_FILE}" CACHE FILEPATH "外部工具链文件")
    endif()

    if(CMAKE_TOOLCHAIN_FILE)
        file(TO_CMAKE_PATH "${CMAKE_TOOLCHAIN_FILE}" selected_toolchain_file)
        # 如果指定的本来就是 vcpkg 工具链，就不需要再链式加载。
        if(NOT selected_toolchain_file STREQUAL vcpkg_toolchain_file)
            if(NOT DEFINED VCPKG_CHAINLOAD_TOOLCHAIN_FILE OR VCPKG_CHAINLOAD_TOOLCHAIN_FILE STREQUAL "")
                set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "${CMAKE_TOOLCHAIN_FILE}" CACHE FILEPATH "与 vcpkg 一起加载的外部工具链")
            endif()
            set(CMAKE_TOOLCHAIN_FILE "${vcpkg_toolchain_file}" CACHE FILEPATH "vcpkg 工具链文件" FORCE)
        endif()
    else()
        set(CMAKE_TOOLCHAIN_FILE "${vcpkg_toolchain_file}" CACHE FILEPATH "vcpkg 工具链文件")
    endif()

    # 以下 VCPKG_* 变量名由 vcpkg 工具链约定，必须保持大写。
    set(VCPKG_MANIFEST_MODE ON CACHE BOOL "使用 vcpkg 清单模式" FORCE)
    set(VCPKG_APPLOCAL_DEPS ON CACHE BOOL "将依赖的 DLL 复制到可执行文件旁边" FORCE)
    set(VCPKG_INSTALLED_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed" CACHE PATH "vcpkg 依赖安装目录" FORCE)
    set(VCPKG_TARGET_TRIPLET "$ENV{VCPKG_TARGET_TRIPLET}" CACHE STRING "vcpkg 目标 triplet" FORCE)
    set(VCPKG_HOST_TRIPLET "$ENV{VCPKG_HOST_TRIPLET}" CACHE STRING "vcpkg 宿主 triplet" FORCE)
    set(VCPKG_MANIFEST_DIR "${CMAKE_SOURCE_DIR}" CACHE PATH "存放 vcpkg.json 的目录")

    set(manifest_file "${VCPKG_MANIFEST_DIR}/vcpkg.json")
    set(install_status_file "${VCPKG_INSTALLED_DIR}/vcpkg/status")
    # 安装成功后保存一份 vcpkg.json 的副本，用来判断下次配置是否还要安装。
    set(install_state_file "${CMAKE_BINARY_DIR}/vcpkg-installed-manifest.json")
    if(EXISTS "${manifest_file}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest_file}")
    endif()

    # 如果已安装的目录存在，并且 vcpkg.json 的内容与上次成功安装后记录的一致，
    # 就不再调用 vcpkg install。overlay 内容不参与比较，修改 overlay 后需要删除
    # 构建目录来重新安装。
    set(vcpkg_install ON)
    if(EXISTS "${install_state_file}"
       AND EXISTS "${install_status_file}"
       AND EXISTS "${manifest_file}"
       AND IS_DIRECTORY "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
        file(READ "${manifest_file}" current_manifest)
        file(READ "${install_state_file}" recorded_manifest)
        if(current_manifest STREQUAL recorded_manifest)
            set(vcpkg_install OFF)
            message(STATUS "vcpkg 依赖未变化，跳过安装")
        endif()
    endif()
    set(VCPKG_MANIFEST_INSTALL "${vcpkg_install}" CACHE BOOL "配置时自动安装清单依赖" FORCE)
    if(vcpkg_install)
        file(REMOVE "${install_state_file}")
    endif()
endif()

# 在 project() 和所有 find_package() 成功之后调用。
function(vcpkg_record_dependencies)
    if(NOT vcpkg_active)
        return()
    endif()
    if(vcpkg_install AND EXISTS "${manifest_file}" AND EXISTS "${install_status_file}")
        file(READ "${manifest_file}" current_manifest)
        file(WRITE "${install_state_file}" "${current_manifest}")
        message(STATUS "已记录 vcpkg 依赖安装状态：${install_state_file}")
    endif()
endfunction()
