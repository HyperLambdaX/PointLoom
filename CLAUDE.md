# PointLoom

高性能点云查看器（macOS）：纯 C++ 核心（PointLoomCore）+ Metal 后端（PointLoomMetal，metal-cpp）+ 桥接层（PointLoomMacBridge）+ SwiftUI App。完整的需求和架构在 `SPEC.md`，开始任何工作之前先读它；架构决策记录在 `docs/adr/`。

## 环境要求

Xcode 26+（含 Metal Toolchain：Xcode ▸ Settings ▸ Components，或 `xcodebuild -downloadComponent MetalToolchain`）、CMake、XcodeGen。第三方库都在 `third_party/` 里，构建不需要联网。

可选：PCL（`brew install pcl`）和 uv，只在重新生成 `Core/tests/fixtures/` 里的测试样本时需要；正常构建和测试都不需要它们。

## 常用命令

以下命令在 M6 完成时全部实际跑通过（Xcode 27.2，CMake 4.5）。

```sh
# 核心纯度检查（核心里不能出现 Apple 专用的头文件和宏），以及它的自测
scripts/check_core_purity.sh
scripts/test_check_core_purity.sh

# 核心 + Metal 后端 + 桥接：构建、测试、命令行工具
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
ctest --test-dir build --output-on-failure
build/Core/cloudinfo "$CLOUD_SAMPLE_DIR"        # 文件或文件夹（递归找 .pcd / .las / .laz）：文件头、坐标系、统计量、各阶段耗时，文件夹末尾有汇总
build/Core/cloudinfo --brief --repeat 3 <文件或文件夹>   # 每个文件一行；--max-points N 试加载子集，--no-shuffle 测打乱开销
build/Core/cloudinfo --synthetic 100000         # 合成点云走一遍坐标链，打印统计量和耗时
build/Core/cloudinfo --scan "$CLOUD_SAMPLE_DIR" --next   # 用 Engine 打开文件夹：扫描文件头、第一个和下一个文件就绪的耗时
build/Core/pcdgen /tmp/big.pcd 10000000 binary xyzi   # 生成大的合成 PCD 测性能（只在测试构建里有；文件不要提交）
build/Core/pcdgen /tmp/big.las 8500000 las --pf 3 --crs utm   # 合成 LAS：--pf 0-10、--minor、--scale、--crs none|utm|utm-wkt|ftus|geo、--rgb8、--extra N、--laz（只设压缩位）
build/Metal/render_bench 10000000 2880 1800 120 4   # 离屏 GPU 帧时间（点数 宽 高 帧数 点大小px）：平均值和 p50 / p95，平均值对应连续旋转时的帧率
build/Metal/render_bench 10000000 2880 1800 120 4 --mode rgb --square --pick   # 着色模式、强制方点 / 圆点（--round）、拾取一遍的耗时（15×15 和 61×61）
build/Metal/render_bench 10000000 2880 1800 120 4 --pick --load /tmp/big.pcd   # 后台两个线程反复解码这个文件时的帧时间和拾取耗时
build/Metal/render_bench 0 1600 1000 10 4 --mode rgb --cloud <文件> --edl [--light] --save /tmp/a.bmp   # 画真实的 PCD / LAS（点数参数忽略），EDL、浅色画布，把取景后的第一帧存成 BMP（`sips -s format png` 转成 PNG 查看）

# 只构建核心（不带 Metal）
cmake -S Core -B build-core-only
cmake --build build-core-only -j
ctest --test-dir build-core-only --output-on-failure

# AddressSanitizer 版本
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DPOINTLOOM_ASAN=ON
cmake --build build-asan -j
ctest --test-dir build-asan --output-on-failure

# 重新生成 PCL / Open3D / laspy 样本（可选工具，正常构建和测试都不需要；不进主 CMake 和 CI，只提交生成的文件，详见 Core/tests/fixtures/README.md）
cmake -S Core/tests/fixtures/gen/pcl -B build-fixtures-pcl && cmake --build build-fixtures-pcl
build-fixtures-pcl/gen_pcl_fixtures Core/tests/fixtures/pcl
uv run Core/tests/fixtures/gen/open3d/gen_open3d_fixtures.py Core/tests/fixtures/open3d
uv run Core/tests/fixtures/gen/laspy/gen_laspy_fixtures.py Core/tests/fixtures/las

# App（修改 project.yml 或增删文件后都要重新生成工程）
xcodegen generate
xcodebuild -project PointLoom.xcodeproj -scheme PointLoom -configuration Debug build
xcodebuild test -project PointLoom.xcodeproj -scheme PointLoom -destination 'platform=macOS'
```

