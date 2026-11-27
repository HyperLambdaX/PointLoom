# ADR-019 Swift 导入 Engine：核心类型用 apinotes 标注，桥接层的 EngineHost 用 SWIFT_SHARED_REFERENCE

- 状态：已接受
- 日期：2026-11-27
- 相关：SPEC.md 第 7.1 节（Swift 导入方式、生命周期）、第 4 节（Swift ↔ C++）、ADR-011、ADR-013

## 背景

SPEC 7.1 要求 `Engine` 作为引用类型导入 Swift（比如用 `SWIFT_SHARED_REFERENCE` 标注），这些 Swift 专用的标注只能放在 `PointloomMacBridge` 里，`PointloomCore` 的头文件不依赖它们；遇到障碍可以退回到"不透明句柄 + C 函数"。选哪种记进 ADR。

另外有两条约束：`Engine` 只能在主线程上使用和销毁（ADR-013）；销毁顺序必须是"停止事件回调 → 取消后台任务 → 等待任务收尾和 GPU 资源释放 → 释放桥接对象"（7.1）。

## 决策

采用 Swift 直接调用 C++（`SWIFT_OBJC_INTEROP_MODE = objcxx`），不用不透明句柄：

1. **`pointloom::Engine`（核心）不带任何 Swift 标注。** 桥接层的 `MacBridge/include/PointloomBridge.apinotes` 通过 API Notes 把它标成引用类型（`SwiftImportAs: reference`，`SwiftRetainOp/SwiftReleaseOp: immortal`）。Swift 里 `pointloom.Engine` 是一个不做引用计数的引用，可以直接调用 Facade 的方法，不需要在桥接层逐个转发。
2. **`pointloom::mac::EngineHost`（桥接层）用 `SWIFT_SHARED_REFERENCE(PLEngineHostRetain, PLEngineHostRelease)` 标注**，`create()` 标 `SWIFT_RETURNS_RETAINED`。它持有 Metal 设备、`MetalAllocator`、`MetalRenderer` 和 `Engine`，`Engine` 的生命周期以它为界：Swift 侧不能让 `Engine` 的引用活得比 `EngineHost` 更久（`EngineModel` 同时持有两者，并且不对外暴露 `Engine`）。
3. **销毁**：`EngineHost` 的析构函数按 7.1 的顺序执行：`setEventCallback(nullptr)` → `Engine::shutdown()`（取消并 join 后台线程，交还全部分配）→ `MetalAllocator::waitForAllFrames()`（等 GPU 用完所有帧，完成延迟释放）→ 依次释放 Engine、渲染器、分配器、设备。
4. **销毁线程**：最后一次 release 如果发生在非主线程，`PLEngineHostRelease` 用 `dispatch_async` 把析构挪到主线程（GCD 只在桥接层使用，核心不用）。
5. **事件回调的上下文**：App 传给 `setEventCallback` 的是一个单独的 `EngineEventRelay` 对象（`Unmanaged.passRetained`），它只弱引用 `EngineModel`。核心的 `Notifier` 在调用回调时持有互斥锁，`setEventCallback(nullptr)` 返回即表示旧回调不在执行、以后也不会再被调用；App 在这之后才释放 relay。
6. Swift 导入的模块是 `PointloomBridge`（`MacBridge/include/module.modulemap`），包含 `EngineHost.hpp`、`MetalViewRenderer.h`，以及它们引入的 `Facade.hpp`。`MetalViewRenderer` 的接口直接接收 ObjC 的 `id<CAMetalDrawable>` 和 `MTLRenderPassDescriptor*`，在 `.mm` 里转换成 metal-cpp 类型；metal-cpp 不进入 Swift 导入的头文件。

## 理由

- apinotes 让"标注只在桥接层"这条规则真正成立，同时保留 Swift 直接调用 C++ 的便利：Facade 增加方法时不需要在桥接层写转发函数。
- 引用计数和"主线程销毁"放在桥接层的 `EngineHost` 上，`Engine` 本身不需要为 Swift 引入侵入式引用计数。
- 不透明句柄 + C 函数要为每个方法写 C 包装，还要手工转换 `UiSnapshot` 里的 `std::vector` / `std::string`，成本高；M0 的原型验证表明 Swift 6.x 可以直接导入这些类型（`std.vector`、`std.string`、C++ `enum class`、函数指针回调）。

## 影响

- 已验证（M0）：Xcode 27.2 / Swift 6.4 本机构建和测试通过；CI 用 Xcode 26.x 验证下限。`AppTests/BridgeSmokeTests.swift` 覆盖：类型导入、初始快照、经事件回调完成的加载、后台线程最后一次 release 时析构被挪到主线程（`offMainDestructionCount` 保持 0）、关闭后回调不再触达已释放的 relay、`nextDeadline` 驱动的 App 定时器。
- Swift 不导入 C++ 结构体里的 `static constexpr` 成员，所以 Facade 的位标志（`Modifier`）用 `enum class`，Swift 侧取 `.rawValue`。
- Facade 里只用 Swift 能导入的类型（SPEC 7.1）。新增 C++ 专用接口（`EngineConfig`、`buildRenderSnapshot` 等）放在 `pointloom/backend/EngineBackend.hpp`，这个头文件不进入 Swift 模块。
- 如果以后某个 Swift 版本不再支持 apinotes 的 `immortal` 引用，退路是在 `EngineHost` 上逐个转发 Facade 方法，或者改成不透明句柄；核心不需要改动。

## 备注

- 原型和正式实现中，`<swift/bridging>` 位于工具链的默认头文件搜索路径里，CMake 编译桥接层时不需要额外的 `-I`。
