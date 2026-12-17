# CMake 与 vcpkg 工程约定及经验总结

这份文档记录当前工程在 CMake、版本号、vcpkg 依赖和协作方式上的约定，以及这次调整中
踩过的坑，方便后续修改构建脚本时查阅。

## 一、目录职责

- `cmake/` 只放与具体项目无关的通用脚本：
  - `project_setting.cmake`：C++20、输出目录、公共宏和编译选项；
  - `vcpkg_env.cmake`：vcpkg 环境和依赖安装判断；
  - `auto_increment_version.cmake`：读取、递增版本号和记录最近构建的 Git 状态。
  - `amalgamate.cmake`：通用单头文件合并脚本，入口、输出和根目录通过 `-D` 变量传入。
- 根 `CMakeLists.txt` 负责项目名、`include` 顺序、`auto_generate_version` 调用、
  `find_package` 以及添加 `source/`、`tests/`、`examples/` 子目录。
- 项目专属的编译定义和目标配置放在 `source/` 下的 `CMakeLists.txt`。
- `cmake/` 里不要出现 `GuiProbe`、`GUIPROBE`、`gui_` 这类项目命名，也不要把项目专属
  逻辑塞进通用脚本。

根 `CMakeLists.txt` 的顺序固定为：

```cmake
include(cmake/vcpkg_env.cmake)   # 必须在 project() 之前
project(GuiProbe LANGUAGES CXX)
include(CTest)
include(cmake/project_setting.cmake)
include(cmake/auto_increment_version.cmake)
auto_generate_version("${CMAKE_SOURCE_DIR}/.version" "${CMAKE_SOURCE_DIR}/.build_version")
find_package(...)
add_subdirectory(source)
```

`vcpkg_env.cmake` 只需要被 include，`project()` 之后不需要再调用任何 vcpkg 相关函数。

## 二、CMake 脚本书写约定

- 自定义函数和变量使用小写蛇形命名，例如 `vcpkg_read_first_line`、`target_triplet`、
  `install_state_file`。
- 自定义名字不要用下划线开头或结尾，也不要使用驼峰命名。
- 自定义名字避免全大写；`CMAKE_*`、`VCPKG_*`、`ENV{...}` 是 CMake 和 vcpkg 规定的
  名字，大小写必须保持原样，不在这个限制内。
- 注释和提示信息使用中文。
- 配置项要集中在文件开头、一眼能看到。`vcpkg_env.cmake` 的 `set_vcpkg_config()` 宏
  位于文件最前面，集中设置环境变量和缓存变量；文件下方只负责读取配置文件、计算
  变量、判断是否跳过安装，最后调用该宏。
- 计算逻辑可以包含 `if`，但集中的 `set(...)` 区域不要被条件判断打断。

## 三、版本号控制

版本号沿用模板机制：

- `.version`：当前 `主版本.次版本.补丁版本`，例如 `0.1.0`；
- `.build_version`：上次构建时的 `分支名-短提交号`，纳入版本控制；
- `cmake/auto_increment_version.cmake`：
  - 工作区有未提交修改时不修改版本号；
  - 工作区干净且 Git 提交与 `.build_version` 不一致时，给 `.version` 的补丁号加一，
    并把当前分支和短提交号写入 `.build_version`；
  - 解析出的 `PROJECT_VERSION_MAJOR/MINOR/PATCH` 供子目录使用。
- 配置阶段修改了 `.version` 或 `.build_version` 时，按模板规则需要随代码一起提交。
- 命令行版本号不额外生成头文件，而是在 `source/cli/CMakeLists.txt` 中通过编译定义
  `GUIPROBE_VERSION` 传入。

注意：`.build_version` 初始值是 `-`，因此下一次在工作区干净时配置会把补丁号递增一次并
记录当前提交，这是模板的原有行为。

## 四、vcpkg 集成

### 1. 只 include 一次