- CI 额外加了 `-DPOINTLOOM_WERROR=ON`（警告视为错误），本地提交前建议也这样构建一次。
- Debug 版 App 支持启动参数 `-PointLoomSyntheticPoints 100000`，启动后直接加载合成点云；也可以用 Debug 菜单。
- Debug 菜单里的 Run Navigation Stress Test、Measure File Switching、Measure Overlay、Measure Rotation Frame Rate 也可以用启动参数 `-PointLoomBench stress|switching|overlay|rotation`（加 `-PointLoomBenchQuit YES` 测完退出，结果打印到标准输出；`overlay` 默认打开前 3 个文件，`-PointLoomBenchClouds N` 改个数）。测加载耗时要用 Release 构建（Debug 构建的原生库是 -O0）：`xcodebuild -project PointLoom.xcodeproj -scheme PointLoom -configuration Release -derivedDataPath build-xcode-release SWIFT_ACTIVE_COMPILATION_CONDITIONS=DEBUG CODE_SIGNING_ALLOWED=NO build`，再 `open -n -a "$PWD/build-xcode-release/Build/Products/Release/PointLoom.app" --stdout <日志> <文件夹> --args -PointLoomBench switching -PointLoomBenchQuit YES`。测量期间窗口会置顶（被遮住的窗口不合成，帧不上屏）。固定间隔切换（LAS / PCD × 110 / 165 / 320 ms 六组，每组 100 次有效命中）：先做上面的测量构建，再运行 `scripts/measure_cadence.sh`（首次运行用 `build/Core/pcdgen` 在 `$TMPDIR` 生成约 0.5 GB 数据；`-f`、`-i`、`-n`、`-w` 改格式、间隔、样本数和窗口尺寸，`-a` 指定别的 App 做对照构建），每组单独启动一个实例并检查没有残留，结果是 `summary.md`、`cadence.csv` 和每组日志（`docs/perf.md`"M6 收尾"）。用 Instruments 看主线程：直接运行 App 的可执行文件并加 `-PointLoomOpen <文件夹> -PointLoomBenchDelay 8`，再 `xcrun xctrace record --template "Time Profiler" --attach <pid>`（用 `--launch` 启动时 App 不会被激活，窗口不刷新）。
- Xcode 构建 App 时，聚合目标 `PointLoomNative` 会调用 `scripts/xcode_build_native.sh`，用 CMake 把三个库编进 DerivedData（见 ADR-020）。
- `xcodebuild test` 会跑两个测试目标：`PointLoomTests` 不托管，直接编译桥接层和用到的 App 源文件，在测试自己开的窗口里驱动 SwiftUI 视图；`PointLoomAppTests` 托管在 PointLoom.app 里，测试时会启动 App，走真实的菜单、KeyboardRouter 和引擎。两者都在进程内发送 NSEvent，不需要辅助功能权限。

## 样例数据

- 样例数据路径通过环境变量 `CLOUD_SAMPLE_DIR` 提供（我在自己的 shell 配置里设置）。本仓库会开源，不要把这个路径或任何本机路径写进仓库里的文件。
- 这个目录只读：不要修改、移动或提交其中任何文件。测试需要的数据用代码生成，或者放在 `Core/tests/fixtures/` 里的小样本（附生成脚本）。

## 架构规则（必须）

