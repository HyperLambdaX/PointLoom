# ADR-019 Swift 通过桥接层的 EngineHost（SWIFT_SHARED_REFERENCE）使用 Engine

- 状态：已接受
- 日期：2026-11-27
- 相关：SPEC.md 第 7.1 节（Swift 导入方式、生命周期）、第 4 节（Swift ↔ C++）、ADR-011、ADR-013

## 背景

SPEC 7.1 要求 `Engine` 作为引用类型导入 Swift（比如用 `SWIFT_SHARED_REFERENCE` 标注），这些 Swift 专用的标注只能放在 `PointloomMacBridge` 里，`PointloomCore` 的头文件不依赖它们；遇到障碍可以退回到"不透明句柄 + C 函数"。选哪种记进 ADR。

另外有两条约束：`Engine` 只能在主线程上使用和销毁（ADR-013）；销毁顺序必须是"停止事件回调 → 取消后台任务 → 等待任务收尾和 GPU 资源释放 → 释放桥接对象"（7.1）。

## 决策

采用 Swift 直接调用 C++（`SWIFT_OBJC_INTEROP_MODE = objcxx`），不用不透明句柄 + C 函数：

1. **Swift 只持有桥接层的 `pointloom::mac::EngineHost`。** 它用 `SWIFT_SHARED_REFERENCE(PLEngineHostRetain, PLEngineHostRelease)` 标注，作为引用计数的类导入 Swift；`create()` 标 `SWIFT_RETURNS_RETAINED`。
2. **`EngineHost` 把 Facade 的方法逐个转发给 `pointloom::Engine`**（方法名、参数、返回值与 `Facade.hpp` 一致）。Facade 的值类型（`UiSnapshot`、`PointerEvent`、各个 `enum class`、`EventCallback` 等）照常从 `Facade.hpp` 导入 Swift。核心的 `Engine` 类和核心头文件不带任何 Swift 标注，Swift 也不直接接触 `Engine` 对象。
3. **`EngineHost` 持有 Metal 设备、`MetalAllocator`、`MetalRenderer` 和 `Engine`**，析构函数按 7.1 的顺序执行：`setEventCallback(nullptr)` → `Engine::shutdown()`（取消并 join 后台线程，交还全部分配）→ `MetalAllocator::waitForAllFrames()`（等 GPU 用完所有帧，完成延迟释放）→ 依次释放 Engine、渲染器、分配器、设备。
4. **销毁线程**：最后一次 release 如果发生在非主线程，`PLEngineHostRelease` 用 `dispatch_async` 把析构挪到主线程（GCD 只在桥接层使用，核心不用）。
5. **事件回调的上下文**：App 传给 `setEventCallback` 的是一个单独的 `EngineEventRelay` 对象（`Unmanaged.passRetained`），它只弱引用 `EngineModel`。核心的 `Notifier` 在调用回调时持有互斥锁，`setEventCallback(nullptr)` 返回即表示旧回调不在执行、以后也不会再被调用；App 在这之后才释放 relay。
6. Swift 导入的模块是 `PointloomBridge`（`MacBridge/include/module.modulemap`），包含 `EngineHost.hpp`、`MetalViewRenderer.h`，以及它们引入的 `Facade.hpp`。`MetalViewRenderer` 的接口直接接收 ObjC 的 `id<CAMetalDrawable>` 和 `MTLRenderPassDescriptor*`，在 `.mm` 里转换成 metal-cpp 类型；metal-cpp 不进入 Swift 导入的头文件。

## 理由

- 引用计数、"主线程销毁"和 Metal 资源的生命周期本来就要放在桥接层的某个对象上；让它同时作为 Swift 看到的引擎对象，核心不需要为 Swift 引入侵入式引用计数，标注也只出现在桥接层。
- 转发函数都是一行，成本很低；Facade 增加方法时，在 `EngineHost` 上加一个同名转发即可。
- **考虑过、但没有选的方案**：
  - *用 API Notes 把核心的 `Engine` 标成 immortal 引用，Swift 直接调用 `Engine` 的方法*（M0 先实现了这个方案）。本机的 Xcode 27.2（Swift 6.4.2）可以导入，但 CI 上的 Xcode 26.6（Swift 6.3.3）没有导入返回 `Engine&` 的方法（`value of type 'pointloom.mac.EngineHost' has no member 'engine'`），不满足"Xcode 26+"的要求，所以放弃。
  - *不透明句柄 + C 函数*：要为每个方法写 C 包装，还要手工转换 `UiSnapshot` 里的 `std::vector` / `std::string`，成本高。M0 验证表明 Swift 6.2 和 6.4 都能直接导入这些类型。

## 影响

- `AppTests/BridgeSmokeTests.swift` 覆盖：类型导入、初始快照、经事件回调完成的加载、后台线程最后一次 release 时析构被挪到主线程（`offMainDestructionCount` 保持 0）、关闭后回调不再触达已释放的 relay、`nextDeadline` 驱动的 App 定时器、Metal 设备与引擎后端一致。本机（Xcode 27.2）和 CI（Xcode 26.6）都要通过。
- Swift 不导入 C++ 结构体里的 `static constexpr` 成员，所以 Facade 的位标志（`Modifier`）用 `enum class`，Swift 侧取 `.rawValue`。
- Facade 里只用 Swift 能导入的类型（SPEC 7.1）。C++ 专用接口（`EngineConfig`、`buildRenderSnapshot` 等）放在 `pointloom/backend/EngineBackend.hpp`，这个头文件不进入 Swift 模块。
- `EngineHost` 的转发方法必须和 `Facade.hpp` 保持一致；以后如果最低支持的 Swift 版本能稳定导入外部标注的引用类型，可以再评估去掉转发层，核心不需要改动。

## 备注

- `<swift/bridging>` 位于工具链的默认头文件搜索路径里，CMake 编译桥接层时不需要额外的 `-I`。