`cmake/vcpkg_env.cmake` 在 `project()` 之前 include 后完成所有 vcpkg 设置，不需要在
`project()` 之后调用 `vcpkg_record_dependencies()` 之类的函数。

### 2. 可以不使用 vcpkg

如果既没有 `.vcpkg-root` 也没有环境变量 `VCPKG_ROOT`，脚本只打印：

```text
未配置 VCPKG_ROOT，跳过 vcpkg 设置
```

然后直接返回，不设置工具链、不写缓存变量、不请求安装依赖。后续项目会由自己的
`find_package` 检查系统依赖或外部工具链。

### 3. 工具链写法

启用 vcpkg 时与模板保持一致：直接把 `CMAKE_TOOLCHAIN_FILE` 设为
`$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake`。不额外实现外部工具链优先或链式
加载逻辑；需要链式加载时应由使用者自己明确设置 `VCPKG_CHAINLOAD_TOOLCHAIN_FILE`。

### 4. 集中设置宏

`set_vcpkg_config()` 宏位于文件开头，集中设置：

- `ENV{VCPKG_ROOT}`、`ENV{VCPKG_TARGET_TRIPLET}`、`ENV{VCPKG_HOST_TRIPLET}`、
  `ENV{VCPKG_BINARY_SOURCES}`、`ENV{VCPKG_OVERLAY_PORTS}`；
- `CMAKE_TOOLCHAIN_FILE`；
- `VCPKG_APPLOCAL_DEPS`、`VCPKG_MANIFEST_MODE`、`VCPKG_MANIFEST_DIR`、
  `VCPKG_TARGET_TRIPLET`、`VCPKG_HOST_TRIPLET`、`VCPKG_INSTALLED_DIR`；
- `VCPKG_MANIFEST_INSTALL`（根据 `VCPKG_INSTALLED` 切换 ON/OFF）。

### 5. 跳过安装的规则

`VCPKG_INSTALLED` 为 ON 表示依赖已就绪、不执行 `vcpkg install`。判断顺序是：

1. 安装目录 `build/.../vcpkg_installed` 不存在：需要安装；
2. 存在 `.vcpkg-lock`：跳过安装；
3. 已有安装状态文件、目标 triplet 的 `share` 目录存在，且 `vcpkg.json` 内容与上次
   配置记录的一致：跳过安装；
4. 其他情况：需要安装。

跳过判定不看 overlay 内容，因此设置了 `VCPKG_OVERLAY_PORTS` 等变量时同样可以跳过。
overlay 内容变化不会自动触发重装，需要重装时删除对应的 `build` 目录。

项目不保存哈希，也不提供强制重装参数；准备安装时会把当前 `vcpkg.json` 内容复制到
`build/.../vcpkg-installed-manifest.json`，下次配置再比较内容并检查安装状态。这属于
可接受的延迟检测：安装失败但旧安装状态仍存在时，下一次可能先跳过，删除 `build` 目录
即可重新安装。`vcpkg-configuration.json` 不作为判断依据。

### 6. 清单目录

`VCPKG_MANIFEST_DIR` 默认是仓库根目录；将 `vcpkg.json` 移到其它位置时，可以传入
`-DVCPKG_MANIFEST_DIR=<目录>` 指定清单目录，脚本会用该目录下的 `vcpkg.json` 做存在性、
变化比较和配置依赖检查。

### 7. triplet 默认值

- 目标依赖默认 `x64-windows-static-md`：依赖库是静态库，C/C++ 运行时是动态的
  （`/MD`、`/MDd`）；
- 宿主工具默认 `x64-windows`：只影响构建期工具，不影响最终目标库的静态/动态属性；
- 需要其它组合时，通过 `.vcpkg-target-triplet`、`.vcpkg-host-triplet` 或对应环境变量
  指定。

## 五、单头文件打包

