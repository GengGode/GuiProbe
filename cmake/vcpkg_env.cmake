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
# 在 project() 和所有 find_package() 成功之后调用 vcpkgRecordDependencies()，
# 下次配置时如果 vcpkg.json 没有变化，就可以跳过 vcpkg install。
#
# 注意：CMAKE_*、VCPKG_*、ENV{...} 是 CMake 和 vcpkg 规定的名字，
# 大小写和拼写必须保持原样，下面的自定义变量和函数使用小驼峰命名。

set(vcpkgActive OFF)

# 读取配置文件的第一行，并去掉首尾空白。
function(vcpkgReadFirstLine configPath resultVariable)
    set(lineContent "")
    if(EXISTS "${configPath}")
        file(STRINGS "${configPath}" lineContent LIMIT_COUNT 1)
        string(STRIP "${lineContent}" lineContent)
    endif()
    set(${resultVariable} "${lineContent}" PARENT_SCOPE)
endfunction()

# 优先读取项目根目录的 .vcpkg-root，其次使用环境变量。
vcpkgReadFirstLine("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-root" localVcpkgRoot)
if(localVcpkgRoot)
    set(ENV{VCPKG_ROOT} "${localVcpkgRoot}")
    message(STATUS "VCPKG_ROOT 来自 .vcpkg-root：${localVcpkgRoot}")
elseif(DEFINED ENV{VCPKG_ROOT} AND NOT "$ENV{VCPKG_ROOT}" STREQUAL "")
    message(STATUS "VCPKG_ROOT 来自环境变量：$ENV{VCPKG_ROOT}")
else()
    message(STATUS "未配置 VCPKG_ROOT，跳过 vcpkg 设置")
endif()

if(localVcpkgRoot OR (DEFINED ENV{VCPKG_ROOT} AND NOT "$ENV{VCPKG_ROOT}" STREQUAL ""))
    set(vcpkgActive ON)

    # 目标依赖使用的 triplet；未指定时默认使用静态库加动态运行库的版本。
    vcpkgReadFirstLine("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-target-triplet" targetTripletFromFile)
    if(targetTripletFromFile)
        set(ENV{VCPKG_TARGET_TRIPLET} "${targetTripletFromFile}")
    elseif(NOT DEFINED ENV{VCPKG_TARGET_TRIPLET} OR "$ENV{VCPKG_TARGET_TRIPLET}" STREQUAL "")
        set(ENV{VCPKG_TARGET_TRIPLET} "x64-windows-static-md")
    endif()

    # 构建期宿主工具使用的 triplet；与最终依赖的静态/动态无关。
    vcpkgReadFirstLine("${CMAKE_CURRENT_SOURCE_DIR}/.vcpkg-host-triplet" hostTripletFromFile)
    if(hostTripletFromFile)
        set(ENV{VCPKG_HOST_TRIPLET} "${hostTripletFromFile}")
    elseif(NOT DEFINED ENV{VCPKG_HOST_TRIPLET} OR "$ENV{VCPKG_HOST_TRIPLET}" STREQUAL "")
        set(ENV{VCPKG_HOST_TRIPLET} "x64-windows")
    endif()

    # 二进制缓存源和 overlay ports 也支持写在项目根目录的文本文件里。
    foreach(pair IN ITEMS "VCPKG_BINARY_SOURCES;.vcpkg-binary-sources" "VCPKG_OVERLAY_PORTS;.vcpkg-overlay-ports")
        list(GET pair 0 varName)
        list(GET pair 1 fileName)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${fileName}")
            file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${fileName}" fileContent)
            string(STRIP "${fileContent}" fileContent)
            set(ENV{${varName}} "${fileContent}")
        endif()
    endforeach()

    # 优先保留外部指定的工具链，只有没有指定时才使用 vcpkg 的工具链。
    if(NOT CMAKE_TOOLCHAIN_FILE)
        if(DEFINED ENV{CMAKE_TOOLCHAIN_FILE} AND NOT "$ENV{CMAKE_TOOLCHAIN_FILE}" STREQUAL "")
            set(CMAKE_TOOLCHAIN_FILE "$ENV{CMAKE_TOOLCHAIN_FILE}" CACHE FILEPATH "外部工具链文件")
        else()
            file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" vcpkgToolchainFile)
            if(NOT EXISTS "${vcpkgToolchainFile}")
                message(FATAL_ERROR "找不到 vcpkg 工具链文件：${vcpkgToolchainFile}")
            endif()
            set(CMAKE_TOOLCHAIN_FILE "${vcpkgToolchainFile}" CACHE FILEPATH "vcpkg 工具链文件")
        endif()
    endif()

    # 以下 VCPKG_* 变量名由 vcpkg 工具链约定，必须保持大写。
    set(VCPKG_MANIFEST_MODE ON CACHE BOOL "使用 vcpkg 清单模式" FORCE)
    set(VCPKG_APPLOCAL_DEPS ON CACHE BOOL "将依赖的 DLL 复制到可执行文件旁边" FORCE)
    set(VCPKG_INSTALLED_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed" CACHE PATH "vcpkg 依赖安装目录" FORCE)
    set(VCPKG_TARGET_TRIPLET "$ENV{VCPKG_TARGET_TRIPLET}" CACHE STRING "vcpkg 目标 triplet" FORCE)
    set(VCPKG_HOST_TRIPLET "$ENV{VCPKG_HOST_TRIPLET}" CACHE STRING "vcpkg 宿主 triplet" FORCE)
    set(VCPKG_MANIFEST_DIR "${CMAKE_SOURCE_DIR}" CACHE PATH "存放 vcpkg.json 的目录")

    set(manifestFile "${VCPKG_MANIFEST_DIR}/vcpkg.json")
    set(installStatusFile "${VCPKG_INSTALLED_DIR}/vcpkg/status")
    # 安装成功后保存一份 vcpkg.json 的副本，用来判断下次配置是否还要安装。
    set(installStateFile "${CMAKE_BINARY_DIR}/vcpkg-installed-manifest.json")
    if(EXISTS "${manifestFile}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifestFile}")
    endif()

    # 如果已安装的目录存在，并且 vcpkg.json 的内容与上次成功安装后记录的一致，
    # 就不再调用 vcpkg install。overlay 内容不参与比较，修改 overlay 后需要删除
    # 构建目录来重新安装。
    set(vcpkgInstall ON)
    if(EXISTS "${installStateFile}"
       AND EXISTS "${installStatusFile}"
       AND EXISTS "${manifestFile}"
       AND IS_DIRECTORY "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
        file(READ "${manifestFile}" currentManifest)
        file(READ "${installStateFile}" recordedManifest)
        if(currentManifest STREQUAL recordedManifest)
            set(vcpkgInstall OFF)
            message(STATUS "vcpkg 依赖未变化，跳过安装")
        endif()
    endif()
    set(VCPKG_MANIFEST_INSTALL "${vcpkgInstall}" CACHE BOOL "配置时自动安装清单依赖" FORCE)
    if(vcpkgInstall)
        file(REMOVE "${installStateFile}")
    endif()
endif()

# 在 project() 和所有 find_package() 成功之后调用。
function(vcpkgRecordDependencies)
    if(NOT vcpkgActive)
        return()
    endif()
    if(vcpkgInstall AND EXISTS "${manifestFile}" AND EXISTS "${installStatusFile}")
        file(READ "${manifestFile}" currentManifest)
        file(WRITE "${installStateFile}" "${currentManifest}")
        message(STATUS "已记录 vcpkg 依赖安装状态：${installStateFile}")
    endif()
endfunction()

