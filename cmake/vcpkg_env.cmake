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
# 只需要 include 本脚本即可，不需要在 project() 之后调用其它函数。
# 本次配置需要安装依赖时，会先把当前 vcpkg.json 的内容记录到构建目录；
# 下次配置时如果已安装状态存在且 vcpkg.json 没有变化，就跳过 vcpkg install。
#
# 注意：CMAKE_*、VCPKG_*、ENV{...} 是 CMake 和 vcpkg 规定的名字，
# 大小写和拼写必须保持原样，下面的自定义变量和函数使用小写蛇形命名。

# 读取配置文件的第一行，并去掉首尾空白。
function(vcpkg_read_first_line config_path result_variable)
    set(line_content "")
    if(EXISTS "${config_path}")
        file(STRINGS "${config_path}" line_content LIMIT_COUNT 1)
        string(STRIP "${line_content}" line_content)
    endif()
    set(${result_variable} "${line_content}" PARENT_SCOPE)
endfunction()

# 计算 VCPKG_ROOT：优先读取项目根目录，其次使用环境变量。
vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-root" local_vcpkg_root)
if(local_vcpkg_root)
    set(vcpkg_root "${local_vcpkg_root}")
    message(STATUS "VCPKG_ROOT 来自 .vcpkg-root：${vcpkg_root}")
elseif(DEFINED ENV{VCPKG_ROOT} AND NOT "$ENV{VCPKG_ROOT}" STREQUAL "")
    set(vcpkg_root "$ENV{VCPKG_ROOT}")
    message(STATUS "VCPKG_ROOT 来自环境变量：${vcpkg_root}")
else()
    set(vcpkg_root "")
endif()

if(vcpkg_root STREQUAL "")
    message(STATUS "未配置 VCPKG_ROOT，跳过 vcpkg 设置")
else()
    # 计算目标 triplet：文件优先，其次环境变量，最后使用默认值。
    vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-target-triplet" target_triplet_from_file)
    if(target_triplet_from_file)
        set(target_triplet "${target_triplet_from_file}")
    elseif(DEFINED ENV{VCPKG_TARGET_TRIPLET} AND NOT "$ENV{VCPKG_TARGET_TRIPLET}" STREQUAL "")
        set(target_triplet "$ENV{VCPKG_TARGET_TRIPLET}")
    else()
        set(target_triplet "x64-windows-static-md")
    endif()

    # 计算构建期宿主工具使用的 triplet，规则与目标 triplet 相同。
    vcpkg_read_first_line("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-host-triplet" host_triplet_from_file)
    if(host_triplet_from_file)
        set(host_triplet "${host_triplet_from_file}")
    elseif(DEFINED ENV{VCPKG_HOST_TRIPLET} AND NOT "$ENV{VCPKG_HOST_TRIPLET}" STREQUAL "")
        set(host_triplet "$ENV{VCPKG_HOST_TRIPLET}")
    else()
        set(host_triplet "x64-windows")
    endif()

    # 计算二进制缓存源：文件优先，其次环境变量。
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-binary-sources")
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-binary-sources" binary_sources)
        string(STRIP "${binary_sources}" binary_sources)
    elseif(DEFINED ENV{VCPKG_BINARY_SOURCES})
        set(binary_sources "$ENV{VCPKG_BINARY_SOURCES}")
    else()
        set(binary_sources "")
    endif()

    # 计算 overlay ports：文件优先，其次环境变量。
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-overlay-ports")
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-overlay-ports" overlay_ports)
        string(STRIP "${overlay_ports}" overlay_ports)
    elseif(DEFINED ENV{VCPKG_OVERLAY_PORTS})
        set(overlay_ports "$ENV{VCPKG_OVERLAY_PORTS}")
    else()
        set(overlay_ports "")
    endif()

    # 计算清单所在目录：允许通过 VCPKG_MANIFEST_DIR 指定其它位置。
    if(DEFINED VCPKG_MANIFEST_DIR AND NOT "${VCPKG_MANIFEST_DIR}" STREQUAL "")
        set(manifest_dir "${VCPKG_MANIFEST_DIR}")
    else()
        set(manifest_dir "${CMAKE_SOURCE_DIR}")
    endif()

    set(installed_dir "${CMAKE_BINARY_DIR}/vcpkg_installed")
    set(manifest_file "${manifest_dir}/vcpkg.json")
    set(install_status_file "${installed_dir}/vcpkg/status")
    # 记录 vcpkg.json 的副本，用来判断下次配置是否还需要安装。
    set(install_state_file "${CMAKE_BINARY_DIR}/vcpkg-installed-manifest.json")

    if(EXISTS "${manifest_file}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest_file}")
    endif()

    # 已安装目录存在，并且 vcpkg.json 与上次配置记录的内容一致时，跳过安装。
    # 清单是在准备安装时记录的，安装是否完成要到下次配置时通过已安装状态和
    # triplet 目录来判断，属于延迟检测。overlay 内容不参与比较，修改后需要
    # 删除构建目录来重新安装。
    set(vcpkg_install ON)
    if(EXISTS "${install_state_file}"
       AND EXISTS "${install_status_file}"
       AND EXISTS "${manifest_file}"
       AND IS_DIRECTORY "${installed_dir}/${target_triplet}/share")
        file(READ "${manifest_file}" current_manifest)
        file(READ "${install_state_file}" recorded_manifest)
        if(current_manifest STREQUAL recorded_manifest)
            set(vcpkg_install OFF)
            message(STATUS "vcpkg 依赖未变化，跳过安装")
        endif()
    endif()

    if(vcpkg_install)
        file(REMOVE "${install_state_file}")
        if(EXISTS "${manifest_file}")
            file(READ "${manifest_file}" current_manifest)
            file(WRITE "${install_state_file}" "${current_manifest}")
        endif()
    endif()

    # 集中设置环境变量和 CMake 缓存变量。
    set(ENV{VCPKG_ROOT} "${vcpkg_root}")
    set(ENV{VCPKG_TARGET_TRIPLET} "${target_triplet}")
    set(ENV{VCPKG_HOST_TRIPLET} "${host_triplet}")
    set(ENV{VCPKG_BINARY_SOURCES} "${binary_sources}")
    set(ENV{VCPKG_OVERLAY_PORTS} "${overlay_ports}")
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE STRING "vcpkg 工具链文件" FORCE)
    set(VCPKG_MANIFEST_MODE ON CACHE BOOL "使用 vcpkg 清单模式" FORCE)
    set(VCPKG_APPLOCAL_DEPS ON CACHE BOOL "将依赖的 DLL 复制到可执行文件旁边" FORCE)
    set(VCPKG_INSTALLED_DIR "${installed_dir}" CACHE PATH "vcpkg 依赖安装目录" FORCE)
    set(VCPKG_TARGET_TRIPLET "${target_triplet}" CACHE STRING "vcpkg 目标 triplet" FORCE)
    set(VCPKG_HOST_TRIPLET "${host_triplet}" CACHE STRING "vcpkg 宿主 triplet" FORCE)
    set(VCPKG_MANIFEST_DIR "${manifest_dir}" CACHE PATH "存放 vcpkg.json 的目录")
    set(VCPKG_MANIFEST_INSTALL "${vcpkg_install}" CACHE BOOL "配置时自动安装清单依赖" FORCE)
endif()