运行时头文件为了便于阅读和分文件维护拆成了多个文件；交付到外部工程时可以使用
`cmake/amalgamate.cmake` 生成单个自包含头文件。脚本只依赖 CMake，不依赖 Python 或
其它外部工具。

构建目标：

```powershell
cmake --build --preset win-x64-debug --target guiprobe_single_header
```

输出位于 `build/win-x64-debug/generated/guiprobe.h`。也可以在仓库根目录直接调用脚本：

```powershell
cmake "-Damalgamate_entry=source/interface/guiprobe/runtime_visualizer.h" `
      "-Damalgamate_output=build/guiprobe.h" `
      -P cmake/amalgamate.cmake
```

约定：

- 输入变量使用小写蛇形命名：`amalgamate_entry`、`amalgamate_output` 必填，
  `amalgamate_root` 可选（默认为入口文件所在目录）。
- 只展开 `amalgamate_root` 内的相对引号包含，每个文件只合并一次；系统头文件和第三方
  库头文件保持原样。源文件中的 `#pragma once` 会被移除，并在输出顶部写入一个。
- 脚本保持项目无关：不出现项目名或项目路径；具体的入口、输出和测试目标由
  `tests/CMakeLists.txt` 等项目内部 CMake 传入。
- 全局属性使用 `amalgamate_emitted`、`amalgamate_stack` 等小写蛇形名字；注释和提示
  信息使用中文。
- 不要用 `file(STRINGS)` 把代码行拆成 CMake 列表后逐行拼接：包含 `[`、`\` 等字符的
  代码行可能被 CMake 的列表和转义规则改写（实际遇到过两行被 `;` 拼接）。脚本改为
  `file(READ)` 读取整文件内容，再用字符串查找和替换处理包含指令。
- 生成文件放在构建目录，不纳入版本控制；修改源文件后重新生成。CTest 的
  `single_header` 和 `single_header_off` 会验证生成结果在开启/关闭探针两种配置下都能
  编译和运行。

## 六、验证清单

修改 CMake 或 vcpkg 脚本后至少验证：

1. 删除 `build/.../vcpkg-installed-manifest.json` 后配置一次，确认执行 vcpkg install 并
   重新生成记录；
2. 再次配置，确认输出 `vcpkg 依赖未变化，跳过安装` 且不调用 vcpkg install；
3. 设置 overlay 环境变量后再配置，确认仍然跳过；
4. 在没有 `VCPKG_ROOT` 的临时工程中 include 该脚本，确认不报错并跳过 vcpkg 设置；
5. 删除 `build` 目录后配置，确认能从干净状态重新安装和构建；
6. 运行完整构建和测试（当前为 11 项）。
7. 构建 `guiprobe_single_header` 目标，确认生成 `build/win-x64-debug/generated/guiprobe.h`
   且 `single_header`、`single_header_off` 测试通过。

## 七、协作与重构经验

- 已有模板脚本和机制先复用，再考虑改动；“参考模板架构”不等于重新设计。
- 用户说“目录不要和项目耦合”时，先确认边界：通常只要求通用脚本不出现项目命名和
  项目专属逻辑，不意味着可以替换原有机制或把逻辑堆到根 `CMakeLists.txt`。
- 发现原脚本有 bug（例如 dirty 检查没有真正调用）时，先向用户指出，不要借修 bug
  偷偷改变原有行为。
- 不主动引入用户没有要求的复杂度，例如内容哈希、强制重装参数、额外工具链模式、
  自定义版本头文件；确有需要时先给出方案和取舍，由用户决定。
- 修改前确认哪些行为必须保留，修改后除了跑测试，还要逐项检查这些行为是否仍在。
- 可读性也很重要：配置项集中且放在显眼位置，自定义名字遵守统一命名规则，注释使用
  中文，不要让阅读脚本的人需要在上百行逻辑里寻找最终生效的变量。
- 文档、注释和提交信息使用中文；提交可保留 `Co-authored-by: DeepSeek` 协作署名。
