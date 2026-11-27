# ADR-020 App 链接原生库的方式：Xcode 调用 CMake 构建静态库；只支持 Apple Silicon

- 状态：已接受
- 日期：2026-11-27
- 相关：SPEC.md 第 4 节（工程、测试机）、第 5 节、第 10 节（CI）、第 13 节；`CLAUDE.md` 项目记录

## 背景

SPEC 第 4 节规定：核心、Metal 后端和桥接都用 CMake 构建，CMake 是源文件组成的唯一依据；App 用 XcodeGen 的 `project.yml` 生成工程，不手改、不提交 pbxproj；App 怎么链接这些库由实现决定，写进 `CLAUDE.md`。M0 还要求验证 CMake 和 Xcode 的 C++ 标准、标准库、架构配置一致。

## 决策

1. **构建**：`project.yml` 里有一个聚合目标 `PointloomNative`，它的脚本阶段调用 `scripts/xcode_build_native.sh`，用 CMake 把三个库编译成静态库 `libPointloomCore.a`、`libPointloomMetal.a`、`libPointloomMacBridge.a`，输出到 `$(OBJROOT)/PointloomNative/$(CONFIGURATION)`（DerivedData 里，不污染仓库）。Xcode 的 Debug 对应 CMake 的 Debug，其他配置对应 Release。App 和测试目标都依赖这个聚合目标。
2. **链接**：App 和 `PointloomTests` 通过 `LIBRARY_SEARCH_PATHS` + `OTHER_LDFLAGS`（`-lPointloomMacBridge -lPointloomMetal -lPointloomCore` 以及 Metal、QuartzCore、Foundation 框架）链接。脚本阶段声明这三个 `.a` 为输出文件，只改 C++ 时 Xcode 也会重新链接（已验证）。
3. **Swift 导入**：`SWIFT_INCLUDE_PATHS` 指向 `MacBridge/include`（module map 所在目录），`HEADER_SEARCH_PATHS` 包含 `Core/include` 和 `MacBridge/include`。
4. **一致的编译配置**：两边都是 C++20、libc++、`arm64`、最低 macOS 15.0。CMake 侧在 `Core/cmake/PointloomSettings.cmake` 里设置（必须在 `project()` 之前引入），Xcode 侧在 `project.yml` 的工程级设置里设置。
5. **Metal 着色器**：`Shaders.metal` 在 CMake 构建时用 `xcrun metal` / `metallib` 编译，再以字节数组的形式嵌进 `PointloomMetal` 静态库，运行时用 `newLibrary(dispatch_data_t)` 加载。App 和测试都不需要拷贝 `.metallib` 资源。
6. **只支持 Apple Silicon（arm64）**，不构建 x86_64，不支持 Intel Mac（M0 时与维护者确认）。
7. **App 测试**：`PointloomTests` 是不挂宿主 App 的单元测试 bundle，直接链接三个静态库，并编译 App 的 `Bridge/` 源文件，所以桥接冒烟测试不需要启动界面，也不受 Hardened Runtime 的库校验影响。

## 理由

- 让 Xcode 调用 CMake，CMake 就是源文件组成的唯一依据；不需要在 `project.yml` 里重复列出 C++ 源文件。
- 静态库 + DerivedData 输出：对 clone 下来的仓库零配置，`xcodebuild` 一条命令即可从头构建。
- 只支持 arm64：三台测试机都是 Apple Silicon，SPEC 的内存模型（统一内存，共享 `MTLBuffer`）也是按 Apple Silicon 设计的；省掉通用二进制的构建和测试成本。
- 把 metallib 嵌进库：CMake 的测试、命令行工具和 App 走同一条加载路径，不依赖 bundle 资源。

## 影响

- 构建 App 需要 CMake 在 PATH 上（脚本会补上 `/opt/homebrew/bin` 和 `/usr/local/bin`），以及 Metal Toolchain。
- `project.yml` 关闭了 `ENABLE_USER_SCRIPT_SANDBOXING`，因为 CMake 要写 DerivedData 里的构建目录。
- 以后如果要支持 Intel Mac，需要同时修改 `CMAKE_OSX_ARCHITECTURES` 和 `project.yml` 的 `ARCHS`，并重新评估统一内存的假设（`MemoryModel`）。