- `PointLoomCore` 是纯 C++ 目标，不依赖 Swift、Apple SDK 或任何 GPU API，也不能用 GCD。Metal 代码只能在 `PointLoomMetal`，Swift 互操作标注只能在 `PointLoomMacBridge`。依赖方向只能是这两者依赖核心，反过来不行。纯度检查脚本必须一直通过。
- 领域状态、业务规则、相机数学、加载调度、输入语义、定时行为的逻辑放核心；平台生命周期、原生输入采集、焦点管理、平台定时器、窗口和系统服务、界面排版和文字格式化放适配层（`SPEC.md` 3.2）。核心给界面的是结构化数据，不是拼好的句子。
- App 只通过 `Facade.hpp` 和桥接层调用 C++，遵守 `SPEC.md` 7.1：只在主线程调用；边界函数内部捕获所有异常并转成错误结果；类型简单（不用 `std::optional`、`std::pair`、C 数组等）；点数据绝不跨越边界；文件用 `FileId` 标识（0 表示无）。
- 核心状态只在主线程修改（ADR-013）。后台线程和 Metal 的完成回调只往事件队列里放结果。所有异步结果（加载、拾取）在发布前都必须校验 `workspaceEpoch`、`sourceRevision` 和 `viewRequestId`。
- 核心通过注入的时钟读取时间，不创建平台定时器；定时需求通过 `nextDeadline()` 交给 App 调度（ADR-018）。测试用假时钟，不 sleep。
- 按键只有一条派发路径（ADR-017）：带 ⌘ 的字母快捷键走菜单 → `perform()`；其余按键走 KeyboardRouter → `handleKey()`，不在菜单上注册；焦点移动由 App 处理。
- 相机：位姿和转动中心分开存储；平移只移动相机，转动中心的世界坐标不变（ADR-009）。
- 解码器必须支持普通内存目标；共享 GPU 内存是可选的优化路径，通过 `GpuAllocator` 提供。
- 数据源（Dataset）和显示缓存（RenderCloud）分开；处理算法不能默认使用抽样后的显示数据。
- 世界坐标一律用 double；只有相减之后的相对量才能转成 float。世界坐标系 Z 轴向上。
- 文件用分块顺序读取，不用 mmap，不做大量随机读取；线程用 `std::thread` + 原子标志；浮点解析用 fast_float。
- metal-cpp 对象用 RAII 管理引用计数，不要裸调 retain / release。着色器保持简单。GPU 数据布局和颜色空间遵守 `SPEC.md` 7.4，并用 `static_assert` 检查。

## 工作规则

- 按 `SPEC.md` 第 11 节的里程碑顺序推进，一次只做一个。开始一个里程碑之前，先给出计划，等我确认。
- 里程碑完成的标准：构建通过、全部测试通过、CI 通过、汇报实测性能数据和需要我手动验证的清单、在 `SPEC.md` 第 11 节勾选对应的复选框并写上日期和 commit、提交 commit。然后停下来等我。
- `SPEC.md` 里没有标注"建议"的内容都按"必须"处理。
- 出现新的架构决策，或者要偏离 `SPEC.md` 第 6 节的 ADR 时，先问我；确定后在 `docs/adr/` 里记录，并在 `SPEC.md` 第 14 节追加一行变更记录。
- 凡是改动坐标链、相机或渲染变换的代码，提交前必须跑一遍精度渲染测试和相机数学测试。
- 修改核心后，跑一遍纯度检查和"只构建核心"的命令。
- 不要手改 `.xcodeproj`（它由 XcodeGen 生成，已加入 `.gitignore`），工程配置和 Info.plist 的内容只改 `project.yml`。各个库由哪些源文件组成，以 CMake 为准。
- 不要引入 `SPEC.md` 第 4 节以外的依赖，确实需要时先问我。新依赖以固定版本放进 `third_party/`。不能复制 CloudCompare 等 GPL 项目的代码。
- 所有解析代码都要做越界和溢出检查，二进制取值用 `memcpy`。
- 源文件只读，任何情况下都不能修改用户的点云文件。
- 代码、标识符、注释、commit message、README 用英文；`SPEC.md` 和 ADR 用中文。界面文字用英文，遵循 macOS HIG 的大小写规则。
- 遇到 macOS 15 上不可用的 API 时，选择替代方案，并在汇报里说明。
- 遇到 `SPEC.md` 没有覆盖或有歧义的设计问题，先问我，不要自己猜。

