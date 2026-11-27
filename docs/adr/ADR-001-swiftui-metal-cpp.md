# ADR-001 App 用 SwiftUI，渲染用 Metal（metal-cpp，独立的 PointloomMetal）

- 状态：已接受
- 日期：2026-11-22
- 相关：SPEC.md 第 1.2 节、第 3.1 节、第 4 节、第 6 节

## 背景

v1 只做 macOS，Mac 上的性能和原生体验是第一位的；同时架构上要保留以后迁移到其他平台的可能，但只保留几乎零成本的部分（第 1.2 节）。需要为界面和 3D 渲染选定技术路线。

## 决策

- App 用 SwiftUI + 少量 AppKit，最低支持 macOS 15；视口是 `MTKView` 子类，通过 `NSViewRepresentable` 嵌入。
- 渲染用 Metal。Metal 代码用 Apple 官方的 metal-cpp（C++17 以上，仅头文件，Apache 2.0）写在独立的构建目标 `PointloomMetal` 里。
- 着色器用 MSL，保持简单，不用 argument buffer、mesh shader 等 Metal 独有的高级特性。
- 不用 SceneKit。

## 理由

- 其他方案都不选（第 4 节）：SceneKit 已被 Apple 标为弃用；RealityKit、SwiftUI `Canvas` 不选；OpenGL 在 macOS 上已弃用；WebGPU 的 point-list 只能画 1 像素的点，画大点要另做四边形或计算着色器光栅化，v1 先在 macOS 上只保留一条经过验证的路径。
- 渲染用 C++ 写在独立目标里，核心可以保持纯 C++、不含任何 GPU API（ADR-011、ADR-012）；以后迁移时新增 `PointloomVulkan` 即可，核心不动（第 3.1 节）。

## 影响

- 代价：相机、渲染器、拾取都要自己写（相机见 ADR-009，渲染快照和拾取协议见 ADR-012 与第 7.3 节）。
- metal-cpp 以固定版本放进 `Metal/third_party/metal-cpp/`，构建不需要联网（第 4、5 节）。
- 构建需要 Metal Toolchain（Xcode 26 起需要单独下载）；CI 镜像里没有时先执行 `xcodebuild -downloadComponent MetalToolchain`（第 10、13 节）。
- Metal 后端的测试需要 Metal 设备，没有时自动跳过（第 10 节）。

## 备注

- 修订：2026-11-26 架构改为厚 C++ 核心 + 薄 SwiftUI 外壳，渲染器改用 metal-cpp 实现（SPEC 第 14 节）。