## 项目记录

- Swift 导入 `Engine` 的方式：Swift 直接调用 C++（objcxx 互操作）。Swift 只持有桥接层的 `pointloom::mac::EngineHost`（`SWIFT_SHARED_REFERENCE`），它把 Facade 的方法逐个转发给核心的 `Engine`，持有 Metal 资源，按 7.1 的顺序销毁，最后一次 release 不在主线程时把析构挪到主线程。Facade 新增方法时要在 `EngineHost` 上加同名转发。用 apinotes 直接导入核心 `Engine` 的方案在 Xcode 26.6（Swift 6.3）上不可用（ADR-019）。
- App 链接核心、Metal 后端和桥接层的方式：`project.yml` 的聚合目标 `PointLoomNative` 调用 `scripts/xcode_build_native.sh`，用 CMake 编出三个静态库到 `$(OBJROOT)/PointLoomNative/$(CONFIGURATION)`，App 和测试用 `-l` 链接；着色器在 CMake 构建时编译并嵌进 `PointLoomMetal`；只支持 arm64（ADR-020）。
- `third_party/` 中 fast_float、Catch2、liblzf、metal-cpp 的版本：fast_float v8.3.3、Catch2 v3.16.1（amalgamated）、liblzf 3.6、metal-cpp `release/metal-cpp_macOS26.4_iOS26.4`（详见 `Core/third_party/README.md`、`Metal/third_party/README.md`）。
- 打开文件对话框由谁发起：App 直接弹出 `NSOpenPanel`。菜单、Open Recent、拖放和 Dock 都由 App 拿到路径后调用 `openFolder` / `openFile`；核心返回 `OpenResult`，打开成功（Opened）后 App 才加入 Open Recent。Browse Enclosing Folder 和 Reload Folder 是核心的 Action（ADR-022）。
- 实测性能数据记录在 `docs/perf.md`。
- 视口显式绘制：`MTKView` 设为 `isPaused = true`、`enableSetNeedsDisplay = false`，由 `PointLoomMetalView` 自己的 display link（`NSView.displayLink(target:selector:)`）在有重绘请求或核心要求连续绘制时调用 `draw()`。不要改回 `MTKView` 自带的调度：从 Finder 或 `open` 带着文件夹冷启动时它不再触发，视口一直空白（M3 验收，SPEC 9.3）。例外：文件切换（快照里的 `hud.displayed` 变了）的第一帧由 `EngineModel.afterEngineCall()` 在调用返回前直接画（`drawPendingFrameNow()`），不等 display link，因为 display link 的帧要排在 SwiftUI 刷新之后（ADR-023）；主线程上的 `NeedsRedraw` 回调同步标记重绘，不要改回 `main.async`。
- SwiftUI 视图的存储属性里不要放核心的 C++ 结构体（`UiSnapshot`、`LegendInfo` 等含 `std::string` / `std::vector` 的类型）：SwiftUI 比较视图输入时会遍历它们的内存布局，M3 时 Xcode 预览因此崩溃。视图里存 `EngineModel` 引用（在 `body` 里读 `model.snapshot`），或者先转换成 Swift 值（比如 `LegendView.Data`、`ColorModeControl.State`）。
- 多云模式（M5，`Core/src/facade/EngineOverlay.cpp`）：活动点云是 `displayed_`（就绪后），其余已就绪的可见点云在 `overlayClouds_`；可见点云不进缓存。非活动可见点云的加载任务角色是 `LoadJob::Role::Visible`，占用预读的解码位置，一次一个；`schedulePrefetch()` 在多云模式下改为调度它们。"最近的可见点云"按 `rowOrder()`（Pinned 行在前）的行距离算。
- 侧边栏多云模式的显示开关是自己绘制的 AppKit 复选框（`VisibilityToggle.CheckboxButton`，`NSViewRepresentable`），颜色取 `FileRow.color`（By Cloud 颜色），这样点击不会选中这一行，`ReselectMonitor` 也会忽略它。测试窗口不是 key window 时，按钮不会响应用 `NSApp.sendEvent` 发送的点击，不托管的测试改用 `performClick`，真实鼠标点击由托管测试 `OverlayFlowTests` 覆盖。
- 色带和调色板只在核心的 `pointloom/render/ColorTables.hpp` 里定义；Height 用的 Turbo 色表在 `Core/third_party/turbo/`（Apache-2.0）。
- 读取层（M6，SPEC 8.1 "读取层结构"）：`io::readCloudHeader()` 按扩展名读 PCD 或 LAS 的文件头，得到 `io::CloudHeader`；它的 `layout` 用 `PcdHeader` 的结构描述记录（LAS 的点记录描述成 binary 记录），所以 `RecordReader` 和 `Dataset` 对所有格式通用；`decodeCloud()` 里的 `DisplayBuilder`（原点、块级打乱、压实、统计量）也是共用的。LAS 专用的每点处理（withheld、16 位颜色、类别位掩码）用模板参数从 PCD 的循环里去掉，改这部分后要用 `cloudinfo --repeat 5` 对比 PCD 的解码耗时（`docs/perf.md` M6）。新格式只需要新增文件头解析。
- EDL（M7，SPEC 8.6）是同一个颜色目标上的第二个渲染 pass，读第一个 pass 保留下来的深度：视口的深度纹理必须能被着色器读取（`PointLoomMetalView` 设了 `depthStencilAttachmentTextureUsage = [.renderTarget, .shaderRead]` 和 `.private`，测试的 `OffscreenTarget` 同样），否则渲染器跳过 EDL。叠加层（转动中心标记、方向轴）在 EDL 之后画，用没有深度附件的管线。
- 偏好（M7）：Canvas Background、点大小、EDL、Camera on Switch、自动刷新和设置窗口的值由 `EngineModel.restorePreferences(from:)` 在启动时读取并在变化时写回 `UserDefaults`（键名见 `EngineModel.PreferenceKey`）；托管 App 测试时（环境变量 `XCTestConfigurationFilePath`）不读不写，不托管的测试用临时 suite。设置窗口的值由核心钳制（`setSettings` 后读 `settings()`）。
- 发布（M7，SPEC 13）：`scripts/package_release.sh [-o <目录>]` 构建标准 Release（检查没有 Debug 菜单、带许可证文件）、ad hoc 签名、打成 zip 和 `.sha256`，默认输出到 `dist/`（已忽略）；`scripts/third_party_notices.sh` 由 App 的构建阶段调用，生成 App 里的 `LICENSE.txt` 和 `ThirdPartyNotices.txt`，新增编进 App 的第三方库时要加到这个脚本里。
- App 图标（M7）：`App/Assets.xcassets/AppIcon.appiconset`（Pivot-Edge 设计，矢量源文件在 `docs/assets/PointLoom-Pivot-Edge.svg`）。
- 文件夹自动刷新（M7）：`App/Platform/FolderWatcher.swift` 用 FSEvents 监听 `UiSnapshot::workspaceFolder`，过滤后调用 `notifyFolderChanged()`，去抖和刷新规则在核心（`TimerKind::FolderRefresh`，0.3 s，然后 `reloadFolder()`）。新增给 `PointLoomTests` 用的 App 源文件要加进 `project.yml` 里这个目标的源文件列表。
- 坐标系和单位只识别、不换算（SPEC 8.1）：`io/CoordinateSystem` 解析 GeoTIFF 键和 WKT 1 / 2；只有 EPSG 代码、没有单位键时不推断单位（laspy 写 LAS 1.2 / 1.3 时就是这样）。
