# PointLoom — v1 规格说明

> 文档版本 v0.5（2026-11-27）。项目名 PointLoom（中文名"织点"）。
>
> v0.4 合并了外部审查报告中我们认可的修改（拆分构建目标、数据源与显示缓存分离、峰值内存预算、三种版本号、分块读取、GPU 布局约定、拾取协议等）、相机位姿与转动中心分开存储，以及多点云的单云 / 多云两种模式。v0.5 修正了复审发现的问题：平移语义、按键派发、Facade 的时间 / 视口 / 失焦接口、多云模式与搜索的配合、文件夹刷新与改写检测等，详见第 14 节。首个完整版本（MVP）= M0–M5。v1 只做 macOS，但架构上保留以后迁移到其他平台的可能。
>
> 给 Claude Code：这是本项目需求和架构的唯一依据，工作方式和命令见 `CLAUDE.md`。标注"建议"的地方可以按实际情况调整，但要在汇报里说明理由；标注"必须"的地方，以及没有标注的地方，都按文档实现，不要自行改动，有疑问先问我。

## 1. 背景与目标

### 1.1 要解决的两个问题

CloudCompare 功能很强，但对于"查看—对比—调试"这种日常流程太重，而且有两个具体的痛点：

1. **转动中心不对**：同时显示多个坐标相差很大的点云时，默认的转动中心是所有点云包围盒的并集中心，往往落在两个点云之间的空地上。
2. **逐个查看很麻烦**：要在 DB Tree 里手动隐藏上一个、显示下一个，不能像 Finder 那样用 ↑/↓ 直接翻。

PointLoom 是一款轻量、高性能的点云查看器：打开文件夹，用 ↑/↓ 逐个浏览；需要时把原始点云和算法结果叠在一起对比；转动中心始终在你正在看的点云上。以后再加入基础处理算法和节点式工作流（见第 12 节）。它不追求复制 CloudCompare 的算法工具。

**MVP（M0–M5）必须同时解决上面两个问题。**

### 1.2 平台策略（必须）

- **v1 只做 macOS，Mac 上的性能和原生体验是第一位的。** 不做任何 Linux / Windows 的构建、测试或适配。
- **架构上保留迁移的可能，但只保留几乎零成本的部分**：业务逻辑写在纯 C++ 的核心库里；GPU 后端和平台桥接是独立的构建目标；解码器能写入普通内存。守住这一点的手段是：Mac 上能单独编译出不带 Metal 的核心库并跑通测试，同时用脚本检查核心里没有任何 Apple 专用的头文件和宏（见第 10 节）。

### 1.3 使用场景

- 无人机 LiDAR / SLAM 输出的点云，主要用于电力线巡检：同一个工程目录下有原始数据、裁剪结果、去噪结果和算法分割结果，经常要检查导线、杆塔、植被、地面。
- 典型的对比流程：同时显示"原始点云"和"导线提取结果"，把导线结果设为活动点云，按 F 聚焦并围绕它旋转，随时开关原始点云，检查提取结果和背景是否吻合。
- 单个文件最多约 850 万点，设计上限按单个文件 2000 万点考虑；不考虑上亿点的文件。
- 坐标通常是 UTM 大坐标（数值在几十万到几百万米）。
- 数据经常放在移动硬盘或 NAS 上：读取时尽量顺序读，避免大量随机 I/O。
- 用户是 3D 视觉 / C++ 算法工程师。算法可能一边运行一边往正在浏览的文件夹里写结果，所以要处理"文件在读取过程中被改写"的情况，能随时刷新文件夹（⌘R），并在发现文件被改写后重新加载。

### 1.4 产品原则（必须）

- **只读**：绝不修改、移动源文件，也不改变坐标数据本身。
- **交互路径最短**：常用操作一个按键完成。
- **"选中""可见""活动""已缓存""正在显示"是不同的概念，分开建模**，互不隐含。
- **世界坐标一律用 double 保存和计算**；只有局部坐标和每帧算出的相对量用 float。
- **显示缓存可以抽样、降精度、重排；处理算法必须从数据源取数据**，不能默认使用显示缓存。
- **渲染受预算约束**：内存和每帧点数都有上限。
- **可测量**：加载耗时、帧率、内存都能测出来并记录。

## 2. 范围与里程碑总览

| 阶段 | 内容 |
|---|---|
| **MVP（M0–M5）** | 单云浏览：打开文件夹或单个 PCD、文件列表、搜索、↑/↓ 切换、手动刷新与改写检测、相机与转动中心、着色、后台加载与缓存、拾取。多云叠加：显示开关、活动点云、F / ⇧F 取景、围绕活动点云旋转 |
| **M6 LAS** | LAS 1.2–1.4 的未压缩格式 |
| **M7 打磨与发布** | EDL、监听文件夹自动刷新、设置窗口、图标、开源准备 |
| **以后** | 见第 12 节 |

## 3. 架构总览（必须）

### 3.1 构建目标

```
┌ App（SwiftUI + 少量 AppKit）──────────────────────────────────┐
│ 窗口、菜单、侧边栏、HUD、Inspector、文件对话框、系统服务        │
│ 采集按键 / 鼠标 / 触控板事件；管理焦点；格式化所有显示的文字    │
└──────┬─────────────────────────────────┬──────────────────────┘
       │ 通过 Facade 调用                 │ 每帧调用
┌──────▼──────────────────────┐  ┌───────▼──────────────────────────────┐
│ PointLoomCore（纯 C++20）    │  │ PointLoomMacBridge（Objective-C++/C++）│
│ 不依赖 Swift、Apple SDK、    │  │ Swift 互操作标注、MetalViewRenderer    │
│ 任何 GPU API                 │◄─┤ （拿到 Engine 的渲染快照，交给 Metal  │
│                              │  │  后端绘制）、拾取结果回传              │
│ io / data / workspace /      │  └───────┬──────────────────────────────┘
│ loading / camera / input /   │          │
│ render（平台无关部分）/      │  ┌───────▼──────────────────────────────┐
│ facade                       │◄─┤ PointLoomMetal（C++ + metal-cpp）     │
└──────────────────────────────┘  │ GPU 内存分配、管线、绘制、拾取读回     │
                                  └──────────────────────────────────────┘
```

依赖方向是单向的：`PointLoomMetal` 和 `PointLoomMacBridge` 依赖 `PointLoomCore`，反过来绝不允许。以后如果要做其他平台，就是新增 `PointLoomVulkan` 和对应的外壳，核心不动。

### 3.2 什么放核心、什么放适配层（必须）

- **放核心**：领域状态（工作区、文件、活动 / 可见点云）、业务规则（导航、切换策略、多云规则）、相机数学、加载调度和缓存、"按键 / 指针事件 → 动作"的语义映射、渲染场景的描述（画哪些点云、画多少点、什么着色）、拾取请求的发起和结果的处理、所有定时行为的逻辑（时间来自注入的时钟，见 ADR-018）。
- **放适配层**（Metal 后端、桥接、App）：GPU 资源和绘制、平台生命周期、原生输入事件的采集和转换、焦点管理、平台定时器、窗口和系统服务（文件对话框、bookmark、内存压力通知、菜单）、界面的排版和文字格式化（数字格式、⌘ 还是 Ctrl 的显示、无障碍描述等）。
- 核心给界面的是**结构化数据**（点数、包围盒、状态码、枚举），不是拼好的句子。

## 4. 技术栈与约束（必须）

| 项 | 选择 |
|---|---|
| App | SwiftUI + 少量 AppKit，最低支持 macOS 15；视口是 `MTKView` 子类，通过 `NSViewRepresentable` 嵌入 |
| 核心 | C++20，CMake 构建。`PointLoomCore` 不能包含任何 Apple 头文件、Swift 头文件或 GPU API，由 CI 中的纯度检查保证（见第 10 节） |
| 渲染 | `PointLoomMetal` 用 Apple 官方的 metal-cpp（C++17 以上，仅头文件，Apache 2.0）。着色器用 MSL，保持简单，不用 Metal 独有的高级特性（argument buffer、mesh shader 等） |
| 不选的渲染方案 | SceneKit（已被 Apple 标为弃用）、RealityKit、SwiftUI `Canvas`、OpenGL（macOS 上已弃用）。WebGPU 的 point-list 只能画 1 像素的点，要画大点就得另做四边形或计算着色器光栅化；v1 不选它，是为了先在 macOS 上只保留一条经过验证的路径 |
| 线程 | 用 `std::thread` 加原子取消标志，不用 `std::jthread` / `std::stop_token`（不同标准库的支持程度不一致）。核心里不能用 GCD |
| 浮点解析 | 用 fast_float（仅头文件），不用浮点版 `std::from_chars`（同样存在标准库支持差异） |
| 文件读取 | 分块读取（`pread`，每次几 MB），不用 mmap，见 8.1 |
| Swift ↔ C++ | Swift 直接调用 C++（`SWIFT_OBJC_INTEROP_MODE = objcxx`），只通过 Facade 和桥接层交互，规则见 7.1 |
| 工程 | 核心、Metal 后端、桥接都用 CMake（它是源文件组成的唯一依据）；App 用 XcodeGen 的 `project.yml` 生成 `.xcodeproj`（Info.plist 的内容也写在 `project.yml` 里），不手改、也不提交 pbxproj。App 怎么链接这些库由你决定，写进 `CLAUDE.md` |
| 第三方依赖 | 不用 PCL、PDAL。只允许 metal-cpp、fast_float、Catch2 v3（测试）、liblzf（**仅测试**，作为 LZF 压缩的参考实现）、Turbo colormap（Apache-2.0，Height 色带的色表）、XcodeGen（工具）。其他依赖要先问。所有库都以固定版本放进仓库的 `third_party/`（Catch2 v3 用官方提供的 amalgamated 两个文件），构建时不需要联网 |
| Swift | Xcode 26+（Swift 6 工具链），使用 Swift 5 语言模式；App 的状态用 `@MainActor` + `@Observable` |
| 沙盒与分发 | v1 不开 App Sandbox（不上架 App Store，计划开源到 GitHub），开启 Hardened Runtime；暂不做 Developer ID 签名和公证，见第 13 节 |
| 坐标系 | 世界坐标 Z 轴向上（LiDAR / UTM 习惯），Trackball 允许相机滚转，Turntable 保持 Z-up；图形 API 的裁剪空间约定见 7.4 |
| 界面语言 | English；遵循 macOS HIG 的大小写规则（菜单项和按钮用 Title Case，说明文字用 sentence case） |
| 代码语言 | 代码、标识符、注释、commit message、README 用英文；`SPEC.md` 和 ADR 用中文 |
| 许可证 | 不能复制 CloudCompare 等 GPL 项目的代码；参考任何第三方实现之前，先确认它的许可证 |
| 测试机 | MacBook Air M4（16 GB）、MacBook Pro M2 Max（32 GB）、Mac mini M4 Pro（24 GB）；性能数据注明是在哪台机器上测的 |

## 5. 目录结构（建议）

```
PointLoom/
├─ CLAUDE.md
├─ SPEC.md
├─ project.yml                  # XcodeGen：App（含 Info.plist 的内容）
├─ scripts/
│  └─ check_core_purity.sh      # 核心纯度检查，见第 10 节
├─ .github/workflows/ci.yml     # macOS：纯度检查 + 无 Metal 的核心构建 + 完整构建和测试
├─ docs/
│  ├─ adr/                      # 架构决策记录，M0 时按第 6 节建好初始文件
│  └─ perf.md                   # 实测性能记录
├─ Core/                        # PointLoomCore（纯 C++20）
│  ├─ CMakeLists.txt            # 可以单独作为 CMake 项目构建
│  ├─ include/pointloom/        # 对外头文件；Facade.hpp 是给外壳用的入口
│  ├─ src/  io/ data/ workspace/ loading/ camera/ input/ render/ facade/
│  ├─ third_party/              # fast_float、catch2（amalgamated）、liblzf（仅测试）
│  ├─ tests/                    # Catch2
│  ├─ tests/fixtures/           # 用 PCL / Open3D 生成的小样本文件 + 生成脚本
│  └─ tools/cloudinfo.cpp       # 命令行：打印文件头信息和各阶段耗时（使用普通内存）
├─ Metal/                       # PointLoomMetal（C++ + metal-cpp）
│  ├─ CMakeLists.txt
│  ├─ src/                      # MetalAllocator、MetalRenderer、Shaders.metal
│  └─ third_party/metal-cpp/
├─ MacBridge/                   # PointLoomMacBridge：Swift 互操作标注、MetalViewRenderer
├─ App/                         # SwiftUI
│  ├─ PointLoomApp.swift
│  ├─ AppCommands.swift         # 菜单
│  ├─ Bridge/                   # EngineModel：把核心事件转到 @MainActor，调度 nextDeadline 定时器
│  ├─ Platform/                 # 文件对话框、bookmark、内存压力、KeyboardRouter
│  ├─ Viewport/                 # MTKView 子类
│  └─ Views/                    # Sidebar、FileRow、HUD、Legend、Inspector、EmptyState、PerfOverlay
└─ AppTests/                    # App 的少量测试（桥接冒烟测试等）
```

## 6. 已定决策（ADR）

M0 时在 `docs/adr/` 下为每条建一个文件。以后出现新的架构决策，同样补一条。

- **ADR-001 App 用 SwiftUI，渲染用 Metal；Metal 代码通过 metal-cpp 写在独立的 `PointLoomMetal` 里。** 不用 SceneKit。代价是相机、渲染器、拾取都要自己写。
- **ADR-002 坐标链：世界坐标用 double + 每个点云一个原点 + 局部坐标用 float + 渲染时相对相机计算（camera-relative）。** 原点取文件开头前 65536 个有效点的各轴中位数（有效点不足 65536 个时用全部有效点，一个都没有时按空点云处理）：它只需要落在数据范围内，不追求全局中心，也不需要额外的随机读取，并且不受零星飞点影响。每个点云就是一个"tile"，v1 不再细分；解码后检查局部坐标的实际幅度，超出量化预算时给出提示（见 8.1）。
- **ADR-003 活动点云和可见点云分开。** 默认以活动点云的稳健中心作为转动中心；不可见的点云（即使已缓存）不影响相机；Fit Visible 只能由用户明确触发。
- **ADR-004 选中立即响应，加载异步完成。** 每次显示请求都带一个 `viewRequestId`，过时的结果绝不覆盖当前显示；预读可以取消。
- **ADR-005 格式顺序：先 PCD（ascii / binary / binary_compressed），M6 做 LAS，LAZ 不在计划内。**
- **ADR-006 v1 不做 LOD / 八叉树。** 用块级打乱加点预算控制每帧负载；只有实测证明不够时才重新评估。
- **ADR-007 读取器自己写（C++），不引入 PCL / PDAL。** 只有将来需要 LAZ 时再评估 PDAL。LZF 解码自己实现，liblzf 只在测试中作为参考。
- **ADR-008 单云模式下切换文件的相机策略默认是"总是取景"（见 8.7），可在设置里改成"智能"或"保持视角"；⌘↑/⌘↓ 永远保持视角。** 多云模式下切换活动点云永远保持视角。v1 不做每个文件单独保存视角。
- **ADR-009 转台模式采用 Z-up（yaw / pitch，不允许 roll，默认旋转方式见 ADR-024）；相机位姿（位置 + 朝向）和转动中心分开存储；平移只移动相机，转动中心的世界坐标保持不变。** 理由：转台模型不会累积滚转；位姿和转动中心分开后，更换转动中心时画面可以保持不动，旋转和缩放时转动中心在屏幕上的位置也保持不变；平移不带动转动中心，用户用 P 选中的点在平移后仍然是原来那个点，不会变成悬在空中的点。
- **ADR-010 切到还没加载好的文件时，旧点云变暗，HUD 写明"正在加载 A，当前显示 B"，而不是清空视口。** 只用于单云模式；多云模式下可见点云都是用户要看的，不变暗（8.8，M5 确定）。
- **ADR-011 业务逻辑完整的核心 + 独立的平台适配层。** 划分规则见 3.2。
- **ADR-012 核心通过分配器接口和渲染快照与 GPU 后端交互**，不包含任何 GPU 类型（见 7.3）。v1 只有 `PointLoomMetal`。
- **ADR-013 核心的状态只在主线程上修改，v1 的渲染也在主线程。** 后台线程只负责读文件和解码；GPU 的完成回调（命令缓冲区完成、拾取读回、延迟释放的确认）运行在 Metal 的内部线程上。它们都只把结果放进事件队列，由主线程处理并校验版本号。渲染快照是不可变的，以后需要时可以把渲染挪到单独的线程。
- **ADR-014 数据分三层：数据源（Dataset）、显示用点云（RenderCloud）、GPU 资源。** 显示点云到源数据的索引映射必须可以重建，但不逐点存储（见 8.2）。
- **ADR-015 文件用分块读取，不用 mmap。** 理由：文件可能在读取过程中被算法改写，mmap 遇到文件被截断会触发 SIGBUS；分块读取只会表现为"读到的字节不够"，可以正常报错。顺序解码时两者吞吐相近。
- **ADR-016 多云叠加用"单云 / 多云"两种模式（见 8.8）。** 单云模式像浏览照片；多云模式下每个文件有显示开关，↑/↓ 只在可见点云之间切换活动点云。
- **ADR-017 按键只有一条派发路径。** 带 ⌘ 的字母快捷键只注册为菜单快捷键，由菜单调用 `Engine::perform`；其余按键（方向键及其组合、单字母、数字、+/−、Esc）只经过 App 的 KeyboardRouter 交给 `Engine::handleKey`，菜单里对应的命令不注册快捷键。焦点移动（聚焦搜索框、在搜索框和列表之间切换）全部由 App 处理，核心不涉及焦点。理由：避免同一个键被处理两次，也避免不带修饰键的菜单快捷键在搜索框打字时被截获；焦点是 SwiftUI 的状态，核心改不了。
- **ADR-018 核心通过注入的时钟读取时间，自己不创建平台定时器。** 去抖、长按、停止交互后恢复完整绘制、动画等定时行为，由核心通过 `nextDeadline()` 告诉 App 下一次需要唤醒的时间，由 App 用平台定时器调度。理由：核心保持平台无关；测试用可手动推进的假时钟，结果确定，不需要 sleep。
- **ADR-019 Swift 通过桥接层的 `EngineHost` 使用 Engine：`EngineHost` 用 `SWIFT_SHARED_REFERENCE` 导入 Swift，把 Facade 的方法逐个转发给核心的 `Engine`，并持有 Metal 资源、按 7.1 的顺序销毁，析构总在主线程执行；核心的 `Engine` 和头文件不带任何 Swift 标注。**（M0 确定）
- **ADR-020 App 通过 Xcode 聚合目标调用 CMake，把三个库编成静态库后链接；着色器在构建时编译并嵌进 `PointLoomMetal`；只支持 Apple Silicon（arm64）。**（M0 确定）
- **ADR-021 块级打乱在解码时完成：解码器把每块直接写到打乱后的位置，最后按显示顺序稳定压实无效点，不用打乱临时区；统计量直接用显示顺序的前缀（它本身就是按块随机抽取的样本）；共享缓冲区保持默认的 CPU 缓存模式，不能用 write-combined。**（M1 确定）
- **ADR-022 打开对话框由 App 直接弹出：App 拿到路径（菜单、Open Recent、拖放、Dock）后调用 `openFolder` / `openFile`，核心返回 `OpenResult`，确认打开成功后 App 才加入 Open Recent；Browse Enclosing Folder 和 Reload Folder 仍是核心的 Action；打开对话框的过滤和拖放的判断按扩展名。**（M2 确定）
- **ADR-023 切换文件后的第一帧在调用返回前立即绘制：每次调用 Engine 之后，`HudInfo::displayed` 变了就在 SwiftUI 刷新之前画出新点云的第一帧（GPU 上最多一帧未完成时），其他重绘仍由 display link 绘制；主线程上发出的 `NeedsRedraw` 同步标记。**（M4 补充修正确定）
- **[ADR-024](docs/adr/ADR-024-trackball-rotation-mode.md) 默认使用 Trackball，保留 Turntable。** 两种模式共用独立转动中心。拖动与触控板旋转速度可调，← / → 始终绕世界 Z 轴旋转。

## 7. 接口

### 7.1 Facade：Swift 与核心之间的边界（必须）

App 只能通过 `Core/include/pointloom/Facade.hpp`（以及桥接层里的 `MetalViewRenderer`）和 C++ 交互：

- **线程**：所有方法都只能在主线程调用。唯一的例外是事件回调：核心可能在任意线程调用它，App 收到后切回主线程，再调用 `processPendingEvents()`。
- **异常**：边界上的每个函数内部都用 `try/catch` 捕获所有异常（包括内存分配失败），转成错误结果或错误事件返回；对外标注 `noexcept`。C++ 异常一旦传进 Swift 就是致命错误。
- **类型简单**：只用基本类型、简单结构体、`std::string`、`std::vector`。不用模板（包括 `std::optional`、`std::array`、`std::pair`）、`std::function`、裸指针所有权转移，也不用 C 数组（导入 Swift 后会变成元组）。需要表达"可能没有"时用 0 或标志位；三维量用 `Vec3d` 结构体。
- **点数据绝不跨越这个边界**；App 拿到的只有状态快照。
- **文件用稳定的 `FileId` 标识**，不用行号（扫描、搜索、排序都会改变行号）。`FileId` 从 1 开始，0 表示"无"；刷新文件夹后，同一相对路径的文件保持同一个 `FileId`。
- **Swift 导入方式**：`Engine` 作为引用类型导入 Swift（比如用 `SWIFT_SHARED_REFERENCE` 标注）。这些 Swift 专用的标注只放在 `PointLoomMacBridge` 里，`PointLoomCore` 的头文件不依赖它们。如果遇到障碍，可以退回到"不透明句柄 + C 函数"的方式。选哪种记进 ADR。
- **生命周期**：销毁 `Engine` 的顺序必须是：停止事件回调 → 取消所有后台任务 → 等待任务收尾和 GPU 资源释放 → 释放桥接对象。App 传给事件回调的上下文指针，在回调停止之前必须一直有效。

### 7.2 Facade 草案（建议，可调整，但必须遵守 7.1）

```cpp
namespace pointloom {

using FileId = uint64_t;                // 从 1 开始，0 表示"无"
struct Vec3d { double x, y, z; };
struct MatchRange { int begin, end; };  // UTF-8 字节偏移，左闭右开

enum class Action : uint16_t {          // 菜单命令和按键最终都落到这些动作上
  BrowseEnclosingFolder, ReloadFolder,   // 打开文件夹 / 文件不是 Action：App 直接弹出对话框（ADR-022）
  Next, Previous, NextKeepView, PreviousKeepView,
  FitActive, FitActiveFullExtent, FitVisible, ResetView,
  PickPivot, PivotAtScreenCenter, ToggleOverlayMode,
  ColorHeight, ColorIntensity, ColorRgb, ColorLabel, ColorByCloud,
  PointSizeUp, PointSizeDown, ToggleHud, ToggleInspector, TogglePerf,
  CancelLoad,
};

enum class Key : uint16_t { Up, Down, Left, Right, Escape, F, R, H, O, P,
                            Digit1, Digit2, Digit3, Digit4, Digit5, Plus, Minus };
enum Modifier : uint32_t { Shift = 1, Alt = 2, Primary = 4 /* macOS 上是 ⌘ */ };
enum class Focus : uint8_t { List, Viewport, TextField, Modal };

struct KeyEvent     { Key key; uint32_t modifiers; bool down; bool repeat; };
struct PointerEvent { PointerKind kind; float x, y, dx, dy; float magnify;   // 坐标单位：像素，原点在左上角
                      uint32_t modifiers; int clickCount; bool precise; };   // precise：触控板

struct FileRow {                        // 只含列表显示的内容，不含选中状态（选中的文件看 HudInfo.selected；M4）
  FileId id; std::string name, subfolder;
  uint64_t pointCount, fileBytes;
  std::vector<MatchRange> matches;      // 文件名中的匹配位置
  RowState state; bool visible; bool precisionWarning;   // visible：多云模式的显示开关（M5），单云模式为 false
  bool pinned;                          // 多云模式下不匹配搜索、但因为可见而固定在 Visible 分组的行
};

struct HudInfo {                        // 结构化数据，由 App 负责格式化成文字
  FileId selected, requested, displayed;   // 三者可能不同，见 8.3；0 表示无
  int index, total;                     // 当前文件在导航列表中的位置
  uint64_t sourcePointCount, loadedPointCount;
  Vec3d extent;                         // 稳健包围盒的尺寸（米）
  float sourceQuantization;             // 源坐标量化间距（米），见 8.1
  LoadStatus status;                    // Idle / Loading / Cancelled / Failed / Subset / NoPoints …
  Toast toast;                          // 短暂提示的类型和参数，比如 KeptView、Framed、NoPointHere、FileReloaded
  Vec3d pivotWorld;                     // 显示重建坐标；toast 为 PivotSet 时 App 显示它
  bool showProgress; float loadProgress;   // 加载超过 300 ms 后显示进度；已解码的比例，< 0 表示未知（M4）
  uint64_t requiredBytes;               // 失败原因为 ExceedsMemoryBudget 时，文件至少需要的内存（M4）
};

struct UiSnapshot {
  uint64_t revision;                    // 只有内容变化时才递增；App 据此决定是否刷新界面
  uint64_t rowsRevision;                // 只在列表内容变化时递增（文件、搜索、行的状态）；只切换文件不递增（M4）。列表本身用 Engine::fileRows() 取，避免每次复制几千行
  WorkspaceKind workspaceKind; std::string workspaceName;   // 文件夹模式 / 单文件模式，窗口标题
  uint32_t totalFiles, matchingFiles; bool scanning;
  DisplayMode mode;                     // Single / Overlay
  HudInfo hud; LegendInfo legend; InspectorInfo inspector; PerfInfo perf;
  bool hasData; bool canBrowseEnclosingFolder; bool pickingPivot;
  bool inspectorVisible, perfVisible;   // ⌥⌘I / ⌥⌘P 的开关状态由核心保存（M4）
};

enum class EventKind : uint8_t { PendingWork, NeedsRedraw };

class Engine {
public:
  // 工作区
  OpenResult openFolder(const char* utf8Path) noexcept;   // Opened / NotFound / NotAFolder / AccessDenied …
  OpenResult openFile(const char* utf8Path) noexcept;
  std::vector<FileRow> fileRows() const noexcept;         // 导航列表；多云模式下 pinned 行排在最前
  void setQuery(const char* utf8) noexcept;
  void selectFile(FileId id, bool fitActive) noexcept;   // 点击列表行；双击时 fitActive = true
  void setVisible(FileId id, bool visible) noexcept;     // 多云模式下的显示开关
  void perform(Action) noexcept;                          // 菜单命令
  void setPointSize(float pt) noexcept;                   // Inspector 顶部的 Display 分组提供点大小步进器（1–8 pt）
  void setSwitchPolicy(SwitchPolicy) noexcept;            // Camera on Switch
  void setLabelPalette(LabelPalette) noexcept;            // Label 的调色板：Automatic（默认，按格式）/ Categorical / ASPRS
  void setEyeDomeLighting(bool) noexcept;                  // EDL 后处理开关（M7，默认关）
  void setSettings(const ViewerSettings&) noexcept;        // 设置窗口（M7）：内存预算、点预算、旋转步长、Smart 阈值、转动中心标记、屏幕外自动拾取；核心按范围钳制
  ViewerSettings settings() const noexcept;                // 生效的值（内存预算换算成字节）；defaultSettings() 给出本机默认值
  void notifyFolderChanged() noexcept;                     // App 的文件夹监听发现变化（M7）：静默 0.3 s 或连续变化 2 s 后调度刷新，扫描中的处理见 8.3
  void debugSetCacheEnabled(bool) noexcept;               // 调试用（M4）：关掉缓存和预读，测缓存未命中的加载

  // 视口与输入
  void setViewport(uint32_t widthPx, uint32_t heightPx, float backingScale) noexcept;
  bool handleKey(const KeyEvent&, Focus) noexcept;        // 返回 true 表示核心已处理，App 应吞掉这个事件
  void handlePointer(const PointerEvent&) noexcept;
  void releaseAllInputs() noexcept;                       // 结束所有按住的按键和进行中的拖动
  bool wantsContinuousRedraw() const noexcept;            // 惯性旋转、按住 ←→、动画期间为 true

  // 时间、系统服务和事件
  double nextDeadline() const noexcept;                   // 距离下一个定时任务的秒数；< 0 表示没有
  void onMemoryPressure(int level) noexcept;              // 0 正常、1 warning、2 critical
  void setEventCallback(void (*cb)(void* ctx, EventKind), void* ctx) noexcept;
  void processPendingEvents() noexcept;                   // 主线程调用：执行到期的定时任务，处理事件队列
  UiSnapshot snapshot() const noexcept;
};
}
```

- `Engine` 由桥接层创建：`makeEngine(EngineConfig)`。`EngineConfig` 里带上物理内存大小、GPU 后端提供的分配器（见 7.3）和时钟。不传分配器时使用普通内存，`cloudinfo` 和测试都走这条路径；不传时钟时使用 `std::chrono::steady_clock`。
- **时间（见 ADR-018）**：核心的所有定时行为（80 ms 去抖、←→ 长按 200 ms、停止交互 150 ms 后恢复完整绘制、200 ms 居中动画等）都基于注入的时钟。App 每次调用 Engine 之后读取 `nextDeadline()`，用一个一次性定时器在到期时调用 `processPendingEvents()`；动画期间 `wantsContinuousRedraw()` 为 true，视口连续绘制，核心在每帧生成渲染快照时按时钟推进动画。测试用可手动推进的假时钟，不 sleep。提示的淡入淡出属于界面表现，由 App 自己计时。
- **视口**：视口尺寸或 `backingScaleFactor` 变化时调用 `setViewport`。取景、拾取和指针坐标换算都用这里的尺寸，不依赖绘制时才传入的尺寸。
- **失焦**：窗口失去焦点、App 进入后台、弹出模态窗口或文件对话框时调用 `releaseAllInputs`，结束按住的方向键和进行中的拖动。否则按住 → 时切到别的 App，keyUp 送不到我们的窗口，视图会一直转下去。
- `processPendingEvents()` 每次处理的事件数量有上限；没处理完时，核心再发一次 `PendingWork` 事件。
- `InspectorInfo`（M4）描述选中的文件：字段表（名称、F / I / U、字节数、COUNT）、DATA 格式、WIDTH × HEIGHT、源点数来自文件头；`loaded` 为 true 时才带上这个文件自己加载后得到的数据（已加载点数、是否子集、包围盒、原点、两种量化间距、局部坐标最大幅度、各阶段耗时）。`PerfInfo`（M4）：本帧绘制点数、内存的已用 / 预留 / 总额、缓存中的点云数、最近一次加载各阶段耗时、从切换到新点云第一帧呈现的耗时（带样本计数和是否来自缓存）、拾取耗时。帧率由桥接层在命令缓冲区完成时统计（`EngineHost::frameStats()`），不进核心。
- App 只在 `UiSnapshot.revision` 变化时刷新界面，不要每一帧都复制几千行的文件列表。只在 `rowsRevision` 变化时重新取行，并且只在行的内容确实不同时才交给 SwiftUI；视图只观察自己用到的那部分状态（列表看行和选中项，菜单、工具栏、窗口布局各有一份只在变化时才更新的小状态），切换文件时不让 SwiftUI 重新比对整个列表、重建菜单（M4 补充）。
- "Open Folder"这类需要系统对话框的动作：M2 选定由 App 在菜单里直接弹出 `NSOpenPanel`，再调用 `openFolder` / `openFile`；核心不发 `ShowOpenPanel` 事件（ADR-022）。

### 7.3 核心与 GPU 后端之间的接口（C++ 内部，必须）

这一层只在 C++ 之间使用，不受 7.1 的"类型简单"限制，可以用虚接口。

**分配器**：

```cpp
struct Allocation { AllocationId id; void* cpuPtr; size_t bytes; };

class GpuAllocator {                    // 由 GPU 后端实现；核心另有一个普通内存的默认实现
public:
  virtual Allocation allocate(size_t bytes, AllocationKind) = 0;   // 返回 CPU 可写的内存
  virtual void publish(AllocationId) = 0;      // CPU 写完后调用；完成时通过事件通知核心
  virtual void release(AllocationId) = 0;      // 延迟到 GPU 不再使用后才真正释放
  virtual MemoryModel memoryModel() const = 0; // 统一内存，还是 CPU / 显存分开计算
};
```

- Apple Silicon 上，`PointLoomMetal` 分配 `storageModeShared` 的 `MTLBuffer`（CPU 缓存模式保持默认，不能用 write-combined：解码器压实和计算统计量时要读回缓冲区，见 ADR-021），解码器直接写进去，`publish` 几乎可以立即完成（仍然要保证 CPU 写入完成之后才开始 GPU 读取）。以后如果有独立显卡的后端，`publish` 就是"从暂存区上传到显存"。所以加载状态机里始终保留"上传中"这一步（见 8.4）。
- `release` 必须延迟：一个点云被缓存淘汰时，GPU 可能还在用它画正在进行中的帧。后端要跟踪进行中的帧，等 GPU 用完再释放。
- **线程**：Metal 的完成回调（命令缓冲区完成、拾取读回、延迟释放的确认）运行在 Metal 的内部线程上，只能把结果放进核心的事件队列，由主线程在 `processPendingEvents()` 里处理（ADR-013），不能直接调用 `Engine`。

**渲染快照**：核心每帧生成一个不可变的 `RenderSceneSnapshot`，内容包括：相机的视图旋转矩阵和投影矩阵、每个参与绘制的点云（见 8.3）的 `AllocationId`、`originRel`（见 8.6）、本帧绘制的点数、着色模式和参数（M7 起含每个点云的 Label 调色板）、是否变暗、EDL 开关和参数、转动中心标记、方向轴，以及待处理的拾取请求。后端只照着快照画，不读任何工作区状态。

**拾取协议**：

- 拾取请求由核心发起（P、⇧P、双击、转动中心不在屏幕上时的自动拾取），放在渲染快照里，带有 `pickRequestId`、它所属的 `viewRequestId`、目标像素和窗口大小。
- 后端用一次小范围的 ID 渲染完成拾取：以目标位置为中心的 N×N 像素窗口（用户发起的拾取 15×15；自动拾取一次渲染 61×61，核心先在中央 15×15 里按下一条的规则选，没有命中再在整个窗口里选，结果与先渲染 15×15、没命中再渲染 61×61 完全相同，但只等一帧，见 8.7），用 scissor 限定，写入 `R32Uint` 纹理，并带深度附件（reverse-Z），保证每个像素记录的是最前面的点。写入的值是**全局拾取 ID**：0 表示没命中；快照里为每个参与绘制的点云分配一段连续的 ID 区间（区间起点 + vertex_id），生成快照时检查 ID 总数不超过 2³² − 1。
- 窗口内有多个像素命中时，选离目标位置最近的像素；距离相同时，选深度更靠近相机的。
- 读回是异步的。结果通过桥接层交回核心时带上 `pickRequestId`；如果对应的显示请求已经过时（比如期间切换了文件），核心直接丢弃这个结果，**旧的拾取结果绝不能修改新视图的转动中心**。
- 拾取那一遍渲染的点大小、圆点裁剪和深度规则与屏幕显示一致，并且画全部点，不受点预算影响。
- 拾取和它所属的那一帧放在同一个命令缓冲区里；完成回调（Metal 线程）只把读回的 ID 窗口放进核心的事件队列。选点规则在核心执行，深度比较用 ID 反查出的点计算，深度附件不需要读回。核心用点云原点加上从共享缓冲区读回的局部坐标得到显示重建坐标（统一内存）。同一时间只处理一个拾取请求，新的请求替换旧的。
- 注意：scissor 只减少片元的工作，顶点仍然要全部处理一遍。拾取耗时要实测。
- **呈现回调（M4）**：画有点云的帧在 drawable 的 presented 回调里通过 `deliverFramePresented(engine, frameId, onScreen)` 告诉核心（任意线程，读时钟后只入队）。核心据此算出从切换文件到新点云第一帧呈现的耗时；系统报告这一帧没有真正显示（presented time 为 0，比如窗口被遮住）时 `onScreen` 为 false，测量时不计入。回调可能晚于命令缓冲区完成，桥接层用一个加锁的"闸门"保证 Engine 销毁后不再转发。
- **从未发布的分配**：`release` 一块从未 `publish` 过的分配（被取消的加载、发布前被换掉的缓冲区）时，后端立即释放，因为没有任何帧用过它。

### 7.4 GPU 数据布局约定（必须）

这些约定用 `static_assert` 检查，并用已知的点数据验证渲染结果：

- **位置**：每个点 3 个 float32，紧密排列，步长 12 字节。Metal 着色器里用 `packed_float3` 读取。（以后如果用 Vulkan，应通过格式为 `R32G32B32_SFLOAT`、步长为 12 的顶点属性读取；不要用 std430 的 `vec3` 数组，它的步长是 16 字节。）
- **属性**：强度是 float32 数组；颜色是每点 4 个 uint8（R、G、B、A 依次排列）；类别是 uint32 数组。每种属性一个单独的缓冲区，文件里没有的属性就不分配。
- **Uniform**：用显式填充对齐到 16 字节的结构体；矩阵按列主序存储。
- **裁剪空间**：深度范围 [0, 1]，使用 reverse-Z（见 8.6）。
- **像素坐标**：拾取和指针事件都用像素坐标，原点在视口左上角；App 负责把点（pt）乘以 `backingScaleFactor` 换算成像素。
- **颜色空间**：drawable 用 `bgra8Unorm`（不带 `_srgb` 后缀），`CAMetalLayer.colorspace` 设为 sRGB；着色器直接输出 sRGB 编码的颜色值（色带表和点云文件里的 RGB 都按 sRGB 编码处理），不做线性化。变暗（乘 0.35）等运算因此发生在 gamma 空间，v1 可以接受；M7 的 EDL 同样在 gamma 空间里相乘（按深度差压暗），实测效果满意，不需要线性空间，所以没有新 ADR。不要把 `_srgb` 像素格式和"着色器输出 sRGB 值"混用，否则颜色会发灰或发暗。

## 8. 核心各模块

### 8.1 读取器（`io/`）

#### PCD 格式要点（必须全部正确处理）

文件头是 ASCII 文本，逐行解析；`#` 开头的是注释，换行要兼容 `\r\n`。字段依次是 `VERSION`、`FIELDS`、`SIZE`、`TYPE`（I/U/F）、`COUNT`、`WIDTH`、`HEIGHT`、`VIEWPOINT`、`POINTS`、`DATA`，`DATA` 行之后紧接着就是数据区。

- **`COUNT` 可以省略，省略时每个字段的 COUNT 都是 1。**
- 三种 `DATA` 格式：
  - `ascii`：每行一个点，空白分隔，可能出现 `nan`。用 fast_float 解析，不要用 iostream。
  - `binary`：逐点交错存储（AoS），每个点的字节数 = Σ(SIZE × COUNT)。
  - `binary_compressed`：数据区开头是 `uint32 压缩后字节数` 和 `uint32 解压后字节数`，后面跟一个 LZF 压缩块。**解压后的数据按字段分块存储（SoA）**：先是所有点的第 1 个字段，再是所有点的第 2 个字段，依此类推。`_` 填充字段和 COUNT>1 的字段在压缩布局中的处理方式要和 PCL 保持一致（实现前先对照 PCL 的读写代码确认），绝不能把普通 binary 的偏移计算套在压缩数据上。
- 字段：
  - `x y z`：类型可能是 F4、F8，甚至 I/U，统一按 double 读取。
  - 强度：字段名 `intensity`，也兼容 `i` 和 `reflectance`；类型可能是 F4、U1 或 U2。
  - 颜色：`rgb` 可能是 F4（按 PCL 惯例把 `0x00RRGGBB` 的位模式塞在一个 float 里，需要按位重新解释），也可能是 U4 整数；`rgba` 是 U4；也兼容分开存的 `r g b`（U1）。
  - 类别：`label`、`classification`、`class`，类型 U1、U2 或 U4。
  - 其他字段（normal、ring、timestamp、cluster_id、`_` 填充字段、COUNT>1 的数组字段）v1 按字节数跳过，但要出现在字段列表里，Inspector 会显示，以后做"按任意字段着色"时也会用到。
- 读取二进制数据时一律用 `memcpy` 取值，不要把字节指针强转成 `float*` 等类型直接解引用（地址可能未对齐）。
- 点数、字段尺寸、解压长度等所有长度计算都要做溢出检查。
- `HEIGHT > 1` 的有序点云按平铺处理；xyz 里有 NaN 或 Inf 的点不进入显示缓存。
- 点数以 `WIDTH × HEIGHT` 为准，并和 `POINTS` 交叉校验。两者不一致、数据区长度不够，或者文件头不合法时，返回错误，不能越界读取。

LZF 解码自己实现（liblzf 格式，几十行代码），必须做完整的越界检查；测试中用 liblzf 生成压缩数据作为参考。

#### 文件头的兼容规则

M1 对照 PCL 1.15 的 `pcd_io.cpp` 和它写出的样本确定（样本见 `Core/tests/fixtures/README.md`）：

- 逐行解析，行尾的 `\r` 去掉。只含空白字符（空格、Tab、CR、VT、FF）的行跳过；第一个词以 `#` 开头的行是注释。
- **"像关键字"的判定**：行的第一个词以 ASCII 字母开头，其余字符只有字母、数字、`_`、`-`、`.`。行里出现控制字符（0x00–0x1F 中除 Tab、CR、VT、FF 以外的字符，以及 0x7F）时，这一行不算文件头。
- 认识的关键字：`VERSION`（值不检查）、`FIELDS`（旧名 `COLUMNS`）、`SIZE`、`TYPE`、`COUNT`、`WIDTH`、`HEIGHT`、`VIEWPOINT`、`POINTS`、`DATA`。不认识但像关键字的行跳过，在 Inspector 里记一条警告；不像关键字的行报错。
- `DATA` 是文件头的最后一行，数据区从它的换行符之后开始。必需的关键字（`FIELDS`、`SIZE`、`TYPE`、`DATA`，以及 `WIDTH` 或 `POINTS`）缺失、数值非法、关键字重复时报错。
- `COUNT` 为 0 的字段和 PCL 一样删掉，记一条警告；被删的是 x / y / z 时报错。x / y / z 必须存在，`COUNT` 必须是 1。
- 字段重名时使用第一个，记一条警告。显示用的属性字段（强度、颜色、类别）不能用于显示时（比如 `COUNT` 不是 1），保留在字段列表里，记一条警告。
- `VIEWPOINT` 只保存，不变换点坐标，和 PCL 一致。
- 数据区后面的多余字节静默接受，不记警告：PCL 写 binary 和 binary_compressed 时会把文件补零到内存页大小，不同系统的页大小不同（Apple Silicon 上的 macOS 是 16 KB，aarch64 Linux 可能是 4、16 或 64 KB）。

#### 数据区的兼容规则

- **`_` 填充字段**：binary 里占记录的空间（PCL 把字段之间的间隙写成 `SIZE 1`、`TYPE U`、`COUNT` = 间隙字节数的 `_` 字段）；binary_compressed 里不占空间（PCL 1.15 写入时文件头里也不写），其余每个字段占一段 `N × SIZE × COUNT` 字节，COUNT>1 的字段每个点的几个值连续存放，按文件头顺序排列；ascii 里见下面的 D16。
- **ascii 的 `rgb` / `rgba`**：PCL 1.15 写成 `TYPE U` 的 uint32 整数；旧版 PCL 和 Open3D 写成 F 类型，值可能是整数形式的位模式，也可能是打印出来的 float。只含数字时按位模式读，否则按 float 读后取位模式（D17）。

#### 与 PCL 的差异

下面每一条比 PCL 1.15 严格或宽松的地方，在 `Core/tests/test_pcd_pcl_differences.cpp` 里都有编号相同的测试。

文件头：

- **D1**（宽松）不认识的关键字：跳过，记一条警告。PCL 在这一行停止解析文件头，后面的关键字都读不到。
- **D2**（严格）关键字和 `DATA` 的值按完整的词匹配，区分大小写。PCL 按前缀匹配，`WIDTHS` 当成 `WIDTH`，`DATA binaryx` 当成 binary。不匹配的关键字按 D1 处理，不匹配的 `DATA` 值按 D3 处理。
- **D3**（严格）`DATA` 的值不是 `ascii`、`binary`、`binary_compressed`：报错。PCL 只警告，然后把后面的行继续当文件头读。
- **D4**（严格）同一个关键字出现两次：报错。PCL 用后出现的值。
- **D5**（宽松）关键字的顺序不限，只要都在 `DATA` 之前。PCL 要求 `SIZE` 在 `FIELDS` 之后、`TYPE` 在 `SIZE` 之后、`COUNT` 在 `TYPE` 之后、`POINTS` 在 `FIELDS` 之后。
- **D6**（严格）数值必须是完整的十进制数，每行值的个数必须正确：`WIDTH`、`HEIGHT`、`POINTS`、`DATA` 各 1 个，`VIEWPOINT` 正好 7 个，`TYPE` 的每个值是单个字符。PCL 用 `>>` 读数，`2abc` 读成 2，多出来的值忽略，`TYPE` 只看第一个字符。
- **D7**（严格）`COUNT` 为负数或不是整数时报错，PCL 会删掉这个字段，但后面字段的偏移会算错；`COUNT` 为 0 的字段是 x / y / z 时报错，其他字段和 PCL 一样删掉；x / y / z 的 `COUNT` 必须是 1，PCL 不限制。
- **D8**（严格）`SIZE` 和 `TYPE` 的组合不是 PCD 定义的（I、U 为 1 / 2 / 4 / 8 字节，F 为 4 / 8 字节）：报错。PCL 把这个字段当成未知类型，读取时跳过。
- **D9**（宽松）没有 `POINTS` 时点数取 `WIDTH × HEIGHT`。PCL 此时点数为 0，和 `WIDTH × HEIGHT` 不一致就报错。
- **D10**（严格）文件头的行里有控制字符，或者第一个词不像关键字：报错。PCL 把这样的行当成文件头的结尾。
- **D11**（严格）上限：文件头不超过 1 MB，最多 4096 个字段，每个点不超过 1 MB，点数不超过 2³² − 1。`WIDTH × HEIGHT` 按 64 位计算，溢出或超过上限时报错；PCL 按 32 位相乘，溢出后可能被当成空点云。
- **D12**（宽松）按字段名找 x / y / z 和显示属性时不区分大小写（`X`、`Intensity`）。PCL 转成点类型时区分大小写。

数据区：

- **D13**（严格）binary_compressed 的解压后大小不等于"点数 × 非填充字段的字节数"：报错，PCL 只警告，照文件里的值继续；解压后大小超过压缩数据最多能展开到的 88 倍：报错，PCL 不检查。
- **D14**（严格）ascii 某一行值的个数不对：报错，并给出行号。PCL 跳过这一行，但仍把它算作一个点，值全为 0。
- **D15**（宽松）ascii 里只含空白字符的行跳过，不算点。PCL 只跳过完全为空的行，只含空白的行按 D14 的方式算作一个值全为 0 的点。
- **D16**（宽松）ascii 里 `_` 字段可以有值，也可以没有。PCL 的读取器要求有值，PCL 的写入器却不写。
- **D17**（宽松）ascii 里 F 类型的 `rgb` / `rgba` 只含数字时按 uint32 位模式读。PCL 1.15 按 float 的数值读，这样写的旧文件颜色会读错。
- **D18**（严格）ascii 的值必须是完整的数：`1.5abc` 报错，PCL 读出 1.5、忽略后面的字符；整数字段的值超出类型范围或是 `nan` / `inf` 时报错，PCL 超出范围时回绕，`nan` 读成 0。

#### 读取方式（必须，见 ADR-015）

- 用 `pread` 分块读取（每块几 MB），读到的字节数不足时按"文件被截断"报错。读到的字节不够或数据损坏时先再取一次 revision：变了就标记为过期，没变才报截断或损坏。整个解码过程只做顺序读取，不做额外的随机读取。
- 读取前和读取完后各检查一次文件大小和修改时间；两次不一致时，把结果标记为过期并丢弃，稍后重新加载。
- `sourceRevision` = 文件大小 + 修改时间。缓存的键包含它；选中文件时的改写检测见 8.3。

#### 解码目标和接口（建议，可调整）

- **解码器只认 `DecodeTarget` 里的裸指针**，不关心内存来自哪里：可以是 `GpuAllocator` 分配的共享内存，也可以是普通内存（`cloudinfo`、测试）。
- **属性分开存储（SoA）**；文件里没有的属性就不分配。
- **可以取消**：解码过程中定期检查一个原子取消标志，被取消时尽快返回，并且不泄漏资源。

M1 的实现分三步，这样调用方可以在中间按容量分配缓冲区（M2 的扫描直接用第一步，M4 的内存预算用第二步）：

```cpp
namespace pointloom::io {

// 1. 只读文件头（binary_compressed 再加两个长度字），记下 sourceRevision；不读点数据。
ReadError readPcdHeader(const std::filesystem::path&, PcdHeader& out);

// 2. 每种属性要分配多少个点（超出预算时为整块子集），以及预计峰值内存（8.4）。
DecodePlan planDecode(const PcdHeader&, uint64_t maxLoadedPoints);
uint64_t estimateDecodePeakBytes(const PcdHeader&, const DecodePlan&);

struct DecodeTarget {               // 由调用方分配：普通内存或 GpuAllocator 的共享内存
  uint64_t capacity;
  PackedPosition* positions;        // 3 个 float32 一组，紧密排列（已减去原点）
  IntensityValue* intensity;        // 可为 nullptr
  Rgba8* rgba;                      // 可为 nullptr；每点 4 字节，R G B A
  LabelValue* label;                // 可为 nullptr
};

// 3. 解码。开始时核对 revision，和文件头读到的不一致就返回 stale。
DecodeResult decodePcd(const std::filesystem::path&, const PcdHeader&, const DecodeTarget&,
                       const DecodeOptions&, const std::atomic<bool>* cancel);

struct DecodeResult {
  ReadError error;                  // 结构化错误码 + 行号 / 偏移 / 出错的值，界面自己组织文字；ok() / cancelled() / stale()
  DecodePlan plan;
  CloudStats stats;                 // origin、sourceBounds、loadedBounds、robustBounds、principalYaw、
                                    // intensityLo / Hi、sourceQuantization、maxLocalHorizontal / Vertical / Metres、各种点数
  IndexMap indexMap;                // 显示顺序 → 源记录序号，见 8.2
  DecodeTimings timings;            // read / decompress / decode / shuffle / stats
};
}
```

#### 坐标链（必须，见 ADR-002）

float32 相邻可表示值的间距（量化间距）是 `2^(⌊log₂|x|⌋ − 23)`：数值约 1 万时约 0.98 mm，约 5 万时约 3.9 mm，约 100 万时约 6.25 cm，约 500 万时约 50 cm。这只是数值量化间距，不是测量精度，也不是整条渲染链的误差上限。

1. **读入**：xyz 一律按 double 读取（F4 源先转成 double）。
2. **原点**：取文件开头前 65536 个有效点（xyz 都是有限值）的各轴中位数（double，世界坐标）；有效点不足 65536 个时用全部有效点；一个有效点都没有时按空点云处理（原点为 0，包围盒为空，不加载任何点）。原点只需要落在数据范围内，不追求全局中心，局部坐标的幅度由第 4 步检查兜底。这样不需要额外的随机读取（数据放在移动硬盘或 NAS 上时，几千次随机读取可能要几十秒），三种格式也走同一条路径，binary_compressed 用解压后 x / y / z 数据块各自开头的部分。按有效点计数，结果不随读取块的大小变化，开头有大段无效点的有序点云也能取到足够的点。中位数不会被零星的飞点带偏，因此不需要"超限后重新解码"这条路径。
3. **局部坐标**：每个点先在 double 下减去原点，再转成 float 写入缓冲区。解码过程中不能生成完整的 double 点云副本。
4. **幅度检查**：解码时记录局部坐标的最大绝对值。超过 50 km（量化间距约 3.9 mm）时，说明这个文件本身跨度就很大，在 Inspector 里提示，不重新解码。50 km 是经验阈值，不是精度保证。水平（x / y）和垂直（z）分开记录，都按文件自己的单位保存，因为两者的单位可能不同（见下面"坐标参考系"）；50 km 的判断和第 7 点一样，先按各自的单位换算成米（单位未知时按米），再取较大的那个（M6 手动验证后确定）。
5. **渲染**：每一帧在 CPU 上用 double 算出 `点云原点 − 相机位置`，再转成 float 交给着色器（见 8.6）。**不能**在着色器里用两个大的 float 坐标相减。
6. **显示坐标**：界面上显示的拾取点坐标 = 点云原点（double）+ 局部坐标，这是"显示重建坐标"。需要原始精度时，通过显示到源的索引映射回查源数据（见 8.2）。
7. **源坐标量化**：如果文件里的 xyz 本来就是 float32，而且坐标很大，那么精度在写文件时就已经丢失了，本程序无法恢复，局部原点只能避免继续丢失。读取时计算源坐标在最大幅度处的量化间距：F4 按 float32 的间距 `2^(⌊log₂|x|⌋ − 23)`，F8 按 float64 的间距 `2^(⌊log₂|x|⌋ − 52)`（1e7 处约 2 nm，不会触发提示，也不会被误读成"未知"），I / U 为 1（PCD 没有单位信息，本程序按米显示，所以整数坐标会触发提示）；三个轴的类型不同时取最大值。LAS 的量化间距就是 scale（见下面"LAS 格式要点"）。量化间距一律换算成米后保存和显示（单位未知时按米）。**大于 1 cm** 时在 Inspector、HUD 和侧边栏提示（M6 由"大于等于"改为"大于"：LAS 最常见的 scale 正好是 0.01，不应触发；比较时留 1e-6 的相对容差，因为 double 存的 0.01 略大于 0.01）；由核心判断，三处共用同一个结果。用"源坐标量化间距约 0.25 m"这类说法，不要说成"精度"，避免让人误以为是扫描精度。

#### 块级打乱（给"点预算"用）

渲染时会只画前 N 个点来降低负载（见 8.6）。LiDAR 点按扫描线顺序存储，不打乱的话，前 N 个点只覆盖文件开头的一段数据。

- 每 32 个源记录为一块，用固定种子打乱块的顺序（种子可以由文件大小派生），所有属性缓冲区使用同一个排列。
- 解码时直接写到打乱后的位置，不需要打乱临时区；最后一块不满 32 个点时固定排在最后；xyz 不是有限值的点最后按显示顺序稳定压实，所有属性缓冲区用同一个有效点掩码；子集模式只在选中的块之间打乱（ADR-021）。
- 这是为了**改善前缀子集的空间覆盖**，不保证空间均匀，也不保证稀疏结构（比如导线）完整。效果要用真实点云验证。
- 目标：1000 万点在 100 ms 以内。

#### 统计量

解码时顺便算出：源数据和已加载数据的真实包围盒（在 double 坐标上累积）、稳健包围盒（每个轴 0.5% / 99.5% 分位数）、强度的 2% / 98% 分位数、源坐标量化间距、局部坐标最大幅度，以及 **XY 主方向**：在同一个子样本上算 XY 坐标的 2×2 协方差矩阵，取最大特征值对应的方向；两个特征值之比小于 1.5（方向不明显）时不给出。分位数和主方向都在固定数量的随机子样本上计算（比如 100 万个点），不要对全部点排序。实现上直接用显示顺序的前缀：块级打乱后它就是按块随机抽取的样本（ADR-021）。

稳健包围盒用于初始取景（零星的飞点会让真实包围盒的中心偏离主体）；同时提供"按完整范围取景"（⌥F），因为稀疏的导线、绝缘子或远端杆塔可能落在分位数范围之外。Inspector 显示真实包围盒。主方向给 R 键使用（见 8.7）。

#### 超出内存预算的文件

按正常数据量（单个文件最多约 850 万点）不会触发，这只是一道保险。超预算策略的目的是**省内存，不是省读取**：

- xyz 照样全部扫描一遍，用于计算准确的源包围盒和统计量（`sourceBounds` 永远是准确的）。
- 只把一部分**块**写进显示缓存：用固定种子随机选择整块（而不是固定步长取点，避免和扫描周期产生混叠）。
- HUD 和 Inspector 标明 "Subset · 33% of points"，并同时显示源点数和已加载点数。
- binary_compressed 必须完整解压；如果解压后的大小本身就超出预算，报错并说明原因。
- 可选优化（M4，先测量收益再决定）：LZF 的回溯距离最多 8 KB，因此可以流式解压，只保留需要的字段，能明显降低 binary_compressed 的峰值内存。

#### 读取层结构（M6 确定）

读取分两层，以后加 PLY 等格式时只新增格式相关的一层：

- **格式相关**：文件头解析，得到 `io::CloudHeader`，以及按记录布局分块顺序读取的 `RecordReader`。`CloudHeader` 包含：格式（PCD / LAS）、revision、源点数、记录布局（交错记录的字段表、数据区偏移、每条记录的字节数；PCD 有三种 DATA 格式，LAS 的点数据相当于 binary）、显示属性的来源（xyz 的字段及各轴的 scale / offset，强度、颜色、类别的字段，类别的位掩码，withheld 标志所在的字段和位）、文件头警告，以及各格式自己的信息（PCD：VERSION、WIDTH、HEIGHT、VIEWPOINT；LAS：见下）。
- **格式无关**：`planDecode` / `estimateDecodePeakBytes` / `decodeCloud` 只看 `CloudHeader`；解码后端 `DisplayBuilder`（取原点、块级打乱后的写入位置、剔除非有限点、压实、索引映射、统计量、Label 计数、显示属性写入）由所有格式共用，用模板实现，不给每个点加虚函数调用。扫描、工作区、加载、`Dataset` 和 `cloudinfo` 只用 `CloudHeader`。

#### LAS 格式要点（M6，必须）

文件头：

- 支持 LAS 1.2、1.3、1.4，其他版本报错，界面提示里写出版本号（"LAS 1.1 isn't supported"）。文件开头不是 `LASF` 时报错。
- header size 不能小于该版本的标准长度（1.2 为 227 字节，1.3 为 235，1.4 为 375），否则报错；多出来的自定义字节跳过。
- 点格式 0–10，大于 10 报错。版本和点格式的组合不合法时（1.2 只定义了 0–3，1.3 定义了 0–5，1.4 定义了 0–10）记一条警告，照常按点格式读取：记录布局只由点格式决定，没有歧义（M6 计划评审时确定：影响读取正确性的才报错，不影响结果的只警告，和 PCD 的取舍一致）。
- 记录长度不能短于点格式的标准长度（格式 0–10 依次为 20、28、26、34、57、63、30、36、38、59、67 字节），否则报错；多出来的是 extra bytes。
- 点数：1.4 用 64 位点数，旧的 32 位字段不为 0 且和 64 位点数不同时报错；1.2 / 1.3 用 32 位点数。超过 2³² − 1 时报错（同 D11）。
- 数据区：`offset to point data` + 点数 × 记录长度不能超出文件长度（1.4 有 EVLR 时不能超出第一个 EVLR 的起点），否则按截断报错。数据区之后的内容不检查。`offset to point data` 小于 header size 时报错。
- scale 必须是有限值且不为 0，offset 必须是有限值，否则报错。文件头里的包围盒只保存、在 Inspector 里显示，不参与计算：包围盒一律从解码结果统计。
- VLR 从 header size 处依次读取；某个 VLR 超出 `offset to point data` 时停止解析 VLR，记一条警告，点数据照常读取。VLR 区最多读 4 MB，超出的部分跳过并警告。
- 1.4 的 EVLR 在文件末尾：读文件头时（扫描阶段）只读每个 EVLR 的 60 字节头，只读取坐标系相关的内容；最多 256 条，单条内容最多 1 MB，超出的跳过并警告。原因：1.3 / 1.4 的波形数据也放在 EVLR 里，可能有几个 GB。
- 识别的 VLR / EVLR：`LASF_Projection` 的 34735（GeoKeyDirectory）、34736（GeoDoubleParams）、34737（GeoAsciiParams）、2112（WKT）；`LASF_Spec` 的 4（Extra Bytes）；`laszip encoded` 的 22204。其他的跳过。

LAZ：

- 是否压缩按文件内容判断，不看扩展名：点格式字节的高两位不为 0，或者有 laszip VLR。压缩的文件照常读文件头（点数、版本、点格式、坐标系都能显示），侧边栏行显示警告图标，选中时 HUD 和 Inspector 显示 "LAZ isn't supported yet"，不解码（相当于一个 revision 不变就不重试的读取失败，见 8.3）。没有压缩的 `.laz` 文件按 LAS 读取，压缩过的 `.las` 文件按 LAZ 处理。

点数据：

- xyz = int32 × scale + offset，按 double 计算，之后走同一条坐标链（ADR-002）。LAS 的坐标都是有限值。
- intensity：uint16，直接作为强度值（色带范围照常取 2% / 98% 分位数）。
- classification：点格式 0–5 取 classification 字节的低 5 位，6–10 取整个 classification 字节。
- RGB（点格式 2、3、5、7、8、10）：按全部有效点（子集模式下没加载的点也算）三个通道的最大值判断是 8 位还是 16 位。解码时先写低 8 位；第一次遇到大于 255 的值时，把颜色缓冲区里的 RGB 清零（alpha 不动），之后一律写高 8 位。清零是精确的：在此之前所有值都不超过 255，按 16 位解释时高 8 位本来就是 0。不需要临时区。局限：真正的 16 位文件如果所有值都不超过 255（很暗的场景），会被当成 8 位。NIR 不读。
- Withheld 标志（点格式 0–5：classification 字节的最高位；6–10：classification flags 的 withheld 位）：照常显示，解码时计数，Inspector 显示数量；以后的处理算法通过 Dataset 读出这个标志并默认排除。M6 不做过滤开关。
- 其他字段（return number、GPS time、scan angle、波形、extra bytes 等）不读，但列在字段表里，位字段标出位数。有 Extra Bytes VLR 时按其中的名称和类型列出 extra bytes，没有时显示为一个 "extra bytes" 字段。
- 源坐标量化间距 = 各轴 scale 的绝对值按该轴的单位换算成米后的最大值（单位见下）。

坐标参考系（只识别和显示，不重投影，不引入 EPSG 数据库）：

- **GeoTIFF**：从 GeoKeyDirectory 读出模型类型（投影 / 地理）、ProjectedCSType 或 GeographicType 的 EPSG 代码、VerticalCSType 的 EPSG 代码、citation（GTCitation、PCSCitation、GeogCitation、VerticalCitation，在 GeoAsciiParams 里），以及单位（ProjLinearUnits、VerticalUnits、GeogAngularUnits；用户自定义的线性单位用 ProjLinearUnitSize 换算）。
- **WKT**：WKT1 和 WKT2 都要识别。`COMPD_CS` / `COMPOUNDCRS` 拆成水平和垂直两部分，`BOUNDCRS` 取源坐标系。读出顶层名称、`AUTHORITY["EPSG", …]` 或 `ID["EPSG", …]`、单位（`UNIT` / `LENGTHUNIT` / `ANGLEUNIT` 及换算系数）、是否为地理坐标系。完整 WKT 保留给 Inspector。
- 两者都有时：1.4 且全局编码的 WKT 位为 1 时用 WKT，否则用 GeoTIFF。
- **单位**：水平和垂直分开。已知单位（米、英尺、美国测量英尺、度，以及带换算系数的其他单位）按原单位标注，**不换算坐标**。只给了水平单位时，垂直单位视为相同（水平是度时，垂直视为米）。没有坐标系、或者坐标系没有给出单位时，沿用"按米"的假设，并在 Inspector 注明 "Units not specified · assumed metres"（只对 LAS 显示；PCD 没有单位信息，保持现状）。只有 EPSG 代码、没有单位键时，不推断单位（没有 EPSG 数据库），按没有给出处理。
- **地理坐标系（度）**：HUD 状态行提示 "Geographic coordinates (degrees) · not reprojected"：x / y 是度、z 是米，不重投影的话点云在视口里会被压扁或拉长。量化间距按 1° ≈ 111.32 km 近似换算成米。
- 单位、量化间距、坐标系都由核心算好，以结构化数据交给界面（3.2）。

#### 健壮性（必须）

任何损坏、截断、文件头不合法或在读取中被改写的文件，都只能返回错误或标记为过期，绝不能崩溃，也不能越界读写。

### 8.2 数据模型（`data/`，必须，见 ADR-014）

| 层 | 内容 | 用途 |
|---|---|---|
| **Dataset（数据源）** | 文件路径、`sourceRevision`、字段列表、源点数、坐标信息、源坐标量化间距；能按需重新读取任意字段 | 以后的处理算法、原始精度回查都从这里取数据 |
| **RenderCloud（显示用点云）** | 原点、局部 float 坐标和显示属性的分配（`AllocationId`）、已加载点数、统计量、索引映射信息 | 显示和拾取 |
| **GPU 资源** | 后端里的缓冲区、上传状态、资源生命周期 | 由 GPU 后端管理 |

- **显示缓存允许抽样、降低数值精度和改变顺序；处理算法必须通过 Dataset 获取满足自身要求的数据。**
- **显示顺序到源记录的映射必须可以重建，但不逐点存储**（2000 万点逐点存一个 uint32 就是 80 MB）。v1 的做法：按显示顺序记录每个已加载块的源块号（即块的排列；超预算时只有被选中的块）、一个 32 位的"有效点"掩码（标出哪些点因为 NaN 被丢弃）和这一块之前的显示点数。每 32 个点 12 字节，平均每点 0.375 字节，2000 万点约 7.5 MB，计入内存预算。
- `RenderCloud` 只读、可以共享，并且不依赖它来自文件。以后"某个处理步骤输出的点云"也要能作为一个普通的数据源，被缓存、显示、叠加和比较。

### 8.3 工作区与导航（`workspace/`）

**状态**：

```cpp
struct WorkspaceState {                 // 核心内部状态，不受 7.1 的类型限制
  uint64_t workspaceEpoch;              // 每次打开新的文件夹或文件时递增
  std::vector<FileEntry> files;         // 当前文件夹的全部文件，用 FileId 标识，已排序
  SearchQuery query;                    // 搜索条件；过滤结果就是导航列表
  DisplayMode mode;                     // Single / Overlay，见 8.8
  std::optional<FileId> selected;       // 列表里选中的文件（= 活动点云）
  std::optional<FileId> requested;      // 正在为它加载的文件
  std::optional<FileId> displayed;      // 视口里实际显示的活动点云
  std::set<FileId> visible;             // 可见点云；单云模式下等于 {selected}
  std::set<FileId> overlayVisible;      // 多云模式下用户设置的可见集合（切回单云时保存）
  SwitchPolicy switchPolicy;            // Smart / AlwaysFrame / KeepView（只用于单云模式）
  uint64_t viewRequestId;               // 见下方"三种版本号"
};
```

**三种版本号**：

| 版本号 | 作用 |
|---|---|
| `workspaceEpoch` | 打开新的文件夹或文件后，旧工作区的扫描结果和加载结果一律丢弃 |
| `sourceRevision` | 文件大小 + 修改时间；判断同一路径的文件是否被改写过，作为缓存键的一部分 |
| `viewRequestId` | 判断一个加载或拾取结果是否仍然对应用户当前想看的内容 |

- `viewRequestId` 在以下情况递增：活动点云改变（单云模式下切换文件、多云模式下切换活动点云）、按 Esc 取消、打开新的工作区。**打开或关闭非活动点云的显示开关不递增它。**

**"选中""请求""显示"分开记录**：新文件加载期间，视口里还显示着旧点云（变暗），HUD 要写明 "Loading A · showing B"，不能让人误以为画面里就是 A。

**参与绘制的点云**：渲染快照画出所有已就绪的可见点云；单云模式加载期间，画的是变暗的 `displayed`。

**打开与扫描**：

- 启动时什么都不加载（不自动重新打开上次的文件夹）。
- 打开文件夹后，目录列表完成时自动选中导航列表的第一个文件，像浏览照片一样直接显示（M2）。
- **打开文件夹**：递归扫描其中所有点云文件（`.pcd`、`.las`、`.laz`，M6 起），进入"文件夹模式"。**打开单个文件**：进入"单文件模式"，列表里只有这一个文件；**Browse Enclosing Folder** 切换到它所在的文件夹，并保持选中这个文件。
- **打开新的工作区时**：清空 `visible`、`overlayVisible` 和 `selected` / `requested` / `displayed`，`workspaceEpoch` 递增；保留当前的显示模式和着色模式。
- 用 `std::filesystem::recursive_directory_iterator`，打开 `skip_permission_denied`，不进入指向目录的符号链接（指向文件的符号链接照常列出）；跳过以 `.` 开头的隐藏文件和目录，以及 `.app` 等 macOS 包目录（核心不能询问系统，按扩展名清单判断，见 `Core/src/workspace/Scanner.cpp`）；扩展名不区分大小写。
- 每个文件只读文件头。后台并发读取（限制并发数，比如 8），分批把结果交回主线程，边扫描边更新列表。列表的选中状态跟随 `FileId`，扫描中途插入新文件不会让选中项跳到别的文件上。

**多来源工作区与刷新范围**：

- 侧栏拖入文件追加到 Added Files，视口拖入时进入 Overlay 并显示追加项。重复拖入同一规范路径时按文件大小和修改时间检查版本，复用原 `FileId`，保留活动点云、相机和手选转动中心。
- 视口拖入文件夹时立即进入 Overlay。异步扫描各批次返回时遵从用户最新的显示模式；切回 Single 后只追加列表项。
- 仅对明确打开或追加的文件夹做递归扫描。单文件工作区追加其他文件夹后，原文件仍按单个路径刷新；用户主动添加原父目录时才扩大扫描范围。

**刷新与改写检测（必须，M2）**：

- **自动刷新（M7）** 默认开启，可在设置中关闭，重启后保留。App 用 FSEvents 监听文件夹分组、单独引用文件的父目录及 Added Files 符号链接的目标目录（9.2）。只有点云文件（`.pcd` / `.las` / `.laz`）、文件夹变化及需重新扫描的通知才触发刷新。
  - 未在遍历目录时，核心将刷新定在最后一次相关通知后 0.3 s 与本轮首次通知后 2 s 中更早的时刻。2 s 限制去抖等待时间，FSEvents 投递、主线程调度、扫描和解码另计。
  - 遍历中收到变化时保留当前扫描，全部排队的目录遍历完成后再安排一次 0.3 s 的补刷。手动刷新或打开新工作区会清除旧的待刷新状态。自动刷新沿用 ⌘R 的规则，不抢焦点，不重置视角。
- **⌘R（Reload Folder）**：刷新所有文件夹分组，逐个检查单独打开的文件和 Added Files。每组按路径匹配已有条目，保持原来的 `FileId`；新增的文件插入列表，消失的文件移除，其缓存按 7.3 延迟释放。如果被移除的是活动点云：单云模式选中列表中相邻的文件；多云模式把它从可见集合移除，活动点云按 8.8 的规则转移。
- Added Files 改写后失效旧文件头、缓存、可见图层和对应的拾取记录，丢弃旧版本的异步结果，重新加载可见项。加载失败或取消后清除过期图层，保留其余点云。已删除的外部文件重新拖入后按新版本加载。
- **选中文件时检查是否被改写**：每次活动点云改变或打开显示开关时，检查文件的大小和修改时间。
  - 单击已经选中的行也算再次选中：同样检查是否被改写，读取失败的文件按下面的规则重试，被 Esc 取消的加载重新开始。这不算一次切换：不经过去抖，也不推迟下一次切换。文件正因为被改写而重新加载时，再次选中不会让加载从头开始。
  - 缓存命中时先立即显示，同时在后台 stat 一次；发现 `sourceRevision` 不一致时，使旧缓存失效（GPU 资源延迟释放），重新读文件头并加载，HUD 短暂提示 "File changed · reloading"。
  - 缓存未命中时，按 8.1 的正常加载流程处理（读取前后都会检查）。
  - 读取失败的文件也记下当时的 `sourceRevision`。再次选中时如果 revision 已经变化（多半是之前读的时候还没写完），清除失败状态并自动重试；revision 没变则直接显示之前的错误。
  - stat 放在后台线程做，避免网络盘卡住界面；结果按版本号校验。

**排序**：按相对路径做自然排序，规则尽量接近 Finder：不区分 ASCII 大小写，连续数字按数值比较（`T2` 排在 `T10` 前面），其他字符按 UTF-8 字节比较。自己实现，不引入 ICU。

**搜索**（v1 只搜文件名和相对路径）：不区分 ASCII 大小写；非 ASCII 字符（比如中文）按原样匹配；空格分隔多个关键词（也接受中文输入法的全角空格 U+3000），要求所有关键词都出现在相对路径中（AND 关系）；返回文件名里所有匹配片段的位置，由 App 负责高亮。过滤后的结果就是导航列表。过滤条件变化时：

- **单云模式**：如果当前文件还在结果里就保持选中，否则选中第一个结果（按切换策略处理相机）。
- **多云模式**：不改变活动点云，也不改变可见集合。不匹配搜索条件的可见点云固定显示在列表顶部的 Visible 分组里（`FileRow.pinned`），保证随时可以关掉它们的显示开关。

**导航（单云模式）**：

```
navigate(target, keepView):    // ↑/↓ 时 target 是导航列表中的相邻项（两端停住，不循环）；单击列表行时是那一行
  viewRequestId += 1；selected = target；visible = {target}
  如果 target 已经在 GPU 端就绪（缓存命中，M4）：
    立即显示（不经过去抖），按相机策略处理（见 8.7）；后台检查是否被改写（见上）
  否则如果 target 正在预读：这个预读直接转为当前请求（去抖期间也一样）
  否则：
    requested = target；视口继续显示 displayed（变暗）；HUD 显示 "Loading target · showing displayed"
    如果距离上一次切换已经超过 80 ms：立即发起加载
    否则：等到 80 ms 内没有新的切换再发起（只合并快速连按，单独按一次不用等）
    加载请求带上当前 viewRequestId
  过时的加载：文件在新的预读范围内、并且是完整加载的，降级为预读继续；否则取消（M4，见 8.4）
  当前文件显示后再安排预读

processPendingEvents()（主线程，每次处理的事件数量有上限，没处理完时再发一次 PendingWork）：
  先执行已经到期的定时任务（去抖、长按、恢复完整绘制等）
  对每个完成的加载结果：
    workspaceEpoch 或 sourceRevision 不匹配 → 丢弃
    能放进缓存（预算允许）→ 放进缓存
    对应活动点云、并且 viewRequestId 匹配 → 发布到视口（displayed = selected），按相机策略处理一次
    对应非活动的可见点云（多云模式）→ 就绪后直接参与绘制，不触发相机策略
    否则 → 只留在缓存里
```

多云模式下的导航规则见 8.8。

### 8.4 加载与内存（`loading/`）

**加载状态**：`discovered → metadataReady → decoding → publishing（上传中）→ ready`，以及终止状态 `failed`、`cancelled`、`stale`（文件在读取中被改写）。Metal 上 `publishing` 几乎立即完成，但状态机里必须保留这一步。M4 的实现里每个加载任务依次经过：（需要时）重读文件头 → 等内存 → 解码 →（需要时）换小缓冲区 → 上传中 → 就绪，最后进入视口、进入缓存，或者以失败 / 取消 / 过期结束。

**线程**：一个小的线程池，解码 2 个线程，扫描文件头和 stat 8 个线程，基于 `std::thread` 和原子取消标志。按 ADR-013，工作线程只产出结果，不修改核心状态。同一时间最多一个当前请求和一个预读在解码；被取消的任务在工作线程返回之前仍然占着它的内存。

**取消（必须）**：
- 按 Esc 时，**先让当前的显示请求失效**（`viewRequestId` 递增），**再**请求后台取消。只设置取消标志不够，因为结果可能已经完成并进入了事件队列。
- 取消不能在主线程上等待解码结束。被取消的任务要释放已申请的内存：还在解码的，等工作线程返回时释放；在上传中（还没被任何帧使用）的，立即释放。

**峰值内存预算（必须）**：

- 总预算默认 min(2 GiB, 物理内存的 12%)，可以在设置窗口里修改（M7：256 MiB 到物理内存的 75%，按 0.25 GiB 调整；调小时先丢掉预读的点云，仍然超出就清空缓存，视口里的点云不受影响）。
- **启动任何解码任务之前，先按预计峰值预留额度。** 峰值可以从文件头算出来，包括：输出缓冲区（点数 × 每点字节数）、binary_compressed 的压缩块和解压缓冲区（文件里写明了两者的大小）、读取块和块号映射等临时区、索引映射（`estimateDecodePeakBytes()`）。块级打乱在解码时直接完成，不需要打乱临时区（ADR-021）。
- 预算要覆盖：当前显示的点云、加载期间保留的旧点云、正在解码的输出和临时区、已完成但还没处理的结果、已被缓存淘汰但 GPU 还在使用的资源。
- 额度不够时：先淘汰缓存中既不可见、也不在视口中显示、也不是当前请求的点云；还不够就推迟或放弃预读。**可见点云和视口中正在显示的点云（包括加载期间变暗显示的旧点云）不能被淘汰。**
- "前后各预读 2 个文件"只是候选范围，实际启动几个由预算决定。
- 统一内存（Apple Silicon）上，同一份共享分配只计一次；以后如果有独立显卡的后端，CPU 内存、显存、上传暂存区分别计算（由分配器的 `memoryModel()` 决定）。
- **记账（M4 确定）**：已用 = 分配器里的全部分配（包括已经释放、GPU 可能还在用的）+ 显示点云的索引映射；预留 = 进行中解码的临时区（预计峰值减去已经分配的输出缓冲区）。性能面板显示已用 / 预留 / 总额。
- **判断和等待（M4 确定）**：是否完整加载、淘汰哪些缓存、子集有多大，都按"留下来的内存"计算，不算正在释放的分配和已取消的任务（它们很快就会离开）；但解码要等这部分内存真正释放后才开始，所以已用 + 预留始终不超过总额，判断结果也不受 GPU 什么时候用完旧缓冲区影响。
- **淘汰顺序（M4 确定）**：先淘汰预读范围以外的缓存，按最近一次显示或预读完成的时间，最久的先淘汰；再淘汰预读范围以内的，按预读优先级倒序（−2、+2、−1、+1）。当前请求可以淘汰全部不受保护的缓存，还不够就先取消预读，再加载子集。预读不能为了给自己腾地方而淘汰优先级比自己高的缓存，腾不出来就不预读。
- **子集（M4 确定）**：当前请求放不下时，加载留下来的内存能放下的最多整块（8.1）。多云模式下只有唯一的可见点云才加载子集，否则拒绝打开显示开关（8.8）。子集点云不放进缓存：切走就释放，再选中时按当时的额度重新加载。预读跳过会被加载成子集的文件。binary_compressed 连一块都放不下（压缩块和解压缓冲区本身就超出）时报错 `ExceedsMemoryBudget`，并给出至少需要的内存。

**预读（M4 确定）**：

- "前后"指过滤后的导航列表里的相邻项；多云模式下不预读，空出来的解码位置用来加载非活动的可见点云（8.8）。
- 当前文件显示之后才开始预读，同一时间只有一个，顺序是 +1、−1、+2、−2（+ 是上一次移动的方向），只用空闲的解码线程；已经在缓存里的、读取失败过的、文件头还没读到的跳过。
- 切换文件时：正在进行的请求如果在新的预读范围内、并且是完整加载，降级为预读继续，否则取消；目标文件正在预读时，这个预读直接转为当前请求；预读范围以外的预读取消。
- 侧边栏只有用户请求的文件显示转圈，预读不显示；多云模式下用户打开了显示开关、正在加载的点云也算用户请求（8.8）。

**内存压力**：App 监听系统通知（`DispatchSource.makeMemoryPressureSource`），调用 `onMemoryPressure`：warning 时清掉预读的缓存（预读进来、还没显示过的），取消进行中的预读并暂停预读；critical 时清掉全部缓存，只保留可见点云和视口中正在显示的点云；恢复正常后继续预读。

**无效点很多的点云（M4 确定，ADR-021）**：压实后无效点超过容量的 25% 时，在发布给 GPU 之前，在解码线程上把有效点拷到大小合适的新缓冲区；前提是预算能同时容纳新旧两块，不够就不换。旧缓冲区从未发布，立即释放。

**错误与反馈**：加载失败时，列表条目显示警告图标，视口显示错误信息，App 不能崩溃。加载超过 300 ms 时，视口显示一个不打扰的进度指示（显示已解码的比例：进度环逐渐填满，旁边写出整数百分比，解码完成前最多显示 99%；比例还不知道时只转圈；300 ms 由核心的定时任务判断）。单云模式下，视口显示的不是选中的文件时（加载中、按 Esc 取消后、选中的文件读取失败时），旧点云一律保持变暗（多云模式不变暗，见 8.8）；按 Esc 取消后 HUD 显示 "Loading cancelled"，读取失败时显示 "Failed to load A · showing B" 和失败原因。

### 8.5 按键与指针映射（`input/`）

| 按键 | 作用 |
|---|---|
| ⌘O | 打开文件夹 |
| ⇧⌘O | 打开单个点云文件 |
| ⌘R | 刷新所有文件夹和单独添加的文件（Reload Folder），见 8.3 |
| ⇧⌘↑ | 单文件模式下，切换到这个文件所在的文件夹 |
| ↑ / ↓ | 单云模式：切换到上一个 / 下一个文件，按 8.7 的策略处理相机。多云模式：在可见点云之间切换活动点云，见 8.8 |
| ⌘↑ / ⌘↓ | 单云模式：切换文件，强制保持当前视角。多云模式：同 ↑ / ↓ |
| ← / → | 绕转动中心水平旋转。按下立即转 5°（设置窗口可改为 1–45°，M7）；按住超过 200 ms 后以约 90°/s 平滑连续旋转，松开即停。用按下和松开事件驱动，忽略系统的按键重复，连续旋转由核心的定时任务和连续绘制驱动 |
| O | 切换单云 / 多云模式 |
| 单击列表中的文件 | 单云模式：切换到这个文件，按 8.7 的策略处理相机。多云模式：设为活动点云（隐藏的文件会自动变为可见），画面不动 |
| 双击列表中的文件 | 设为活动点云，并执行 Fit Active |
| P | 进入"拾取转动中心"模式，规则见 8.7 |
| ⇧P | 把屏幕中央附近的点设为转动中心（画面不动） |
| ⌥P | 恢复活动点云默认转动中心（画面不动） |
| 双击视口中的点 | 等同于"P + 单击"（⌥ + 双击：同时移到屏幕中央） |
| ⌘F | 聚焦搜索框（App 处理） |
| 在搜索框里按 ↓ 或 Return | 焦点移到结果列表（App 处理） |
| Esc | 在搜索框里：清空搜索，焦点回到列表（App 处理）；在"拾取转动中心"模式下：退出该模式；在其他地方：取消当前加载 |
| F | Fit Active（用稳健包围盒） |
| ⌥F | Fit Active（用完整包围盒） |
| ⇧F | Fit Visible（所有可见点云） |
| R | 重置视图 |
| 1 / 2 / 3 / 4 / 5 | 着色模式：Height / Intensity / RGB / Label / By Cloud |
| + / − | 增大 / 减小点的尺寸 |
| H | 显示 / 隐藏 HUD |
| ⌥⌘I | 显示 / 隐藏 Inspector |
| ⌥⌘P | 显示 / 隐藏性能面板 |

（表中的 ⌘ 在核心里是 `Primary` 修饰键。菜单里怎么显示由 App 决定。）

- **派发规则（必须，见 ADR-017）**：带 ⌘ 的字母快捷键（⌘O、⇧⌘O、⌘R、⌘F、⌥⌘I、⌥⌘P）只注册为菜单快捷键，由菜单调用 `Engine::perform`（⌘F 由 App 直接处理焦点）。其余按键（方向键、⌘↑/⌘↓、⇧⌘↑、单字母、数字、+/−、Esc）只经过 KeyboardRouter 交给 `Engine::handleKey`；菜单里对应的命令不注册快捷键，可以在菜单项标题里写出按键，或者在 Help 菜单里列出快捷键表。
- **按键识别**（在 App 的 KeyboardRouter 里完成）：字母和数字键按 `charactersIgnoringModifiers` 识别（兼容不同键盘布局）；方向键和 Esc 按 keyCode 或特殊键识别；`Plus` 同时对应 `=`、`+` 和小键盘的 `+`，`Minus` 同时对应 `-` 和小键盘的 `-`。
- 映射逻辑是纯函数：`(Key, 修饰键, 焦点, 模式) → Action 或"不处理"`，可以单独测试。带修饰键的组合和单独的方向键要区分处理。
- 焦点是文本框或模态窗口时，一律返回"不处理"，避免打字时误触快捷键（搜索框里的按键由 App 处理）。
- **指针**：左键拖动旋转；右键拖动（含系统识别为右键的双指按下拖动）或 Shift + 左键拖动平移；右键拖动按相邻画布物理像素位置计算位移；滚轮缩放。触控板（`precise = true`）：双指滑动旋转；Shift + 双指滑动平移；双指捏合缩放。App 负责区分滚轮和触控板，核心负责决定做什么。按下后移动不超过 3 px 就松开算单击，否则算拖动（P 模式下据此区分拾取和旋转）。

### 8.6 渲染场景（`render/`，必须）

核心里的渲染模块只负责生成 7.3 的 `RenderSceneSnapshot`，不调用任何 GPU API。

**相对相机的变换**：

```
CPU（每帧、每个参与绘制的点云）：
  offset = cloud.originWorld − camera.eyeWorld      // double 相减
  originRel = float3(offset)                        // 相减之后才转 float
  viewRotation = 只含旋转的 3×3 视图矩阵
  projection = 投影矩阵（reverse-Z）

顶点着色器（后端）：
  pRel  = position[vertex_id] + originRel
  pView = viewRotation * pRel
  clip  = projection * float4(pView, 1)
```

- 视图矩阵里不能包含大的平移量，也不能把大平移拆成几个 float 矩阵相乘。
- **深度**：reverse-Z（清空值为 0，比较函数用 `greater`；多云模式下第一个绘制的点云用 `greater`，之后的点云用 `greater-equal`，绘制顺序见 8.8），投影用无限远平面，深度格式 `depth32Float`。近平面固定为一个很小的值（比如 1 cm）：在 reverse-Z 加浮点深度的组合下，这几乎不损失深度精度，也不会误裁掉任何点，因此不需要根据包围盒动态估计近平面。reverse-Z 改善的是深度精度，不能修复已经量化的顶点坐标。
- **按需重绘**：只在相机、数据或设置变化时重绘（核心发 `NeedsRedraw` 事件）；动画期间 `wantsContinuousRedraw()` 返回 true。"停止交互 150 ms 后恢复完整绘制"这类行为由核心的定时任务驱动（见 7.2 和 ADR-018），不能依赖碰巧还有下一帧。
- **点**：用 `[[point_size]]` 绘制。点大小以屏幕点（pt）为单位，默认 2 pt，可以用 +/− 在 1–8 之间调整。像素尺寸不超过约 3 px 时直接画方点；更大时在片元着色器里根据 `[[point_coord]]` 裁成圆形。原因：`discard` 会削弱 Apple GPU 的隐藏面消除，上千万个小点全部 discard 可能拖累帧率。阈值以实测为准（M3 实测：4–8 px 下方点和圆点的帧时间差别在测量波动以内，保留 3 px，见 `docs/perf.md`）。（以后如果做 Vulkan 后端，要先查询 `largePoints`、`pointSizeRange`、`pointSizeGranularity`；不支持大点时改用四边形或限制可选的点大小。）
- **着色模式**（文件里没有对应属性时，界面上置灰）：
  1. **Height**：用稳健包围盒的 z 范围映射到 Turbo 色带。Turbo 两端最暗的深紫和深红在深色背景上看不清，只用 t ∈ [0.09, 0.93] 这一段。
  2. **Intensity**：先按 2%–98% 分位数拉伸，再映射为灰度。最暗端是 sRGB 0.35 的灰，不用纯黑，否则在深色背景上看不见。
  3. **RGB**。文件有颜色时默认用这个模式，否则默认用 Height。
  4. **Label**（优先级低，实现最简单的版本即可）：按类别值使用固定的分类调色板（64 色，类别值对 64 取余，相邻的值颜色差别大）；另提供 ASPRS 预设（13 地线、14 导线、15 杆塔、16 绝缘子等连接件用醒目的颜色，0 和 1 用灰色，其余标准类别用常见的配色，大于 255 的值用分类调色板）。默认 **Automatic**（M7）：每个点云按自己的格式选，LAS 用 ASPRS 预设（LAS 规范把 classification 定义为 ASPRS 类别），PCD 用分类调色板，多云模式下 LAS 和 PCD 混合时各用各的；在 View ▸ Color ▸ Label Colors 里可以改成 Categorical 或 ASPRS Classes（所有点云都用选定的那个），不设快捷键。色标按活动点云的调色板显示（ASPRS 时写英文类别名）。
  5. **By Cloud**：每个点云一种颜色（按 FileId 从分类调色板取色，同一个工作区里不变），只影响显示。多云模式下对比原始点云和提取结果时很有用。色标只在多云模式且侧边栏收起时显示，列出可见点云的文件名和颜色（见 8.8）。
- **着色偏好（M3 确定）**：用户选的着色模式作为偏好记住，初始偏好是 RGB。每个点云实际用的模式：点云有偏好对应的属性就用偏好，否则有颜色就用 RGB，再没有就用 Height。多云模式下每个可见点云各自按这个规则选模式；工具栏、菜单和色标显示活动点云的模式。按下当前文件没有的模式时，toast 提示（比如 "This file has no intensity"），但仍然记住这个选择。打开新的工作区时保留偏好（8.3）。所有点颜色相同的文件（比如导出时没着色、RGB 全是 65280 的白色）也算有颜色，照常默认 RGB，不回退到 Height：按文件的真实属性显示能直接暴露"导出时没着色"的问题，用户随时按 1 切到 Height（M6 收尾发现，维护者 2026-12-17 决定）。
- **色带范围**由所有参与绘制的点云共用：单云模式就是这一个点云，多云模式取所有可见点云范围的并集（Height 用稳健 z 范围，Intensity 用 2%–98% 分位数）。这样同一高度在不同点云里颜色相同，色标只有一套数值。
- **色带和调色板只在核心里定义一份**：GPU 后端启动时把它们传进 GPU，App 画色标时用快照里给出的颜色采样。
- **Label 的色标**列出活动点云里实际出现的类别和点数。这个统计在解码时对全部有效点计数，不用抽样（稀有类别比如 16 不能漏）；ASPRS 预设下类别名用英文标准名（LAS 1.4 R15）。
- **点预算**：凡是让相机连续变化的操作都计入点预算（拖动旋转和平移、按住 ← →、滚轮和捏合缩放、惯性旋转、"更换转动中心并居中"的动画；M4 确定）。这期间所有参与绘制的点云**共享**每帧最多 N 个点的预算（默认 300 万，设置窗口里可改为 50 万–2000 万，核心接受 10 万–5000 万，M7），按各点云的已加载点数按比例分配，每个点云只画前若干个点；停止 150 ms 后画全部点。切换文件后新点云的第一帧也按交互帧处理：受点预算限制，150 ms 后再画全部点（M4 补充）。
- **加载中**：按 ADR-010，单云模式下旧点云以降低亮度的方式绘制（比如亮度乘 0.35），直到新点云就绪。多云模式下不变暗（8.8）。
- **画布主题**（PR #5，2026-12-17）：深色和浅色两套，由 App 按 9.4 的 Canvas Background 解析后交给核心（`setCanvasTheme`）。深色背景是从 `#1C1F26` 到 `#0E1014` 的竖向渐变；浅色是从 `#D9DCE1` 到 `#CCD0D7` 的竖向渐变，中央略亮（径向 6%）。色带、调色板、转动中心标记和方向轴的颜色每套主题各一份，都在核心的 `ColorTables` 里定义，GPU 后端启动时两套都传进 GPU，快照只带主题：浅色下 Height 用 Turbo 的 t ∈ [0.03, 0.97] 并压暗高亮度的青、黄段，Intensity 反过来从浅灰（0.72）到深灰（0.08），分类和 ASPRS 调色板压暗，保证在浅灰背景上看得清。右下角画一个小的 XYZ 方向轴；转动中心标记按 8.7 的规则显示。这些都在 GPU 上画。
- **EDL（Eye-Dome Lighting，M7）**：可选的后处理，让没有颜色差别的点云（单色、全白）也能看出形状。点画完后，对每个有点的像素取半径 1 pt（乘缩放倍数）处 8 个方向的邻居，计算邻居比它近多少（reverse-Z 深度的 log2 差，只算更近的；邻居是背景时算固定的 0.004，勾出轮廓），按 `exp(−300 × 平均差)` 压暗这个像素。背景不变；视口外（面板后面、窗口边缘）的邻居不算边缘；转动中心标记和方向轴在 EDL 之后画，不被压暗。深浅两种画布用同一套参数。实现是同一个颜色目标上的第二个渲染 pass：第一个 pass 保留深度（深度附件要能被着色器读取），第二个 pass 用混合把像素乘以压暗系数，不需要额外的颜色缓冲区。开关在 View ▸ Eye-Dome Lighting 和 Inspector 的 Display 分组，不设快捷键，默认关，保存到下次启动（9.4）。交互时的点预算帧也做 EDL。拾取不受影响。

### 8.7 相机与转动中心（`camera/`，必须，见 ADR-009、ADR-024）

**状态：相机位姿和转动中心分开存储**

```cpp
struct CameraState {                    // 坐标和姿态用 double
  Vec3d eyeWorld;                       // 相机位置
  double yaw, pitch;                    // Turntable 无滚转，pitch 限制在 ±89° 内
  bool freeOrientation;                 // 启用自由姿态时由四元数确定朝向
  Quatd orientation;
  double fovY;
  Vec3d pivotWorld;                     // 转动中心，和相机位姿相互独立
  PivotSource pivotSource;              // ActiveCenter / Picked / ScreenCenter / VisibleCenter
};
```

相机不一定"看着"转动中心，转动中心可以在屏幕上的任何位置，甚至在屏幕外。只有这样，才能做到"更换转动中心时画面不动"。

**切换旋转方式** 保留缩放距离和转动中心。普通无滚转视角来回切换时画面保持稳定。从 Trackball 切回 Turntable 时滚转归平，接近垂直的视角还会应用俯仰角限制，不重新取景。

**操作**：旋转、缩放、更换转动中心（保持画面）这三种操作都要保证转动中心在屏幕上的投影位置不变；平移时转动中心的世界坐标不变，它在屏幕上的投影跟着光标移动；"居中"会把转动中心移到屏幕中央。

| 操作 | 做法 |
|---|---|
| Trackball 拖动或双指滑动（默认） | 将前后位置映射到虚拟轨迹球，用同一四元数增量旋转朝向和 `eye − pivot`，允许滚转 |
| ← / → | 两种模式下均绕经过转动中心的世界 Z 轴旋转，使用键盘旋转步长 |
| Turntable 拖动或双指滑动 | 把相机位姿整体绕转动中心旋转：先绕"经过转动中心、方向为相机右向量"的轴转 Δpitch，再绕"经过转动中心的世界 Z 轴"转 Δyaw，合起来记作 R。位置：`eye' = pivot + R·(eye − pivot)`；朝向：`yaw += Δyaw`、`pitch += Δpitch`。pitch 被限位时，只应用允许的那一部分 |
| 平移 | **只移动相机位置**（在屏幕平面内），转动中心的世界坐标保持不变。移动量按转动中心的深度换算，使转动中心在屏幕上正好跟着光标走（像抓住场景拖动）。转动中心在相机背后或深度不可用时，改用视锥内离视线最近的可见点云稳健中心的深度。平移可能把转动中心移出屏幕，由下面"转动中心不在屏幕上时"的规则处理 |
| 缩放（滚轮、捏合） | 相机沿"相机 → 转动中心"的连线前后移动，距离按比例缩放。距离降到下限（取 1 cm 和活动点云半径的千分之一中较大的那个；活动点云半径 = 稳健包围盒的半对角线，与 Fit Active 相同）后继续放大时，相机和转动中心一起沿视线前移，保持下限距离，避免缩放卡住（此时转动中心的来源改为 `ScreenCenter`）。持续放大最终会穿过原来的点，这是有意的，为了在密集点云里还能继续前进；但前进很慢：到达下限后滚轮每格只前进下限距离的约 11%（测试要求不超过 12%），要连续滚 9 格左右才会越过原来的点 |
| 更换转动中心，保持画面 | 只改 `pivotWorld`，相机位姿不变，画面完全不动 |
| 更换转动中心并居中 | 保持朝向不变，平移相机，使新的转动中心落在屏幕中央，相机到它的距离保持不变；用 200 ms 左右的缓动动画 |

- 每一帧的视图矩阵都由 `eye + yaw + pitch` 直接算出；位姿用上表中的解析公式更新，不要逐帧累积矩阵。
- 转动中心改变时，在视口里画一个小标记（比如十字加小圆），显示 1 秒后淡出；旋转、平移、缩放的过程中也显示。设置窗口的 Pivot marker 可以改成 Always Show（M7：一直显示，转动中心在视锥内时每帧都画）。

**默认转动中心**（`pivotSource`，优先级从高到低）：

1. **用户指定的点**：`Picked`（由 P 或双击设置）或 `ScreenCenter`（由 ⇧P 或下面的自动拾取设置）。一直有效，直到按 F / ⌥F / R、活动点云改变、触发了取景，或者被新的拾取替换。平移不改变它。
2. **用户明确要求的可见集合中心**（`VisibleCenter`：由 ⇧F 设置）：一直有效，直到按 F / ⌥F / R 或活动点云改变。
3. **活动点云稳健包围盒的中心**（`ActiveCenter`，默认）：打开第一个文件、按 F / R、活动点云改变时，都回到这个来源。
4. 没有任何数据时用世界原点，只作占位。

- **严禁**把"所有已加载文件的包围盒并集中心"当作默认转动中心；不可见的点云（即使已缓存）不能影响相机。
- **转动中心不在屏幕上时**：开始一次旋转或缩放（按下鼠标、按下 ← →、一次滚轮或捏合手势的第一个事件；距离上一个滚轮事件超过 150 ms 的事件算作新手势的开始）时，如果转动中心不在视锥内或在相机背后，先自动执行一次屏幕中央拾取，把找到的点设为转动中心（`ScreenCenter`，画面不动），再开始操作。查找顺序：
  1. 屏幕中央 15×15 像素内的点；
  2. 没有命中时，扩大到 61×61 像素（第 1、2 级用一次 61×61 的拾取渲染完成：核心先在中央 15×15 里选，没有再看整个窗口，结果与分两次渲染相同，见 7.3）；
  3. 仍然没有时，取视线上的一点，它到相机的距离等于"视锥内离视线最近的可见点云的稳健中心"到相机的距离；
  4. 视锥内没有任何可见点云时，才用原转动中心的距离。

  不能把原转动中心的距离当作第一兜底：两个点云相距很远时，这个距离可能有上千万米，一转视角就甩飞。设置窗口里可以关掉这个行为（M7：关掉后旋转和缩放直接绕原转动中心进行）。

  拾取结果回来之前，这次手势的旋转量和缩放量先累积起来，结果回来后先换转动中心（画面不动），再应用累积的量；250 ms 内没有结果时按上面的兜底处理。用户发起的拾取（P、⇧P、双击）还在等结果时，不发起自动拾取。**不做** CloudCompare 那种"一直自动拾取屏幕中央"的模式，避免用户手动设置的转动中心被悄悄覆盖。

**拾取转动中心**（参考 CloudCompare 的 P 键）：

- **P**：进入"拾取转动中心"模式。光标变成十字（`UiSnapshot.pickingPivot`），HUD 提示用户单击一个点。下一次单击视口里的点，就把它设为转动中心（画面不动），然后自动退出这个模式；⌥ + 单击时同时把它移到屏幕中央。单击在空白处时提示 "No point here"，留在这个模式里；按 Esc 或再按一次 P 退出。在这个模式下，拖动仍然可以旋转视图（单击和拖动按 8.5 的 3 px 阈值区分）。
- **⇧P**：直接把屏幕中央附近的点设为转动中心，画面不动。
- **⌥P**：恢复当前活动点云的默认转动中心（稳健包围盒中心，`ActiveCenter`），保持当前相机位姿和画面不动；同时退出 P 模式，取消未完成的拾取和延迟动作，停止居中动画并保留最后绘制帧。HUD 短暂提示已重置。已确认拾取点的源记录继续回读，仅更新 Inspector。
- **F / ⌥F / ⇧F / R**：取景或重置优先于未完成的点击拾取、自动拾取和延迟的旋转或缩放。旧拾取回调和超时不能再次移动相机。已确认点的源记录回读成功或失败时 Inspector 都退出读取状态。
- **双击**：等同于"P + 单击"；⌥ + 双击时同时居中。
- **拾取不会改变活动点云**：在 A 是活动点云时双击 B 上的点，转动中心移到这个点，活动点云仍然是 A。活动点云只由列表决定。
- 设置成功后，HUD 短暂显示这个点的显示重建坐标（点云原点 + 局部坐标，double）。拾取按 7.3 的协议完成。

**取景**：

- **Fit Active（F）**：用活动点云的稳健包围盒算出中心和半径（半对角线，不小于 1 m，保证单点或极小的点云也能正常取景）；保持当前朝向，把相机沿视线方向放到"留 1.2 倍余量、能完整显示包围盒"的最小距离处（根据垂直、水平视场角和视口宽高比计算）；转动中心设为这个中心（`ActiveCenter`）。**⌥F** 同样操作，但用完整包围盒。活动点云没有任何有效点时，HUD 显示 "No points"，相机和转动中心都不变。
- **重置视图（R）**：恢复默认朝向，然后执行 Fit Active。默认朝向：pitch 俯视 35°；yaw 让活动点云的 XY 主方向（8.1 统计量）在屏幕上呈水平方向，这样不管电力线走廊朝哪个方向都会横向展开；主方向不明显时，退回到让稳健包围盒在 XY 平面上较长的边呈水平方向。
- **Fit Visible（⇧F）**：用所有可见点云稳健包围盒的并集取景，转动中心设为并集的中心（`VisibleCenter`）。注意："可见"不等于"在当前屏幕里"：两个相距很远的点云同时取景，相机就要拉得很远，它们在屏幕上都会变小。这个设计保留它们真实的坐标关系。

- **视口尺寸变化**：初始取景或重新取景后，沿用上次取景的包围盒，按视口宽高比调整距离，保留朝向和当前转动中心。用户旋转、平移、缩放或拾取转动中心后，保持手动视角，直到下次取景。保持视角切换文件时延续原来的自动或手动状态。

**单云模式下切换文件时的相机策略**（ADR-008）：

- **第一个打开的文件**总是执行 R。
- **⌘↑ / ⌘↓** 永远保持当前视角。
- **↑ / ↓ 和单击列表行**按设置中的策略处理（双击列表行总是执行 Fit Active）：
  - **Smart**：用**视口里最后实际显示的点云**和新点云的稳健包围盒（double）计算 `separation = |c1 − c2| / max(r1 + r2, ε)`。`separation > 3` 视为"不同区域"，执行 Fit Active；否则保持视角。另外，如果新点云的稳健包围盒完全不在当前视锥内，也执行 Fit Active。快速连续切换时一闪而过、从未显示过的中间文件不参与判断；新点云没有有效点时保持视角。判定结果必须是确定的。
  - **Always Frame（默认）**：每次都执行 Fit Active（保持当前角度）。
  - **Keep View**：每次都保持视角。
- 每次切换后，`HudInfo.toast` 短暂说明实际采取的动作：Framed · different area（Smart，separation 超过阈值）、Framed · out of view（Smart，新点云完全不在视锥内）、Framed（Always Frame 或双击列表行）、Kept view。第一个文件执行 R 时、同一个文件因改写重新加载时不提示。
- 阈值 3 是经验值，仅选择 Smart 时可在设置窗口里调整（M7：0.5–20，按 0.5 调整），并且有对应的单元测试。
- **保持视角时**：相机位姿不变；转动中心改为新活动点云的稳健中心（`ActiveCenter`），画面不会因此移动。

### 8.8 多点云（单云 / 多云模式，必须，见 ADR-016）

| 模式 | 适合的场景 | ↑ / ↓ 的行为 |
|---|---|---|
| **单云模式**（默认） | 像浏览照片一样逐个检查文件 | 切换文件，同时只显示当前这一个 |
| **多云模式** | 对比原始点云和算法结果 | 在**当前可见**的点云之间切换活动点云（按列表顺序，跳过隐藏的文件，到两端停住、不循环），其他点云的显示开关保持不变 |

**多云模式的规则**：

- 每个文件旁边有显示开关，可以单独显示或隐藏。点击显示开关只切换显示，不改变活动点云。
- **单击列表中的文件**：把它设为活动点云；如果它是隐藏的，同时把它变为可见（点击表示"我要看它"）。
- **活动点云永远只有一个，并且一定是可见的。** HUD、Inspector、默认转动中心、F 都只看它。
- **隐藏活动点云时**：活动点云自动交给列表中离它最近的另一个可见点云；如果没有其他可见点云，视口为空，HUD 提示 "No visible clouds"。
- **切换活动点云时，画面保持不动**，转动中心改为新活动点云的稳健中心。多云模式下是在同一个空间里对比，自动取景只会打断用户；想重新取景就按 F 或 ⇧F。
- **打开显示开关时**，如果这个点云还没加载，就按 8.4 加载；如果会超出内存预算，拒绝并提示用户先隐藏其他点云。
- **搜索**：改变搜索条件不改变活动点云和可见集合；不匹配的可见点云固定在列表顶部的 Visible 分组里（见 8.3）。
- **PCD 没有坐标参考系**，多个点云同时可见时，HUD 提示 "Alignment not verified"：位置按文件里存的坐标显示，本程序不做配准。

**多云模式的细则（M5 确定）**：

- **没有可见点云时**（视口为空），打开某个文件的显示开关，这个文件同时成为活动点云。
- **列表顺序**：↑/↓ 和"离它最近的另一个可见点云"都按侧边栏当前的行顺序计算（Visible 分组在最前，然后是导航列表）。隐藏活动点云后，往上和往下距离相同时取下面那个。
- **内存不够时**：只要还有其他可见点云，放不下完整点云的文件不加载子集，直接拒绝：显示开关保持关闭，toast 提示先隐藏其他点云（`NotEnoughMemory`）。单击一个放不下的隐藏行也一样：拒绝，活动点云不变。只有它会成为唯一的可见点云时，才像单云模式那样按 8.4 加载子集。判断用 8.4 的预计峰值，加上其他可见点云已经占用或预计占用的内存（包括还在排队加载的），缓存里的其他点云可以淘汰。文件头还没读到、算不出峰值时，先打开显示开关，到加载开始时再判断，放不下就关掉显示开关并提示。
- **加载**：多云模式不预读，空出来的解码位置用来加载非活动的可见点云，按列表顺序一次一个；活动点云的请求优先，两者合起来仍然遵守 8.4 "最多一个当前请求和一个其他任务"在解码。非活动可见点云的加载结果只按 `workspaceEpoch`、`sourceRevision` 和"仍然可见"校验，不看 `viewRequestId`，就绪后直接参与绘制，不触发相机策略。正在后台加载的可见点云被设为活动点云时，这个任务直接转为当前请求。关掉显示开关时，它的加载取消，已就绪的点云进缓存。
- **转圈**：侧边栏里，活动点云和用户打开了显示开关、正在加载的点云都显示转圈。
- **不变暗**：多云模式下所有可见点云都按正常亮度绘制，ADR-010 的"变暗"只用于单云模式。活动点云还在加载时，HUD 显示 "Loading A"，不写 "showing B"；活动点云读取失败或被 Esc 取消时，HUD 显示 "Failed to load A" 和原因 / "Loading cancelled"。这些都不影响其他可见点云的亮度，也不改变视角。Esc 只取消活动点云的加载；非活动点云的加载用关掉显示开关来取消。
- **提示**：切换活动点云时画面本来就不动，不提示 "Kept view"；双击列表行主动取景时仍然提示 "Framed"。Camera on Switch 在多云模式下不可用。
- **"Alignment not verified"**：可见集合里有 2 个或更多点云时用黄色三角图标和文字提示，不管它们是否已经加载完成。
- **绘制顺序**（PR #5，2026-12-17）：已加载点数多的点云先画，点数相同时按行顺序。后画的点云在深度相同时胜出（8.6 的 `greater-equal`），所以从原始点云里提取出来的稀疏结果（比如导线）和原始点云坐标重合时仍然看得见，前后遮挡照常；单云模式和第一个点云仍用 `greater`，同一个点云里重合的点先画的留下，和以前一样。拾取那一遍用同样的顺序和深度规则（7.3）。点预算按比例分配，和绘制顺序无关。
- **切换模式时**：单云模式下变暗显示的旧点云，如果不在恢复后的可见集合里，就不再显示（进缓存）。多云 → 单云时，其他可见点云进缓存（预算允许时），活动点云还在加载时视口先空着，加载完成后显示。
- **By Cloud 色标**：多云模式下，侧边栏展开时由彩色复选框标识各点云，收起时才显示色标，按行顺序列出可见点云的文件名和颜色，活动点云加粗；最多 12 行，超出时最后一行写 "+ N more"。颜色按 `FileId` 从分类调色板取，同一个工作区里保持不变（⌘R 不改变 `FileId`，颜色也不变）。单云模式下 By Cloud 不显示色标。
- **⌘R**：被删除的可见点云移出可见集合，活动点云按上面的规则转移；被改写的可见点云重新加载。

**切换模式（O 键或工具栏）**：

- 单云 → 多云：可见集合恢复为上次多云模式时的 `overlayVisible`，再加上当前文件；当前文件仍然是活动点云。如果要恢复的点云超出内存预算，按列表顺序能放下几个就加载几个，其余关掉显示开关并提示。
- 多云 → 单云：只显示活动点云；把多云的可见集合保存到 `overlayVisible`，下次切回时恢复。
- 切换模式时画面保持不动。

**典型流程**（验收时按这个走一遍）：打开文件夹 → 按 O 进入多云模式 → 打开"原始点云"和"导线结果"的显示开关 → 单击"导线结果"把它设为活动点云 → 按 F 聚焦导线并围绕它旋转 → 点"原始点云"的显示开关，反复显示和隐藏，检查提取结果和背景是否吻合 → 在搜索框里输入别的关键词，确认两个可见点云仍在 Visible 分组里 → 按 ↓ 把活动点云切到原始点云，画面不动 → 按 ⇧F 看两者的整体范围。

## 9. macOS App（`App/` 与 `MacBridge/`）

App 只做界面、系统服务、焦点管理和输入转换，**不包含业务逻辑**。

### 9.1 桥接与状态

- `Bridge/` 里有一个 `@MainActor @Observable` 的 `EngineModel`，持有 `Engine` 和最新的 `UiSnapshot`。核心的事件回调触发后，切回主线程调用 `processPendingEvents()`；只有快照的 `revision` 变化时才更新 SwiftUI 状态。
- `EngineModel` 每次调用 Engine 之后读取 `nextDeadline()`，用一个一次性定时器（比如 `DispatchSourceTimer`）在到期时调用 `processPendingEvents()`；新的 deadline 替换旧的。
- SwiftUI 视图不能持有点数据，也不做任何排序、过滤、相机计算。
- 所有显示给用户的文字都由 App 根据结构化数据格式化（数字格式、单位、⌘ 等符号）。

### 9.2 系统服务

- **文件**：File ▸ Open Folder…（⌘O）、Open File…（⇧⌘O）用 `NSOpenPanel`；File ▸ Reload Folder（⌘R）；也支持把文件夹或 `.pcd`、`.las` 文件拖到窗口或 Dock 图标上；拖到窗口的 `.laz` 文件也会打开，显示 "LAZ isn't supported yet"（Dock 图标按 Info.plist 只接受声明过的类型）。打开对话框只列出 `.pcd` 和 `.las`。
- **文件类型声明**：.pcd 没有系统内置的类型。在 `project.yml` 生成的 Info.plist 里声明 imported type（`UTImportedTypeDeclarations`，扩展名 `pcd`，遵循 `public.data`），并在 `CFBundleDocumentTypes` 里声明可以打开 .pcd 文件和文件夹。这样拖到 Dock 图标、Finder 的"打开方式"和 `NSOpenPanel` 的类型过滤才能正常工作。M6 同样声明 .las（`org.asprs.las`，遵循 `public.data`）。.laz 不声明，免得 Finder 的"打开方式"列出一个打不开它的 App。
- **最近打开**：File ▸ Open Recent 同时记录文件夹和单个文件，保存为 bookmark（`URL.bookmarkData`），不要存纯路径；这样文件夹改名或移动后仍然能找到，以后如果要开沙盒，只需改成 security-scoped bookmark。bookmark 失效或系统拒绝访问（比如用户在"桌面""文稿"或外接硬盘的隐私提示里点了不允许）时，显示错误信息，并把它从最近列表里移除，不能崩溃。
- **内存**：启动时把物理内存大小传给核心；监听内存压力并转发给核心。
- **文件夹监听（M7）**：`FolderWatcher` 用 FSEvents（文件级事件，0.2 s 合并延迟，主队列回调）监听 `UiSnapshot::watchedFolders` 中的文件夹分组和单独引用文件的父目录。Added Files 中的符号链接同时监听链接与目标所在目录，按规范化路径去重。规则见 8.3 "自动刷新"；关闭监听或工作区变化时停止旧的流。
- **设置窗口（M7，⌘,）**：SwiftUI `Settings` 场景，分 Folder（自动刷新）、Camera（Camera on switch、Smart 阈值、旋转方式、旋转灵敏度 0.25×–3.00×，默认 1.00×、键盘旋转步长、Pivot marker、屏幕外自动拾取）、Performance（内存预算、移动时每帧点数）三组和 Restore Defaults。性能设置说明内存预算对缓存及叠加容量的影响，以及移动结束后恢复绘制全部已加载点的行为。每次改动立即交给核心（`setSettings`，核心钳制后的值显示回来），保存在 `UserDefaults`；Restore Defaults 恢复这些值、Camera on Switch 和自动刷新。托管 App 测试时不读不写。
- **App 图标（M7）**：`App/Assets.xcassets/AppIcon.appiconset`（Pivot-Edge 设计：白底圆角方形上橙红渐变三维折面与下方圆点，10 个尺寸均提交；矢量源文件保存在 `docs/assets/PointLoom-Pivot-Edge.svg`）。
- **辅助功能（M7）**：视口是一个 VoiceOver 元素（角色 image，描述 "3D view"，标签写出显示的文件，帮助写出鼠标和按键操作）；HUD 信息面板、色标（色条读作 "Height legend, 0.0 m to 18.3 m"）、Inspector 的每一行各合成一个元素；toast 同时用 VoiceOver 播报；按键提示读成完整的句子；侧边栏行的文字合成一个元素，粗间距、加载中、读取失败的图标都有标签，多云模式的复选框以文件名为标签；侧边栏和 Inspector 开关按状态读作 Show / Hide；工具栏分段控件按 radio group 读出（PR #5）。只在全键盘控制打开时分段控件才能用 Tab 获得焦点（和系统控件一样）。
- **菜单**：所有命令都放进菜单栏（File / View / Navigate），菜单命令调用 `Engine::perform`。按 ADR-017，只有带 ⌘ 的字母快捷键注册为菜单快捷键，其余按键不在菜单上注册。

### 9.3 输入采集与视口

- `Platform/` 里的 `KeyboardRouter` 用 `NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .keyUp])` 在窗口级采集按键。按 ADR-017 和 8.5，它只转发表中不带 ⌘ 字母的按键（方向键及其组合、单字母、数字、+/−、Esc），翻译成 `KeyEvent`，连同当前焦点交给 `Engine::handleKey`；核心返回已处理时吞掉事件，否则放行。焦点在搜索框时，⌘F、↓、Return、Esc 由 App 自己处理。有模态窗口或文件对话框打开时，焦点报为 `Modal`。
- 窗口失去焦点（`NSWindow.didResignKeyNotification`）、App 进入后台、弹出模态窗口或文件对话框时，调用 `Engine::releaseAllInputs()`。
- `Viewport/` 里的 `MTKView` 子类直接处理鼠标和触控板事件（`mouseDragged`、`scrollWheel`、`magnify(with:)` 等，用 `hasPreciseScrollingDeltas` 区分触控板），把坐标换算成像素后交给核心。不要用 SwiftUI 手势。视口尺寸或 `backingScaleFactor` 变化时（`drawableSizeWillChange` 等）调用 `Engine::setViewport`。
- 视口按需重绘，并且显式绘制：`MTKView` 设为 `isPaused = true`、`enableSetNeedsDisplay = false`，自己从不绘制；视口用 `NSView.displayLink(target:selector:)` 得到自己的 display link，有重绘请求或 `wantsContinuousRedraw()` 为 true 时运行，在下一次屏幕刷新时调用 `draw()`（同一次刷新内的多次请求合并成一帧），否则暂停；帧率上限与 `MTKView` 默认值一致（60 fps）。**例外是文件切换的第一帧（ADR-023）**：每次调用 Engine 之后，快照里的 `HudInfo::displayed` 变了（不为 0），App 就在这次调用返回前、SwiftUI 刷新之前直接调用 `draw()` 画出这一帧，不等 display link；GPU 上还有两帧或更多没完成时（取 drawable 可能阻塞）仍交给 display link。核心在主线程上的 Facade 调用里发出的 `NeedsRedraw`，回调里直接标记视口需要重绘（不调用 Engine），不再转到主队列。视口可能比 HUD 和侧边栏早约一帧显示新文件。不依赖 `MTKView` 内部的绘制调度：M3 验收时发现，从 Finder 或 `open` 带着文件夹冷启动 App 时，它的调度不再触发（按需和连续两种模式都是），视口一直空白。`draw(in:)` 里调用桥接层的 `MetalViewRenderer::draw(engine, drawable, renderPassDescriptor)`：它向 Engine 要渲染快照，交给 `PointLoomMetal` 绘制，并在拾取读回完成后把结果放进核心的事件队列。Metal 对象只在桥接层和 Metal 后端之间传递，不进入核心。
- 快照里 `pickingPivot` 为 true 时，视口的光标换成十字。
- 正确处理 Retina、窗口缩放、最小化，以及在不同显示器之间移动（`backingScaleFactor` 变化）。

### 9.4 界面

整体参考 macOS 自带的"预览"和"照片"：使用原生控件，风格克制，信息密度适中。

```
┌──────────────────────────────────────────────────────────────────────┐
│ ● ● ●        [Single|Overlay]  [Height|Intensity|RGB|Label|Cloud]  ⓘ  │  ← 工具栏
├────────────────────┬─────────────────────────────────────────────────┤
│ 🔍 Search files    │ wire_result.pcd                                 │
│ 12 of 86 files     │ 3 of 12 · 2,104,377 pts · 412 × 86 × 52 m       │
│ VISIBLE            │                                                 │
│ 👁 raw_scan        │                 Metal 视口                       │
│ ─────────────      │                                                 │
│ 👁 ▶wire_result    │                                                 │
│    tower_result    │ ▬▬▬ 色标                       ↑↓ Switch · …  xyz│
└────────────────────┴─────────────────────────────────────────────────┘
```

- **窗口**：界面外观跟随系统（深色 / 浅色）。侧边栏（默认 260 pt，可拖动至 240–320 pt）和 Inspector（280 pt）是可收起的通顶悬浮面板，外边距 8 pt、圆角 19 pt。macOS 26 使用玻璃效果，macOS 15 使用系统材质。按两栏占用的宽度确定窗口下限，给视口至少留出 400 pt。
- **画布**：`MTKView` 铺满窗口，先画整窗渐变（深色 / 浅色各一套，由 Inspector 顶部的 Canvas Background `Auto / Dark / Light` 控制，默认 `Auto` 跟随界面外观），再将 Metal 视口和裁剪矩形设为两栏之间、工具栏下方的可见区域。点云、方向轴、HUD、自动取景和拾取都使用该区域的局部坐标。鼠标位置转为左上角原点的像素后减去视口偏移。面板开合时用约 0.25 秒同步更新可见区域，启用“减少动态效果”时直接切换。
- **工具栏**：画布上方放 Single / Overlay 和着色模式（当前文件没有的属性置灰）。按视口可用宽度，先将着色模式改为下拉菜单，再将两组放入更多菜单（Display Mode 和 Color By 两个内联分组）。Inspector 通顶，右栏上方只放最右边的开关。
- **拖放**：空窗口提示 Open。已有工作区时，拖到侧边栏提示 Add to Workspace，拖到视口提示 Add & Overlay。
- **侧边栏**：
  - 文件名悬停显示完整路径，右键可用 Show in Finder 定位文件。
  - 顶部是搜索框（自定义的 `NSSearchField`，用 `NSViewRepresentable` 包装，不用 `.searchable`），占位文字为 "Search files"；下方一行小字显示文件计数。⌘F 的菜单动作在返回之前就把搜索框设为第一响应者，所以紧跟在 ⌘F 后面、已经排进事件队列的按键也会进入搜索框，不会被 KeyboardRouter 当成快捷键（`@FocusState` 要到 SwiftUI 下一次更新界面时才生效，赶不上这些按键）。列表的焦点仍用 `@FocusState`。
  - 每个条目两行：第一行是文件名（按匹配位置高亮），第二行是灰色小字 "subfolder · 2.1M pts · 50 MB"；LAS 和 LAZ 行在点数前加上格式和版本，比如 "subfolder · LAS 1.4 · 2.1M pts · 50 MB"、"LAZ 1.4 · …"（按文件内容判断，见 8.1），PCD 行保持现状（M6 确定）。正在加载时显示小转圈，读取失败时（包括 LAZ）显示警告图标，源坐标量化间距过大时显示一个小提示标记（悬停提示 "The source coordinates are coarse (spacing greater than 1 cm)."，和 8.1 第 7 点的阈值一致）。
  - **多云模式下**，每行左侧有显示开关：一个复选框，颜色就是这个点云的 By Cloud 颜色（和视口、色标里的一致，参考"日历"App 的日历列表），勾上表示显示。点击它只切换显示、不选中这一行；没有可见点云时打开的那一个同时成为活动点云，见 8.8。活动点云的那一行就是选中高亮的行；可见与否只由复选框表示，可见的行不另加底色（M5 验证前维护者确定）；不匹配搜索条件的可见点云（`pinned`）显示在列表顶部的 "Visible" 分组里。用户打开了显示开关、正在加载的行也显示转圈。打开显示开关或单击一行被拒绝时（放不下，见 8.8），复选框保持关闭，选中高亮留在活动点云那一行，和核心的状态一致（M5 手动验证后补充）。
  - 列表的选中项始终和活动点云同步，并自动滚动保持可见（`ScrollViewReader`）。没有匹配结果时显示 `No files match "xxx"`。列表不做按字母选行（`NSTableView.allowsTypeSelect = false`）：列表有焦点时字母键是 8.5 的快捷键，按字母选行会同时把 F 当成选中第一个以 f 开头的文件（M5 手动验证时发现）。
- **视口 HUD**（叠在视口上方，浅色文字、半透明深色圆角材质）：左上角显示文件名和 "3 of 12 · 2,104,377 pts · 412 × 86 × 52 m"；侧边栏展开、当前文件在搜索结果中且加载正常时，单云省略文件名和点数，多云省略点数并显示活动文件名与勾选的可见云数量，保留序号、尺寸和状态；多云模式下序号写作 "Active file 3 of 12"，表示活动文件在当前筛选结果中的位置；尺寸按活动点云的单位标注（8.1 "坐标参考系"）：水平和垂直单位相同时写 "412 × 86 × 52 ft"，不同时按轴写 "412 ft × 86 ft × 52 m"，度写 "°"，单位未知时按米；需要时再加一行状态（"Loading A · showing B"、多云模式下的 "Loading A"、源坐标量化间距、子集比例、"Alignment not verified"、"No visible clouds"、"No points"、"Geographic coordinates (degrees) · not reprojected"等）；toast 在视口顶部居中，短暂显示后淡出，会挡住左上角 HUD 或右上角性能面板时移到它们下方（仍居中）；左下角色标使用半透明材质和细边框，给右下角方向轴留出空间（Height / Intensity 是两端标出真实数值的色条，Height 的数值按活动点云的垂直单位标注，按显示精度舍入为零时显示为 0、不带负号（"0.0 m"，不是 "-0.0 m"；坐标同样处理），看得出的负值保留负号（M6 实机复测后确定），Label 列出类别、颜色和点数，最多 12 行；By Cloud 只在多云模式且侧边栏收起时显示，列出可见点云的文件名和颜色，活动点云加粗，最多 12 行，超出时写 "+ N more"）；拾取模式下状态行提示 "Click a point to set the pivot · Esc to cancel"；右下角是按键提示（给 GPU 画的方向轴留出位置），3 秒无操作后淡出。
- **Picked Point**：回读源记录期间禁用 Copy XYZ。回读结束后启用复制，成功时使用源坐标，失败时标注仅有显示精度。
- **Inspector**（⌥⌘I）：顶部是默认折叠的 Display 分组，提供点大小步进器（1–8 pt）和 Eye-Dome Lighting 开关（8.6）、Canvas Background 和 Camera on Switch（Smart / Always Frame / Keep View，只在单云模式下可用，多云模式下置灰并说明切换点云时保持当前视角）。点大小、Eye-Dome Lighting 和 Canvas Background 保存在 `UserDefaults` 里，下次启动沿用（M7，维护者 2026-12-17 决定；App 托管测试时不读也不写）；Camera on Switch 也保存（M7 第 2 阶段，和设置窗口共用）。下方显示文件信息：完整的字段列表（名称、类型、字节数、COUNT；LAS 的位字段写位数）、DATA 格式（LAS 写版本和点格式）、文件头警告（M6 起显示，由核心给出警告代码）、源点数和已加载点数、源包围盒和稳健包围盒（世界坐标）、点云原点、源坐标量化间距、局部坐标最大幅度、坐标显示说明（"显示重建坐标，量化间距约 x mm"）、加载各阶段耗时（默认收起）。Inspector 显示选中的文件（M4 确定）：字段表、DATA 格式、源点数来自文件头，随时可看；需要加载后才有的数据，在这个文件显示之前一律显示 "—"，不能显示视口里还留着的旧文件的数据（重新加载同一个文件时也一样）；读取失败时显示失败原因。 LAS 另有（M6）：版本、点格式、记录长度和 extra bytes 字节数、system identifier、生成软件、创建日期、scale / offset、文件头里的包围盒、withheld 点数（加载后）；"Coordinate System" 一节显示坐标系名称、EPSG 代码（有垂直坐标系时一并显示）、来源（WKT / GeoTIFF）、水平和垂直单位，完整 WKT 放在默认收起的可选中文本框里，没有坐标系时显示 "None"，单位未知时注明 "Units not specified · assumed metres"。坐标、包围盒和原点按点云的单位标注（同 HUD）；源坐标量化间距按米显示（8.1 第 7 点）。局部坐标最大幅度和坐标显示说明里的量化间距也按点云的单位标注：水平和垂直单位相同时各显示一个值（一行 "Max Local Magnitude"）；不同时（比如地理坐标系的度和米）分成 XY 和 Z 两个值（"Max Local Magnitude XY" / "Max Local Magnitude Z"，说明写 "spacing ≈ … in XY, … in Z"），不能把 z 的数值标成水平单位（M6 手动验证后确定）。地理坐标系（角度单位：度、grad 等）的 XY 量化间距很小、难以阅读，后面附上核心换算成米的近似值，比如 "spacing ≈ 0.000000000233° (≈ 25.9 µm) in XY, 1.91 µm in Z"（按 8.1 的赤道弧长换算，1° ≈ 111.32 km，所以标 ≈）；线性单位（英尺等）保持原单位，不附米（M6 验收后的可选优化）。
- **性能面板**（⌥⌘P，叠在视口右上角；视口宽度放不下左上角的 HUD 和性能面板时，比如窗口较窄又打开了 Inspector，性能面板移到 HUD 下方，仍靠右，两者互不遮挡；隐藏 HUD 时性能面板留在右上角）：帧率和每帧 GPU 时间（桥接层统计，空闲时显示 Idle；连续绘制不到 0.25 s 的零星几帧，比如窗口尺寸变化、切换后的完整补绘，不算帧率，同样显示 Idle）、本帧绘制点数、内存预算的使用情况（已用 / 预留 / 总额）、缓存中的点云数、最近一次加载各阶段耗时、从切换到新点云第一帧呈现的耗时、最近一次拾取的耗时。
- **空状态（启动后的首页）**：侧边栏和视口都是空的，只在视口中央用一行浅色小字提示 "Open a folder (⌘O) or a point cloud file (⇧⌘O)"。界面文字不写死 PCD（M6）："No point cloud files"、"isn't a folder or a point cloud file"、"isn't a point cloud file"；只针对某种格式的失败原因写出格式（"the PCD header isn't valid"、"the LAS header isn't valid"、"LAZ isn't supported yet"、"LAS 1.1 isn't supported"、"LAS point format 11 isn't supported"）。
- 动画要克制：切换文件时视口不加过场动画（要快）；HUD 文字变化时可以有很短的淡入淡出。

## 10. 测试与 CI

所有涉及时间的核心测试都使用可手动推进的假时钟（ADR-018），不能 sleep。

**核心（Catch2，绝大部分测试都在这里，不需要 GPU）**：

- **读取器**：
  - 自己生成的合成文件，覆盖：三种 DATA 格式 × xyz 为 F4 / F8 × 字段组合（只有 xyz；xyz + intensity；xyz + rgb（F4 和 U4 两种）；xyz + rgba + label；带 `_` 填充字段；带 COUNT>1 的字段；带 cluster_id 等额外字段；省略 COUNT）× 含 NaN × `\r\n` 换行 × HEIGHT>1 × 空点云 × 单个点 × 全部点都是 NaN。
  - **用 PCL 和 Open3D 生成的小样本文件**（每个几 KB，放在 `tests/fixtures/`，附上生成脚本和所用版本），避免"用自己写的写入器验证自己的读取器"而共同保留同一个格式误解。
  - **LAS（M6）**：测试里自己写的 LAS 写入器覆盖点格式 0–10 × 对应版本（格式 4、5 要 1.3 以上，6–10 要 1.4；另测版本和点格式不匹配时只警告）、多组 scale / offset（0.01、0.001、不规整的 scale、1e6 / 1e7 量级的 offset、负 offset）、RGB 的 8 位和 16 位写法（包括第一个大于 255 的值出现在中途）、classification 的低 5 位和整字节、withheld 计数、1.4 旧点数字段为 0、header 比标准长、记录带 extra bytes（有无 Extra Bytes VLR）、VLR 和 EVLR（GeoTIFF、WKT1、WKT2、复合坐标系、各种单位、长度非法的 VLR）、LAZ 的判断（按内容，不按扩展名），以及各种不合法的文件头。另用 laspy 生成的小样本（`tests/fixtures/las/`，生成脚本用 uv 固定 laspy、pyproj、numpy 的版本，和 PCL / Open3D 样本一样只提交生成的文件，不进主构建和 CI）。
- **读取精度**：同一个形状分别放在原点、(1e6, 1e6, 0)、(1e7, 1e7, 0)，用 F8 存储；读入后三者的局部坐标应在量化间距以内一致。LAS 用 scale 0.001 做同样的测试。用 F4 存一个 UTM 量级的版本，验证源坐标量化间距的计算。水平和垂直单位不同的 LAS（地理坐标系：度和米）局部坐标最大幅度按水平、垂直分开；以英尺为单位的文件 50 km 的判断按米（6 万英尺不提示，20 万英尺提示）。文件开头有远处飞点时，原点仍然落在主体附近。
- **统计量**：XY 主方向在 0°、45°、120° 的合成走廊上算得正确；接近各向同性的点云不给出主方向。
- **健壮性**：在随机位置截断合法文件后读取，必须返回错误；读取过程中改写文件（模拟算法正在输出），必须返回 `stale` 而不是崩溃；解码中途取消必须很快返回且不泄漏。全部测试用 AddressSanitizer 再跑一遍。
- **索引映射**：随机选取显示点，重建出的源记录序号和直接读源文件得到的坐标一致（包括有 NaN、有子集的情况）。
- **相机数学**（double）：
  - 旋转一整圈 360° 后相机回到起点；转动中心**不在屏幕中央**时，旋转和缩放后它的屏幕投影不变；pitch 限位时只应用允许的部分。
  - 平移后转动中心的世界坐标不变，并且它的屏幕投影移动的像素数与光标相同。
  - "更换转动中心，保持画面"前后视图矩阵完全相同；"居中"结束时转动中心在屏幕正中。
  - 转动中心在屏幕外时，旋转和缩放开始前都自动改用屏幕中央的点；四级查找顺序依次生效；A、B 相距 1270 万米时兜底深度不会取到 B 的距离。
  - 缩放到距离下限后继续放大会向前推进，不会卡住。
  - Fit Active / ⌥F / ⇧F 的距离计算；单点点云的最小半径；空点云时相机不变。
  - R 在斜向走廊上让主方向水平；没有主方向时退回包围盒长边。
  - Smart 策略的判定（包括阈值边界、"只看最后实际显示的点云"、单击列表行和 ↑/↓ 一致）。
- **拾取转动中心**：P 模式的进入和退出（单击命中、单击空白、Esc、再按 P）；⇧P；双击；⌥ 组合的居中；拾取不改变活动点云；单击和拖动按 3 px 阈值区分。
- **导航和竞态**：用可控延迟、乱序完成的模拟加载器测试：快速连续切换后，最终显示的内容和选中的文件一致；过时的结果绝不会被显示；Esc 之后已完成的结果也不会被显示；打开新文件夹后，旧工作区的结果被丢弃，可见集合被清空；拾取请求发出后立刻切换文件，旧结果不会修改新视图；前沿去抖：单独按一次立即发起加载，快速连按只加载最后一个。
- **刷新与改写检测**：⌘R 后新增和删除的文件正确反映，已有文件的 `FileId` 不变，选中项尽量保持；删除活动点云后的转移规则；缓存命中后发现文件已改写，缓存失效并重新加载；读取失败的文件在 revision 变化后自动重试，revision 不变时不重试。
- **多云**：两份相距很远的点云同时可见时，默认围绕活动点云旋转；缓存中有远处的点云但不可见时，它不影响相机；切换活动点云和 ⇧F 的行为可预测；隐藏活动点云后活动点云正确转移；模式切换前后可见集合正确保存和恢复（包括超出预算时只恢复一部分）；非活动可见点云加载完成后参与绘制，但不触发相机策略，也不改变 `viewRequestId`；搜索条件变化不改变活动点云和可见集合，不匹配的可见点云标记为 `pinned`；多云共享点预算和内存预算。
- **按键映射**：覆盖焦点分别在列表、视口、文本框和模态窗口，两种模式，以及各种修饰键组合；焦点为文本框时一律不处理。
- **输入**：按住 → 后调用 `releaseAllInputs()`，连续旋转立即停止，`wantsContinuousRedraw()` 变为 false。
- **搜索和排序**：多关键词匹配、匹配位置、自然排序、中文文件名、扫描中途插入新文件时选中项不变。
- **内存预算**：峰值预留、额度不足时的淘汰顺序、可见和正在显示的点云不被淘汰、内存压力的处理、延迟释放。
- **压力测试**：在核心层模拟连续切换 300 次、中途取消 100 次，检查结束后内存回到基线附近。

**Metal 后端（需要 Metal 设备，没有时自动跳过）**：

- **精度渲染**：同一个合成形状分别放在原点、(1e6, 1e6, 0)、(1e7, 1e7, 0)，相机放在相同的相对位置，离屏渲染出的图像应几乎一致（逐像素比较，给出容差）。同时保留一个"直接用 float 存世界坐标"的对照实现，证明它在 1e7 处会出错，防止以后有人改回去。
- **布局与颜色**：用已知的点数据渲染，验证位置、颜色、类别的读取都正确；已知的 sRGB 颜色渲染后读回的值不变（防止 sRGB 被处理两次）。
- **拾取**：已知点的拾取结果正确；没命中时返回 0；ID 区间映射正确；窗口内有多个点时选离目标最近的；同一像素上选最前面的点。

**App（少量）**：桥接冒烟测试（创建 Engine、打开合成文件夹、快照内容正确、销毁顺序正确）；Debug 菜单里的 "Run Navigation Stress Test"，在真实界面下复现上面的压力测试；Debug 测量入口（文件切换、固定间隔切换、多云、旋转，菜单或启动参数 `-PointLoomBench`），固定间隔切换由 `scripts/measure_cadence.sh` 对 LAS 和 PCD 各跑 110 / 165 / 320 ms 三组，记录每次切换前 GPU 上的情况（`docs/perf.md`）。

**手动检查清单**：窗口缩放、最小化、在内置屏幕和外接屏幕之间拖动、Retina 和非 Retina 屏幕、搜索框打字时不误触快捷键（包括 F、P、数字）、按住 → 时切到别的 App 再切回、拖一个 .pcd 到 Dock 图标、8.8 的典型流程；M6 起加上 .las（拖到 Dock 图标和窗口、打开对话框）和 .laz（拖到窗口）。

**核心纯度检查（必须）**：`scripts/check_core_purity.sh` 扫描 `Core/` 下除 `Core/third_party/` 以外的所有源文件和 CMake 文件，出现以下任何内容即失败：`#include <dispatch/`、`<CoreFoundation/`、`<Foundation/`、`<simd/`、`<os/`、`<objc/`、`<Metal`、`<QuartzCore/`、`<TargetConditionals.h>`、`__APPLE__`、`__OBJC__`、`@import`，以及在 CMake 里链接任何 framework。这个脚本同时注册为一个 ctest 用例。原因：在 Mac 上单独编译核心时，编译器照样能找到 Apple SDK，"能编译通过"证明不了核心没有依赖 Apple。v1 不另设 Linux 构建任务；以后真要迁移时，第一步就是加一个 Linux 的核心构建任务。

**CI（GitHub Actions，macOS）**：一个任务里依次做：核心纯度检查；不带 Metal 的核心构建和测试；完整构建核心、Metal 后端、桥接和 App，跑全部测试（没有 Metal 设备时，需要 GPU 的测试自动跳过）。CI 镜像里没有 Metal 工具链时，先执行 `xcodebuild -downloadComponent MetalToolchain`。

## 11. 里程碑与验收

每个里程碑结束时：构建、全部测试和 CI 通过；汇报实测数据和需要我手动验证的清单；把下面对应的复选框改成 `[x]`，并写上完成日期和 commit；提交一次 commit；然后停下来等我确认。

- [x] **M0 架构验证 + 纵向打通**（2026-11-27 完成；commit 1dac9be、3b08b7b，分支 `m0`）：
  - 目录结构；`PointLoomCore`、`PointLoomMetal`、`PointLoomMacBridge` 三个独立的 CMake 目标；第三方库按固定版本放进 `third_party/`；`project.yml`；CI；核心纯度检查脚本；按第 6 节建好 `docs/adr/`。
  - 验证工具链：CMake 和 Xcode 的 C++ 标准、标准库、架构配置一致；module map 的导入方式；`Engine` 的引用计数和销毁线程；异步回调不会使用已经释放的 Swift 上下文；不带 Metal 的核心能单独编译和测试。
  - Facade 骨架包含时钟注入、`nextDeadline()`、`setViewport()`、`releaseAllInputs()`，App 侧的定时器调度跑通。
  - App 能启动，有菜单栏和空状态首页。`PointLoomMetal` 能画出程序生成的 10 万个点，**这些点放在 UTM 量级的坐标上（比如 (500000, 3500000, 50) 附近），从第一天起就走 8.1 / 8.6 的坐标链**。
  - 实现 double 的 `CameraState` 和轨道控制（位姿和转动中心分开；旋转、平移（不移动转动中心）、缩放、Fit Active、R、"更换转动中心，保持画面"），配上单元测试。
  - `CLAUDE.md` 里的命令全部实际跑通。
- [x] **M1 读取与精度**（2026-11-28 完成；commit 8bbb22c、6908899，分支 `m1`）：完成 8.1 和 8.2；单元测试全部通过（包括 ASan 版本和 PCL / Open3D 样本）；用我的样例数据跑 `cloudinfo` 并汇报耗时、源坐标量化间距和局部坐标最大幅度。
- [x] **M2 文件浏览**（2026-11-28 完成；commit 0a5c689、5a8dfed、0810c80，分支 `m2`）：
  - 核心：扫描、排序、搜索、导航（含前沿去抖）、三种版本号、选中 / 请求 / 显示分开记录、按键映射、⌘R 刷新和选中时的改写检测。
  - 读取器在后台线程解码后发布，视口显示真实点云。M2 守住三条：同一时间只有一个解码任务（新请求取消旧任务，或让它的结果被版本号丢弃）；只保留"正在显示"和"正在请求"两个点云，不做缓存和预读；旧点云延迟释放。完整状态机留给 M4。
  - 相机：切换文件时保持视角（Smart 策略在 M3），F 和 R 在 M2 就可用。
  - App：空状态首页、打开文件夹和单个文件（菜单、拖放、Browse Enclosing Folder、Open Recent、.pcd 类型声明）、侧边栏、搜索框、KeyboardRouter（按 ADR-017 派发）、HUD。
  - 验收：快速连续切换后，最终显示的内容和选中的文件一致；往文件夹里新写一个文件后按 ⌘R 能看到它；文件被改写后再次选中，显示的是新内容；在搜索框里打字不会触发任何快捷键。
  - [x] 手动验证清单全部通过（2026-11-28，07:21 构建，维护者确认）。
  - [x] 第 9 项「拖放和打开方式」通过（2026-11-28，07:21 构建）。维护者用鼠标从访达把 `big` 文件夹和 `UPPER_CASE.PCD` 分别拖进 PointLoom 窗口，二者均成功打开。把 `m2-check` 拖到 Dock 中的 PointLoom 图标也成功打开。此前复测已确认，访达的「打开方式 ▸ PointLoom」能打开 `UPPER_CASE.PCD`。
- [x] **M3 相机与渲染**（2026-11-28 完成；commit 731da0c，手动验证后的修正 d4753c0、617731f，分支 `m3`）：7.4 的 GPU 布局和颜色空间；五种着色模式、点大小（方点 / 圆点按尺寸切换）、色标、方向轴；←→ 旋转；F / ⌥F / R（R 用 XY 主方向）；P / ⇧P / 双击设置转动中心（先实现基础版，异步协议在 M4 完善：M3 已按 7.3 做异步拾取的主干，即快照里的请求、15×15 窗口的 ID 渲染、读回进事件队列、版本校验；自动拾取没命中时直接用第 3、4 级的距离兜底）；鼠标和触控板操作（转动中心不在屏幕上时，旋转和缩放前自动拾取）；单云模式的切换策略和提示；精度渲染测试。验收：把任意可见点设为转动中心时画面不跳；平移后用 P 选的点仍然是转动中心；大坐标渲染通过验证。
  - [x] 手动验证清单全部通过（2026-11-29，398bf61 构建，维护者确认）。第一次验证发现的冷启动白屏和双击列表行不提示 Framed 已在 d4753c0 修正；第 8 项按 8.7 的规则保留"持续放大最终会穿过原来的点"，在 617731f 写明并加了测试。复测时维护者逐格验证，从下限距离起第 9 格才越过原来的点，与测试一致。
  - 1000 万点合成点云交互时的帧率（维护者实测，MacBook Pro M2 Max，Debug 构建，视口 1774 × 1762 像素，Height，2 pt，按住方向键各约 18 秒，按 Metal 帧计数计算）：右转 23.3 fps，左转 23.8 fps，与 `docs/perf.md` 的 App 实测一致。M3 交互时仍然画全部点；第 11 节性能目标里的 ≥ 60 fps 依赖 M4 的点预算。
- [x] **M4 加载与拾取**（2026-11-29 完成；commit 70898c0、8765fb5，分支 `m4`）：完整的加载状态机（包括"上传中"）、取消闭环、峰值内存预算、预读、内存压力、延迟释放、旧点云变暗、超预算时加载子集、点预算、7.3 的完整拾取协议（61×61 窗口、拾取纳入导航竞态和压力测试、拾取耗时在加载压力下复测）、转动中心不在屏幕上时的四级查找（补上第 2 级和完整测试）、错误状态、Inspector、性能面板、导航竞态测试、压力测试；压实后无效点很多的点云（比如有序点云）换用合适大小的显示缓冲区，释放原来的（ADR-021）；可选：LZF 流式解压（先测量收益；已测量，不实现，见 `docs/perf.md`）。按本节末尾的性能目标汇报数据，并记录到 `docs/perf.md`。验收：过时的任务不会覆盖当前结果；资源回收和内存受控。
  - 性能目标里"切换到 GPU 端已就绪的文件 p95 < 50 ms"没有达到：850 万点 p95 110 ms，3.7 万点 p95 66 ms。主要原因是重绘请求排在主线程上约 28 ms 的 SwiftUI 刷新之后（见 `docs/perf.md`），改进方案涉及 9.3 的绘制调度，待维护者决定。其余目标都已达到。
  - 补充修正（维护者决定，2026-12-02）：先不改 9.3，降低 SwiftUI 刷新（行和选中分开、列表行只在内容变化时更新、视图只观察自己的状态、隐藏的 Inspector 不更新），切换后的第一帧按交互帧处理（8.6）。复测仍未达到 p95 < 50 ms（见 `docs/perf.md`），待维护者决定下一步。commit 5971193。
  - 第二次补充修正（维护者决定，2026-12-06）：改 9.3 的绘制调度，文件切换后的第一帧在调用返回前、SwiftUI 刷新之前立即绘制（ADR-023）。修改前后的构建交替运行：558 个 3.7 万点文件的列表从 p50 54–67 / p95 67–90 ms 降到 p50 17–23 / p95 24–47 ms（样例数据从 p50 40–62 / p95 51–72 ms 降到 p50 17–21 / p95 26–32 ms），达到目标；7 个 850 万点文件从 p50 41–61 / p95 54–81 ms 降到 p50 27–42 / p95 50–66 ms，p95 仍未达到。剩下的主要是上一次切换 150 ms 后画全部点的那一帧还占着 GPU，以及系统合成器的延迟（见 `docs/perf.md`）。commit 13520ef。
  - 维护者决定（2026-12-06）：保留 8.6"停止 150 ms 后画全部点"的规则，850 万点缓存命中切换 p95 < 50 ms 记为**已知性能偏差**。维护者在隔离的 Release 测试窗口里按固定间隔各做 100 次缓存切换：间隔 110 ms 时 p95 31.0 ms，165 ms 时 50.1 ms（83 次切换前刚开始完整补绘），320 ms 时 31.7 ms，300 次全部立即绘制。这说明 p95 超标来自完整补绘和下一次切换争用 GPU。同一构建的常规测量：样例数据 p95 30.6 ms，850 万点 p95 57.6 ms。
  - 手动验证（2026-12-06，维护者，13520ef 构建）：ADR-023 的首帧立即绘制、冷启动、快速连翻、取消和重试、损坏文件、ASCII、压缩、缓存、预读、改写检测、Inspector、点预算、自动拾取、窗口缩放和最小化、搜索均通过。压力测试两组都没有超出预算：850 万点开始和结束都是 132.7 MB，峰值 975.8 MB；样例数据开始和结束都是 599 KB，峰值 35.6 MB。发现两个界面问题：窗口较窄又打开 Inspector 时性能面板遮挡 HUD；进度环没有数字百分比。两者已修正（9.4、8.4），commit c78a4a7。真实 Dock 拖放、sudo 内存压力、跨屏拖动、真实 ⌘Tab 这几项待维护者补测。
  - 复测（2026-12-06，维护者，c78a4a7 构建）：进度百分比通过（加载 9,600 万点时显示 48%），面板排布通过，sudo 内存压力通过：正常时缓存 4 个、663.7 MB；warning 降到 2 个、398.2 MB；critical 降到 0 个、132.7 MB；两次恢复后都回到 4 个、663.7 MB，当前点云始终可见。新发现：窗口较窄时 HUD 挡住 toast（如 "Kept view"）。已修正，toast 也由顶部布局摆放，会挡住 HUD 或性能面板时移到下方（9.4），commit 9d94369。真实 Dock 拖放、跨屏拖动、真实 ⌘Tab 待维护者补测。
  - 补测（2026-12-06，维护者，9d94369 构建）：窗口较窄、同时打开 Inspector 和性能面板时，toast 完整显示在 HUD 下方，加宽后回到顶部居中；从访达把文件夹和 .pcd 文件分别拖到 Dock 中的 PointLoom 图标，都能打开；按住 → 旋转时用真实的 ⌘Tab 切走再切回，旋转已经停止。
  - [x] 手动验证清单全部通过（2026-12-06，9d94369 构建，维护者确认）。例外：第 21 项"把窗口拖到外接屏再拖回内置屏"因为验证时只有一块屏幕，尚未实测，等接上第二块屏后补测并记录在这里；同一项里的窗口缩放、最小化后恢复已通过。
- [x] **M5 多点云**（2026-12-06 完成；commit 74908a0，分支 `m5`）：按 8.8 实现单云 / 多云模式、显示开关、活动点云、⇧F、By Cloud 着色、"Alignment not verified" 提示、多云模式与搜索的配合（Visible 分组），以及第 10 节的多云测试。验收：走一遍 8.8 的典型流程；A 在 (1e6, 1e6, 0)、B 在 (1e7, 1e7, 0) 同时可见时，绕 A 旋转正常，切换活动点云到 B 时画面不跳、转动中心移到 B，按 F 后相机对准 B，不会被 A 拉走。**M5 完成即为 MVP。**
  - 实现：活动点云是 `displayed_`，其余已就绪的可见点云单独存放，可见点云不进缓存、不被淘汰；非活动可见点云在预读的解码位置上逐个加载；8.8 的细则（M5 计划评审时确定）全部实现。自动测试：核心新增 18 个多云测试（含上面的 1e6 / 1e7 验收用例和第 10 节"多云"的全部条目），App 新增 4 个不托管测试和 1 个托管在 App 里走 8.8 典型流程的测试。
  - 实测（`docs/perf.md`）：3 个 850 万点同时可见时按住 → 59–63 fps、每帧共 300 万点；7 个（5950 万点，929 MB）时同样 59–63 fps。切换活动点云的尾部随可见点数变长（7 个时 p95 132–173 ms），原因是 150 ms 后的完整补绘占着 GPU，与 M4 记录的已知偏差相同；第 11 节的 p95 目标针对单云模式，多云模式只记录数据。单云模式的切换没有变慢。
  - 手动验证（2026-12-06，维护者，06ebf08 构建）：相距很远的两份点云、显示开关、加载与失败、By Cloud 色标、模式切换 5 项通过。发现三个问题：列表有焦点时按 F 被列表的按字母选行当成选中 `far_A_1e6.pcd`；打开放不下的点云的显示开关被拒绝后，复选框仍显示勾选；单击放不下的行被拒绝后，选中高亮停在这一行，和 HUD、Inspector 不一致。另外 7,100 万点同时显示时反复开关 Inspector，性能面板短暂显示 5 万多 fps。已修正（9.4），commit 2ab6135，待复测。
  - 复测（2026-12-06，维护者，2ab6135 构建）：列表有焦点时按 F，活动点云不变、不选中其他文件；放不下的点云被拒绝后，复选框保持不勾，选中高亮回到活动点云，和 HUD、Inspector 一致；7,100 万点同时显示时反复开关 Inspector，不再出现异常帧率。之前的各项全部通过。
  - [x] 手动验证清单全部通过（2026-12-06，2ab6135 构建，维护者确认）。
  - CI（2026-12-06）：首次推送后，托管测试在 CI（macOS 26，1024×768 屏幕）上失败。查明 KeyboardRouter 从来没有真正吞掉按键：监视器闭包写成 `self?.route(event) ?? event`，`route` 返回 nil（吞掉）时又被换回原事件，核心处理过的键仍会送到焦点视图。列表里的 F 因此触发按字母选行（上面第 1 项的根本原因），在 macOS 26 上还会匹配 Window 菜单的 Enter Full Screen，窗口进入全屏，过渡期间的点击和按键丢失。已修正（84f43a3），新增托管测试 `KeyRoutingTests`（修正前失败）；`allowsTypeSelect = false` 保留，核心不处理的字母也不应选行。
  - 复测（2026-12-13，维护者，84f43a3 构建）：核心处理过的按键不再同时送到列表或视口，列表里的 ↑/↓、Esc、数字、+/− 等行为正常。
- [x] **M6 LAS**（2026-12-13 完成；commit d367937、a4bde53，手动验证后的修正 ff192df，分支 `m6`）：LAS 1.2–1.4，点格式 0–10（不压缩）；xyz = 整数 × scale + offset，按 double 计算；读取 intensity、classification（格式 0–5 是低 5 位，6–10 是整个字节）、RGB（16 位转 8 位）；1.4 的 64 位点数；能识别 GeoTIFF / WKT 坐标参考系的 VLR，并在 Inspector 里显示（不做重投影）；源坐标量化间距 = scale；扫描、搜索、侧边栏、Info.plist 的类型声明都加上 `.las`，条目显示格式标记；遇到 `.laz` 时显示 "LAZ isn't supported yet"。测试要覆盖不同的点格式和 scale / offset。细则（RGB 的 8 / 16 位判断、LAZ 按内容判断、版本和点格式不匹配只警告、withheld、坐标系和单位、量化提示改为大于 1 cm、界面文字）见 8.1 "LAS 格式要点"和 9.4（M6 计划评审时确定）。
  - 实现：读取层拆成格式相关的 `CloudHeader`（LAS 的点记录描述成 binary 记录，`RecordReader` 和 `Dataset` 通用）和共用的 `DisplayBuilder`；LAS 文件头、VLR、1.4 的 EVLR、GeoTIFF / WKT 1 / WKT 2 坐标系和单位、LAZ 按内容判断、RGB 的 8 / 16 位判断（复用颜色缓冲区）、withheld 计数、extra bytes 的名称；源坐标量化间距换算成米、提示阈值改为大于 1 cm；Inspector 新增 LAS 信息、坐标系和文件头警告（PCD 的文件头警告也从这时起显示），HUD、色标、拾取坐标按点云的单位标注；界面文字不再写死 PCD；Info.plist 声明 .las。自动测试：核心新增 22 个 LAS / 坐标系测试用例（自己的写入器覆盖点格式 0–10 × 版本、scale / offset、RGB、withheld、extra bytes、文件头变体和错误、LAZ、坐标系和单位、精度、截断和改写），12 个 laspy 2.7.0 生成的样本，以及通过 Engine 的行、HUD、Inspector 测试；App 新增 3 个测试。laspy 写 LAS 1.2 / 1.3 的 GeoTIFF 键时只有 EPSG 代码、没有单位键，按 8.1 不推断单位（显示 "Units not specified · assumed metres"）；LAS 1.4 写 WKT，单位能识别。
  - 实测（`docs/perf.md`）：850 万点 LAS 点格式 3（289 MB），缓存未命中时从按键到第一帧 p50 215–245 ms、p95 250–290 ms（目标 < 500 ms），解码约 145 ms，比同样属性的 PCD 慢约 10%；缓存命中与 PCD 相同（路径与格式无关）；扫描 2000 个 LAS 文件头 54–55 ms。读取层重构后 PCD 解码与 `main` 相差约 1%（第一版慢 4–8%，已改为用模板参数把 LAS 专用的处理从 PCD 循环里去掉）。
  - 手动验证（2026-12-13，维护者，06:25 的 Release 构建，代码同 a4bde53；本机测试目录里 15 个 `pcdgen` 生成的模拟样本）：LAS 读取、颜色、坐标系识别、LAZ 提示、真实鼠标拖放（LAS 和 LAZ 拖进窗口、LAS 拖到 Dock）、LAS 和 PCD 混合叠加、大文件性能均正常。850 万点 LAS 首帧 250 ms、旋转 60.3 fps；850 万点 PCD 首帧 217 ms、旋转 58.1 fps。发现两个问题：P1，地理坐标系的文件（`e_geographic_pf3.las`，x / y 是度、z 是米）在 Inspector 里把来自 z 的局部坐标最大幅度 31.8 m 标成 31.8°，显示重建坐标的量化间距 1.91 µm 标成 0.00000191°，原因是三个轴只记一个最大值、统一按水平单位标注；P2，侧边栏量化提示的悬停文字还是旧阈值 "spacing of 1 cm or more"。
  - 修正（ff192df）：局部坐标最大幅度按水平和垂直分开记录（8.1 第 4 点），Inspector 在两者单位不同时分成 XY 和 Z 两行，相同时保持一行（9.4）；悬停文字改为 "spacing greater than 1 cm"。按维护者的要求检查了 50 km 的判断，确认有同类问题并一起修正：原来直接拿文件单位下的数值和 50,000 比较，英尺文件在约 15 km 处就提示，以度为单位的文件永远不提示，现在先换算成米。新增 1 个核心测试用例（地理坐标系、英尺）和 1 个 App 测试，并在 Engine 和 App 的地理坐标系样本上加了断言；恢复旧行为时这些测试失败。核心 212 个用例、App 41 个测试全部通过（含 ASan、WERROR、只构建核心、纯度检查）。
  - 复测（2026-12-13，ff192df 的 Release 构建；维护者要求修正后只复测这两项，不重跑完整清单；由实现方完成，不是维护者手动操作）：把 `e_geographic_pf3.las` 交给真实的 Engine 和 Inspector 视图并渲染出来检查，显示 "Max Local Magnitude XY 0.00289°"、"Max Local Magnitude Z 31.8 m"、"spacing ≈ 0.000000000233° in XY, 1.91 µm in Z"；单位相同的 `d_ftus_pf7.las`（903 US ft）和 `a_utm_pf3_v12.las`（275 m）仍是一行。Release 可执行文件里只有新的悬停文字，没有旧的；悬停提示没有在运行中的 App 里用鼠标实测。
  - [x] 手动验证清单全部通过（2026-12-13，维护者确认 15 个样本；P1、P2 修正后按维护者的要求只复测这两项，ff192df 构建）。
  - 实机复测（2026-12-13，维护者，3d80569 的 Release 测量构建，M2 Max，外接 5K 屏）：D1 原路径重载和手动转动中心（单云和多云）、D2 同一物理高度的颜色（米和英尺逐级同色，上限 18.3 m / 60.0 ft）、D3 坐标系、单位和量化提示的数据，以及 A 组回归（缓存失效、分段写入、旧画面来源、全部隐藏、零匹配、模式与搜索、连续刷新、恢复与改名、558 个真实 PCD 输入、远距离点云）均通过。发现 Height 色标下限显示 `-0.0 m` / `-0.0 ft`：稳健范围的下限是比 0 小一点的浮点舍入（原点 + Float(−原点)）。已修正，按显示精度舍入为零的数值显示为 0（9.4），commit 5529b8e。未覆盖：侧边栏粗间距标记的悬停弹窗（Release 可执行文件和源码里的文字已核对，弹窗没有截到）、真实配套算法输出、外接盘 / NAS / 冷盘、跨屏、系统内存压力（没有管理员权限；M4 时维护者已用 sudo 测过）、macOS 15。性能数据见 `docs/perf.md`"M6 收尾"：850 万点缓存未命中最慢 291.2 ms；缓存命中 p95 仍有超标（已知偏差）；1000 万点旋转 59.9–63.1 fps；压力测试不超预算、不增长；扫描 2000 个文件头都在 100 ms 以内。
  - 收尾（2026-12-16，commit 5529b8e、5ceacec、ce79183，实现方完成）：
    - 真实 LAS：3 个 DJI Terra 4.2.25 直接导出的文件（LAS 1.2，点格式 3，scale 0.0001，830 万–2,392 万点，GeoTIFF EPSG:32650，另带 liblas 写的 WKT VLR）。用 laspy 2.7.0 独立读取对照：点数、scale / offset、包围盒（与文件头相差不到半个 scale）和坐标系一致。GeoTIFF 带 ProjLinearUnits（米），单位识别为 m / m，不属于"只有 EPSG 代码"的情况。RGB 是 16 位（通道最大 65280，即 8 位值 × 256），按 16 位读取正确。所有点都是 classification 0、单次回波，没有 withheld 和 extra bytes。其中一个文件每个点的 RGB 都是 65280，RGB 模式下整片白色（见待办）。App 里缓存未命中切换到 2,392 万点的文件 435 ms，命中 23 ms；1,903 万点按住 → 63.8 fps。没有在源软件里核对同一位置的坐标（待维护者）。
    - 固定间隔切换的测量工具（`-PointLoomBench cadence` 和 `scripts/measure_cadence.sh`，见第 10 节和 `docs/perf.md`），取代维护者测量时用的临时补丁。本机跑了两轮（格式顺序相反），另用补绘延迟 300 ms 的临时构建对照：165 ms 间隔时两种格式都变慢，所有 ≥ 50 ms 的切换都落在完整补绘还在 GPU 上的时候；GPU 空闲时 LAS 和 PCD 的 p50 相差不到 2 ms，没有只属于 LAS 的慢帧；延迟改成 300 ms 只是把受影响的间隔挪到约 320 ms。是否调整补绘策略待维护者决定（见下面"已知性能偏差"）。
    - E2 追加：VLR、EVLR 各用 2,000 个硬链接和 2,000 个独立文件，读完全部文件头 53–99 ms（< 2 s）。硬链接组的时间主要花在列目录上，不能代表真实文件夹。
    - CI 的 `actions/checkout` 升到 v6（Node.js 24，v4 用的 Node.js 20 已弃用）。
- [ ] **M7 打磨与发布**：EDL、监听文件夹变化并自动刷新（在 ⌘R 的基础上）、设置窗口（内存预算、点预算、旋转步长、Smart 阈值、相机策略、转动中心标记、屏幕外自动拾取开关）、App 图标、辅助功能标签；按第 13 节准备开源（README、LICENSE、Release 打包）；打包时在 .app 里附上第三方许可证清单（Turbo、metal-cpp、fast_float 等）；LAS 点云的 Label 默认用 ASPRS 调色板（LAS 规范把 classification 定义为 ASPRS 类别；多云模式下 PCD 和 LAS 混合时按点云分别选择调色板，要改渲染快照和着色器参数。M6 计划评审时决定放到 M7）。
  - **M7 计划（维护者 2026-12-17 确认）**：拆成 4 个 PR 依次完成，每个都跑完整测试、CI 和实测，手动验证在 4 个都完成后统一做（清单在 `docs/manual-checklist.html`，每个 PR 更新）。
    1. **渲染增强**：EDL（离屏深度后处理，Inspector Display 分组和 View 菜单开关，深浅画布都可用，1000 万点交互仍 ≥ 60 fps；单色点云因此也有立体感）；Label 调色板按点云选择（LAS 用 ASPRS、PCD 用分类调色板，多云模式下 PCD 和 LAS 混合时各用各的），渲染快照和着色器按点云带调色板。
    2. **自动刷新与设置**：监听当前文件夹，去抖后按 ⌘R 的规则刷新（不抢焦点、不重置手动视角）；⌘, 设置窗口（内存预算、交互点预算、旋转步长、Smart 阈值、默认相机策略、转动中心标记、屏幕外自动拾取），保存在 `UserDefaults`，改动立即交给核心。
    3. **图标与辅助功能**：`Assets.xcassets` 的 App 图标；侧边栏、顶部控件、HUD、Inspector 和设置窗口的 VoiceOver 标签与焦点顺序。
    4. **开源与发布**：MIT `LICENSE`；第三方许可证清单打进 `.app/Contents/Resources`；英文 README（功能、深浅色截图、快捷键、构建、首次打开）；核对 Bundle ID 和仓库里没有本机路径；GitHub Releases 的 `.app` zip 打包脚本。
    - Canvas Background、点大小、EDL 开关保存到下次启动；EDL 默认关，文件夹监听默认开；全白 / 单色 RGB 的 LAS 保持现状（8.6）。
    - **第 1 阶段完成**（2026-12-17，分支 `m7-1-rendering`）：EDL（8.6）、Label 调色板 Automatic（8.6）、显示偏好保存（9.4）。核心、Metal、App 测试，警告视为错误、只构建核心、ASan 和纯度检查都通过；实测：交互时 300 万点开 EDL 离屏 7.5 ms（2880 × 1800）/ 9.2 ms（5K），App 里 1000 万点按住 → 开关 EDL 都是约 58 fps（同一时间 1000 点也是 58.6 fps，是当时系统的上限，见 `docs/perf.md` "M7 第 1 阶段"）。
    - **第 2 阶段完成**（2026-12-17，分支 `m7-2-watch-settings`）：文件夹监听自动刷新（8.3、9.2）、设置窗口（9.2，7 项设置加自动刷新，保存到下次启动）。核心、App 测试（含真实 FSEvents：往打开的文件夹写一个 PCD，约 2 s 内出现在列表里，选中项不变）和警告视为错误、只构建核心、ASan、纯度检查都通过。
    - **第 3 阶段完成**（2026-12-17，分支 `m7-3-icon-accessibility`）：App 图标和辅助功能标签（9.2）。App 测试（视口的 VoiceOver 元素和标签、色标标签）通过；VoiceOver 的完整走查需要维护者手动做（`docs/manual-checklist.html`）。
    - **第 4 阶段完成**（2026-12-17，分支 `m7-4-release`）：MIT `LICENSE`、App 内的许可证和第三方声明、英文 README、`scripts/package_release.sh`（0.1.0 的 zip 2.1 MB，解压后能启动）；从提交克隆一份干净的仓库，按 README 的步骤构建和测试都通过（不需要联网，构建后没有未忽略的新文件）；Bundle ID 是 `io.github.hyperlambdax.pointloom`，仓库里没有本机路径。
  - **2026-12-18 合入的后续改动**（合并提交）
    - #15 `a5e2c26` 规定持续写入时的刷新等待上限，扫描中收到的变化合并补刷。
    - #16 `e5ab525` 拾取后从源记录回读坐标和属性，Inspector 显示精度来源并提供 Copy XYZ。
    - #17 `de300f3` 支持多来源分组、Added Files 和空窗口、侧栏、视口三种拖放区域。
    - #18 `3296a61` 默认使用 Trackball，可切换 Turntable 并调整旋转灵敏度。
    - #19 `47e9f67` 改进右拖平移，新增 ⌥P、拖放提示、完整路径和 Show in Finder，单云切换默认 Always Frame。
    - #20 `6305d3c` 统一单文件与 Added Files 的手动及自动刷新规则，跟踪链接改指向，处理异步加载和拾取冲突。
  - **2026-12-19 本机复核**（基于 `6305d3c` 的工作区，macOS 27.2.1，合成数据）
    - #20 两项历史失败在修改测试前各重跑 12 次均未复现。首帧测试现在先确认缓存命中和 GPU 在途帧数，再核对立即绘制次数和目标点数。导航测试在同一文件实际显示、缓存和预留清零、延迟释放及取消任务完成后按字节比较。修改后各连续通过 12 次，另各通过 3 次重启进程复测。原始失败原因未定。
    - 真实 FSEvents 下每 0.1 s 写一份小 PCD，三轮在第 21 份写入期间看到列表更新（约 2.21 s）。单文件和 Added Files 的改写、删除及链接换目标后再次改写通过。三种拖放区域的处理函数、真实侧栏分组折叠与刷新隔离通过。
    - 使用独立偏好域的 Release 副本，关闭监听后未展开 File 菜单直接按 ⌘R，点云从 64,521 点更新到 9,015 点。⌥P、Show in Finder 及无滚转视角下的旋转模式切换通过。实体输入手感、悬停完整路径和实际拖放提示仍需手验。
  - **验收状态** 以上合并后的 [main CI](https://github.com/HyperLambdaX/PointLoom/actions/runs/50291905620) 已通过。发布候选仍需通过对应版本的 CI，并完成[实机清单](docs/manual-checklist.html#m7-followup)及前四节未完成项，M7 暂不勾选。

### 待办（不属于某个里程碑的未完成项）

集中记录暂时不做、但不能忘的事；做完后在对应里程碑下记录结果，并从这里删掉。

- **跨屏拖动**（M4 手动验证第 21 项）：把窗口拖到外接屏再拖回内置屏。等接上第二块屏后补测，结果记在 M4 下（2026-12-13 维护者决定暂缓）。
- **冷缓存的首次读取**：上面性能目标表的第一项要求"另外单独记录首次从磁盘读取的数据（内置 SSD 和外接硬盘各一次）"，M4 起一直没测。需要 `sudo purge`，由维护者执行，结果记进 `docs/perf.md`。
- **真实 LAS 文件**（M6）：已用 3 个 DJI Terra 导出的文件补测（见 M6 "收尾"）。还缺：其他软件导出的文件，LAS 1.3 / 1.4，其他点格式和坐标系（尤其是英尺和地理坐标系），带分类、withheld、extra bytes 的文件，很暗的 16 位 RGB（核对是否被当成 8 位而偏亮，8.1 的已知局限），真实压缩的 LAZ；在源软件里核对同一位置的坐标；用真实文件走一遍 Finder、Dock、窗口拖放和 Open Recent。结果记在 M6 下。已同意但暂缓的两种补充来源：用 PDAL 命令行（`brew install pdal`，只是维护者机器上的工具，不是依赖）把真实 PCD 转成各种 LAS；公开样本（USGS 3DEP 瓦片、PDAL 测试数据里的 autzen），只用于手动验证、不提交，下载前确认许可证。
- **GeoTIFF 只有 EPSG 代码、没有单位键**（M6 发现，laspy 写 LAS 1.2 / 1.3 时就是这样）：现在按 8.1 "未给出单位"处理，英尺坐标会按米标注、Inspector 注明 "Units not specified · assumed metres"。如果真实文件里也常见，再考虑内置一张常用 EPSG 代码的单位表；这和"不引入 EPSG 数据库"有取舍，由维护者决定。DJI Terra 的 3 个文件都带单位键，不受影响（0 / 3）。
- **真实配套算法输出**（复测 A9）：把原始点云和同一坐标系下的算法结果叠加，核对对齐、显示开关、切换活动点云、F / ⇧F 和拾取。需要维护者提供数据。
- **侧边栏粗间距标记的悬停弹窗**（复测 D3）：鼠标停在 2 cm 样本的标记上，截图确认 "spacing greater than 1 cm"；1 cm 样本没有标记。
- **外接盘、NAS 和 macOS 15**：慢盘上的大文件加载、Esc 取消、切换和 ⌘R，HUD、Inspector 和画面一致；有 macOS 15 的机器时用标准 Release 验证启动、打开、搜索、多云、快捷键、菜单和多屏，Debug 菜单隐藏。

已知性能偏差（不是待办，记录在案）：850 万点缓存命中切换 p95 > 50 ms，维护者 2026-12-06 决定保留 8.6 的完整绘制规则（见 M4 和 `docs/perf.md`）。2026-12-16 的固定间隔测量（`docs/perf.md`"M6 收尾"）确认 LAS 和同属性 PCD 都是这个原因：间隔约 165 ms 时 74–84% 的切换落在完整补绘还在 GPU 上的时候；把补绘延迟改成 300 ms 只是把受影响的翻页节奏挪到约 320 ms，停手后恢复完整画质也从约 180 ms 变成约 330 ms。维护者 2026-12-17 决定 v1 保留这个规则，"分块完整补绘"列入第 12 节 v1 之后的候选。

### 性能目标（在开发机上实测并汇报）

以下是工程目标，不是已测数据。在第 4 节列出的测试机上实测，按 p50 / p95 记录到 `docs/perf.md`，注明机器、文件、窗口分辨率、缩放倍数、点大小和属性组合。

| 指标 | 目标 | 测量条件 |
|---|---|---|
| 850 万点 binary PCD，从按键到新文件第一帧真正呈现 | < 500 ms | 应用缓存未命中、系统文件缓存已命中；另外单独记录首次从磁盘读取的数据（内置 SSD 和外接硬盘各一次） |
| 切换到 GPU 端已就绪的文件 | p95 < 50 ms | 不经过去抖 |
| 1000 万点交互 | ≥ 60 fps | 加载 1000 万点、交互时绘制 300 万点；固定窗口分辨率和缩放 |
| 1000 万点块级打乱 | < 100 ms | — |
| 扫描 2000 个文件的文件头 | < 2 s | 系统文件缓存冷、热两种情况分别记录 |
| 内存 | 实际分配不超过预算 | 连续切换 300 次后内存不持续增长 |

ASCII 格式的 PCD 不要求达到这些目标，但必须显示进度，并且不能卡住界面（M2 的同步加载阶段除外）。

## 12. 不做 / 以后再说

**不做**：点云编辑、ICP 配准、导线提取 / 拟合、CSF / PMF 滤波、复杂的分类工具、Mesh / 3DGS、Web 分享、坐标参考系重投影、完整替代 CloudCompare、测量和裁剪。

**v1 之后的候选**（按价值大致排序）：

1. 按任意数值字段着色（比如 cluster_id 用分类色、拟合残差用色带），配合图例和上下界设置——对调试算法输出很有用，读取器已经保留了全部字段信息，Dataset 也能按需重读任意字段。
2. 多云模式下的"浏览替换"：固定一份参考点云，用一个快捷键连续翻其他文件，每个都自动叠在参考点云上。
3. 锁定转动中心（切换活动点云时也不变）。
4. 渐进式预览：先显示空间上有代表性的一部分点，再补全（加载状态机里可以插入 `previewReady`）。
5. 每个文件单独保存视角（书签）、前 / 侧 / 顶视图。
6. LAZ（到时再评估 PDAL 或 LASzip）、PLY。
7. LOD / 八叉树、磁盘缓存（只有数据规模明显变大时才需要）。
8. 按文件头内容过滤（比如 `points>1M`）、自定义 label 映射文件。
9. 分块完整补绘：停手后的完整补绘拆成不超过点预算的几帧画完，切换文件时最多等一小块（约 8 ms），而不是整帧（850 万点约 28 ms）。解决上面"已知性能偏差"里缓存命中切换 p95 > 50 ms 的问题（维护者 2026-12-17 决定放到 v1 之后）。
10. 其他平台：新增 `PointLoomVulkan` 和对应的外壳，核心不动。到时再定目标系统版本、窗口系统、打包方式。

**长期设想**（这也是取名 PointLoom 的原因：把点"织"成结果）：加入一些基础的点云处理算法，以及类似 Coze 的节点式工作流模块——用户自己搭建处理流程，App 显示经过这个流程处理后的结果。处理算法和工作流的执行引擎放在核心里，从 Dataset 取数据；节点编辑器的界面比较复杂，如果到时候也要做其他平台，届时再评估外壳是否统一用 Qt。

架构上要给这些功能留余地，但不要提前实现。

## 13. 开源与分发

项目计划开源到 GitHub，从 M0 起就按开源仓库的标准维护：

- **别人 clone 下来就能构建**：不提交生成的 `.xcodeproj`、`build/` 目录和任何样例数据（`tests/fixtures/` 里的小样本除外）；第三方库放在 `third_party/`，构建不需要联网。README 写明构建依赖：Xcode 26+、Metal Toolchain（Xcode 26 起需要单独下载：Xcode ▸ Settings ▸ Components，或 `xcodebuild -downloadComponent MetalToolchain`）、XcodeGen、CMake。
- **语言**：代码、注释、commit message、README 用英文。
- **仓库里不出现个人信息**：代码和配置里不能有本机路径、用户名。样例数据路径只通过环境变量 `CLOUD_SAMPLE_DIR` 读取；Bundle ID 在 `project.yml` 里集中配置，建议用 `io.github.<GitHub 用户名>.pointloom` 这种格式。
- **Release**：GitHub Releases 里提供打包好的 .app（zip），暂不做 Developer ID 签名和公证。README 里说明首次打开的方法：系统设置 → 隐私与安全性 → 点击 "Open Anyway"。打包用 `scripts/package_release.sh`（M7）：标准 Release 构建（没有 Debug 菜单，脚本会检查）、ad hoc 签名（带 hardened runtime）、`ditto` 打成 `PointLoom-<版本>-macOS-arm64.zip` 并生成 `.sha256`，输出到 `dist/`（不提交）；发布（`gh release create`）由维护者手动做。
- **许可证文件**（M7）：根目录 `LICENSE`（MIT）；App 的构建阶段运行 `scripts/third_party_notices.sh`，把 `LICENSE.txt` 和 `ThirdPartyNotices.txt`（编进 App 的 fast_float、Turbo、metal-cpp 的版本、来源和完整许可证文本；Catch2、liblzf 只用于测试，不列）放进 `.app/Contents/Resources`，Help 菜单可以打开。
- **以后**：如果加入 Apple Developer Program，再加 Developer ID 签名 + 公证的脚本，到时再定。
- README 包含：功能介绍、截图、键盘快捷键、构建步骤、首次打开说明。LICENSE 用 MIT（维护者 2026-12-17 确定）。

## 14. 变更记录

需求或架构有变化时，在 `docs/adr/` 里新增或更新 ADR，并在这里追加一行：

| 日期 | 变更内容 | 原因 | 影响的 ADR / 里程碑 | 测试结果 | 是否改变 v1 范围 |
|---|---|---|---|---|---|
| 2026-11-22 | 合并 PRD v0.1 与之前的 SwiftUI 版 SPEC | 统一成一份文档 | ADR-001 至 ADR-010 | — | 是：叠加模式改为 M5，LAS 改为 M6 |
| 2026-11-22 | 项目改名为 PointLoom（织点），补充长期设想 | 为以后加入处理算法和工作流留出空间 | 第 12 节 | — | 否 |
| 2026-11-26 | 架构改为厚 C++ 核心 + 薄 SwiftUI 外壳；渲染器用 metal-cpp 实现 | Mac 性能优先，同时保留迁移的可能 | ADR-001、ADR-011 至 ADR-013 | — | 否 |
| 2026-11-27 | 相机位姿和转动中心分开存储；新增 P / ⇧P、⌥ 居中、屏幕外自动拾取 | 旧模型无法做到"更换转动中心时画面不动" | ADR-009 | — | 否 |
| 2026-11-27 | v0.4：拆分 Core / Metal / Bridge 构建目标；Facade 去掉 Metal 指针，改为渲染快照 + 分配器 + 拾取协议；数据源与显示缓存分离、可重建的索引映射；峰值内存预算与延迟释放；三种版本号，选中 / 请求 / 显示分开记录；分块读取替代 mmap；用 std::thread + fast_float 绕开标准库差异；原点取抽样中位数；double 包围盒、完整范围取景、固定近平面；GPU 布局约定；PCD 兼容性补充与 PCL / Open3D 样本；多云采用单云 / 多云两种模式；M5 纳入 MVP；去掉 Ubuntu 相关要求 | 外部审查报告 + 多云方案讨论 | ADR-002 至 ADR-016；全部里程碑 | — | 是：MVP = M0–M5 |
| 2026-11-27 | v0.5：平移只移动相机，转动中心的世界坐标不变；转动中心不在屏幕上时，旋转和缩放前都自动拾取，四级查找，兜底深度不再直接用原距离；缩放到下限后前推；按键只有一条派发路径，焦点由 App 处理；Facade 增加时钟注入 / `nextDeadline` / `setViewport` / `releaseAllInputs`，去掉 std::optional 等模板类型和 C 数组；多云模式下搜索不改变活动点云，可见点云固定在 Visible 分组；补充多云和"正在显示"情况下的加载、淘汰规则，新工作区清空可见集合；M2 加入 ⌘R 刷新、改写检测和同步加载；原点改取第一个读取块的中位数；R 键用 XY 主方向；sRGB 方案、方点 / 圆点、拾取选择规则、GPU 回调线程、前沿去抖、最小半径、.pcd 类型声明、按键识别；核心纯度检查脚本（不加 Linux 任务）；依赖放进 third_party；Xcode 26+；代码和 commit 用英文；里程碑加复选框 | 复审 | ADR-002、ADR-009、ADR-013，新增 ADR-017、ADR-018；M0–M5 | — | 否（⌘R 从 M7 提前到 M2） |
| 2026-11-27 | M0：新增 ADR-019（Swift 导入 Engine 的方式）、ADR-020（App 链接原生库的方式，只支持 arm64） | SPEC 7.1 和第 4 节要求把这两项选择记录下来；只支持 arm64 由维护者确认 | ADR-019、ADR-020；M0 | 核心、Metal、App 测试全部通过（含 ASan） | 是：不支持 Intel Mac |
| 2026-11-27 | 明确 8.7 缩放下限中的"活动点云半径"为稳健包围盒的半对角线 | 原文没有定义，M0 实现时提出，维护者确认 | 8.7；M0 | 相机数学测试通过 | 否 |
| 2026-11-28 | M1：新增 ADR-021（块级打乱在解码时完成，不用打乱临时区；稳定压实；统计量用显示前缀；共享缓冲区用默认 CPU 缓存模式）；PCD 文件头不认识的关键字跳过并警告、未知 DATA 报错、VIEWPOINT 只保存；源坐标量化间距 F4 / F8 按各自的浮点间距、I / U 为 1、取三轴最大值；对照 PCL 1.15 确认 `_` 字段、ascii 的 rgb 和文件末尾补齐的处理；解码接口分为读文件头、规划容量、解码三步；原点的"第一块"实现为前 65536 个有效点；8.4 峰值内存去掉打乱临时区 | M1 计划评审时维护者确认；PCL 细节来自源码和样本 | ADR-021、ADR-002、ADR-006、ADR-014；7.3、8.1、8.2、8.4；M1 | 核心测试全部通过（含 ASan、PCL / Open3D 样本） | 否 |
| 2026-11-28 | M1 补充：原点取文件开头前 65536 个有效点（不足时用全部有效点，没有有效点时按空点云处理），同步到第 6 节和 ADR-002；`COUNT` 为 0 的字段按 PCL 删除并记警告，x / y / z 报错；8.1 新增"文件头的兼容规则"（写明"像关键字"的判定、空行跳过、数据区后的多余字节静默接受）、"数据区的兼容规则"和"与 PCL 的差异"清单 D1–D18，每条都有测试；M4 增加"无效点多时换用合适大小的显示缓冲区" | 维护者对 M1 汇报的确认 | ADR-002、ADR-021；第 6 节、8.1、第 11 节；M1、M4 | 核心测试全部通过（含 ASan） | 否 |
| 2026-11-28 | M2：读取器在后台线程解码（同一时间一个解码任务，最多两个点云，不做缓存和预读，旧点云延迟释放）；新增 ADR-022（App 直接弹出打开对话框，核心返回 `OpenResult`，打开成功才加入 Open Recent，过滤和拖放按扩展名）；7.2 的 Facade 草案改为返回 `OpenResult`、列表用 `fileRows()` + `rowsRevision`、去掉 `ShowOpenPanel`；M2 切换文件时保持视角，F / R 可用；.pcd 声明为 imported type `org.pointclouds.pcd`，并列上系统当前分配的动态标识，打开优先级用 Alternate；8.3 补充：列表完成后自动选中第一个文件、包目录按扩展名清单判断、指向文件的符号链接照常列出、搜索接受全角空格 | M2 计划评审时维护者确认（后台加载、ADR-022、相机、类型标识）；其余为实现时的细化 | ADR-022；7.2、8.3、9.2、第 11 节；M2 | 核心、Metal、App 测试全部通过（含 ASan） | 否 |
| 2026-11-28 | M2 手动验证后的修正：8.3 写明单击已经选中的行也算再次选中（检查是否被改写、重试读取失败的文件、重新开始被取消的加载），不算一次切换，也不打断正在进行的重新加载 | 维护者手动验证 M2 时发现第 5、6 项失败：单击已经选中的行没有任何反应 | 8.3；M2 | 核心、Metal、App 测试全部通过（含 ASan） | 否 |
| 2026-11-28 | M2 手动验证后的修正：9.4 的搜索框由 `TextField` + `@FocusState` 改为自定义的 `NSSearchField`（`NSViewRepresentable`），⌘F 的菜单动作同步取得焦点；列表焦点仍用 `@FocusState` | 维护者手动验证 M2 第 7 项时，紧接 ⌘F 输入的 f 丢失。复现确认：`@FocusState` 在已经排队的按键之后才生效，这些按键被当成 F / R 交给了核心。维护者选择方案 A | 9.4；M2 | 核心、Metal、App 测试全部通过（含 ASan）；新增托管在 App 里的回归测试，走真实菜单 | 否 |
| 2026-11-28 | M3：着色偏好规则（偏好初始为 RGB，每个点云按自己的属性回退到 RGB / Height，多云下各自判断，界面显示活动点云的模式）；色带范围由参与绘制的点云共用（多云取并集）；Label 默认分类调色板，ASPRS 预设（0、1 灰色，英文标准名）在 View 菜单切换，色标列出类别和点数（解码时全量计数）；Height 用 Turbo（两端裁掉一段），Intensity 灰度带下限；Turbo colormap（Apache-2.0）加入第 4 节白名单；拾取 M3 做异步主干（15×15、读回、版本校验、第 3、4 级兜底），61×61 和完整测试在 M4；拾取渲染与屏幕显示一致并画全部点；自动拾取期间暂存手势、250 ms 超时兜底；切换提示的四种文字；M3 的工具栏三项和菜单；M7 增加"打包时附第三方许可证清单" | M3 计划评审时维护者确认；暂存手势、超时和提示文字为实现时的细化 | 第 4 节、7.2、7.3、8.6、8.7、9.4、第 11 节；M3、M4、M7 | 核心、Metal、App 测试全部通过（含 ASan） | 否 |
| 2026-11-28 | M3 手动验证后的修正：9.3 的视口改为显式绘制（`enableSetNeedsDisplay = false`，由视口自己的 display link 调用 `draw()`），不再依赖 `MTKView` 内部的绘制调度；双击列表行时，如果文件已经显示（双击的第一下已经把小文件切换出来，或双击的就是当前行），同样执行 Fit Active 并提示 Framed（8.7 原有规则，实现漏了这条路径） | 维护者手动验证 M3：带文件夹冷启动时视口全白；双击列表行没有出现 Framed。复现确认：冷启动时 `MTKView` 内部的调度一次都不触发，直接调用 `draw()` 正常；双击的第二下到达时文件已显示，只取景不提示 | 9.3、8.7；M3 | 核心、Metal、App 测试全部通过（含 ASan）；新增视口显式绘制的测试和双击时序的核心测试；冷启动和真实列表双击在前台 App 中实测 | 否 |
| 2026-11-28 | M3 手动验证后的澄清：8.7 的缩放说明写明持续放大最终会穿过原来的点，这是有意的（为了在密集点云里还能继续前进），到达下限后每格滚轮只前进下限距离的约 11%；新增测试：到达下限后单格前进不超过下限距离的 12%，越过原来的点至少要 9 格 | 维护者手动验证 M3 第 8 项时，连续滚动越过了最初拾取的点，与验收清单"不会穿过去"的写法不符。规则本身符合 8.7，维护者决定保留规则、修正清单 | 8.7；M3 | 核心测试全部通过（含 ASan）；新测试在步长变大时失败（敏感性已验证） | 否 |
| 2026-11-29 | M4：加载任务的完整状态机（需要时重读文件头 → 等内存 → 解码 → 需要时换小缓冲区 → 上传中 → 就绪）；记账分已用 / 预留，判断按"留下来的内存"、解码等正在释放的内存真正释放后才开始；缓存和预读（过滤后列表的相邻项，+1、−1、+2、−2 按上次移动方向，多云模式不预读，同一时间一个预读；淘汰：预读范围外按最近使用，范围内按 −2、+2、−1、+1；预读不淘汰优先级更高的缓存，放不下或会成为子集时跳过；过时的请求在新预读范围内时降级为预读）；子集点云不缓存，binary_compressed 放不下时报 `ExceedsMemoryBudget` 并给出所需内存；内存压力 warning 清预读缓存、critical 只留屏幕上的点云；无效点超过 25% 时在发布前换小缓冲区（预算要能同时容纳新旧两块，旧的立即释放）；从未发布的分配立即释放；视口显示的不是选中文件时一律变暗，HUD 写 "Failed to load A · showing B"；凡是让相机连续变化的操作都计入点预算；自动拾取一次渲染 61×61、先看中央 15×15；Inspector 跟随选中文件，加载前显示 "—"；性能面板内容；呈现回调 `deliverFramePresented`；`debugSetCacheEnabled`；侧边栏只有请求的文件转圈；LZF 流式解压已测量、不实现 | M4 计划评审时维护者确认（十条及补充）；呈现回调、记账细节、从未发布的分配立即释放为实现时的细化 | 7.2、7.3、8.3、8.4、8.6、8.7、9.4、第 11 节；M4 | 核心、Metal、App 测试全部通过（含 ASan）；新增加载、缓存、预算、压力测试 | 否 |
| 2026-12-02 | M4 补充修正：`FileRow` 不再带选中状态（去掉 `active`，`visible` 只用于多云模式），`rowsRevision` 只随列表内容变化；App 只在行内容确实不同时才更新列表，菜单、工具栏、窗口布局各自只观察一份小状态，隐藏的 Inspector 不随切换更新；切换后的第一帧受点预算限制，150 ms 后画全部点（8.6）；呈现回调带上"是否真的显示"，测量时排除没上屏的帧 | 维护者手动验证 M4 后，缓存命中切换 p95 仍超过 50 ms；Instruments 显示每次切换都在主线程上重新比对整个文件列表、重建菜单栏，隐藏的 Inspector 也在更新。维护者决定先降 SwiftUI 刷新、第一帧受点预算限制，不改 9.3 | 7.2、7.3、8.6；M4 | 核心、Metal、App 测试全部通过（含 ASan）；新增切换不改变行和菜单的测试、第一帧受点预算的测试 | 否 |
| 2026-12-06 | M4 第二次补充修正：新增 ADR-023，9.3 的绘制调度加一个例外——文件切换（`HudInfo::displayed` 变化）后的第一帧在这次调用返回前、SwiftUI 刷新之前直接绘制，GPU 上最多一帧未完成时才这样做，否则仍交给 display link；主线程上发出的 `NeedsRedraw` 在回调里同步标记重绘；桥接层统计 GPU 上未完成的帧数；视口可能比 HUD 和侧边栏早约一帧显示新文件 | 第一次补充修正后，缓存命中的切换 p95 仍超过 50 ms，原因是重绘请求排在 SwiftUI 刷新后面。维护者选择改 9.3，接受 HUD 晚一帧，立即绘制只用于文件切换 | ADR-023；第 6 节、9.3、第 11 节；M4 | 核心、Metal、App 测试全部通过（含 ASan、WERROR）；新增切换在调用返回前画出第一帧的 App 测试（修改前失败）；558 行的 p95 达到 50 ms 以内，850 万点仍未达到 | 否 |
| 2026-12-06 | M4 手动验证后的修正：9.4 性能面板放不下时排到 HUD 下方（仍靠右），HUD 和性能面板放在同一个顶部布局里，以叠加层方式放置，不影响窗口尺寸；8.4 进度环旁边显示整数百分比（完成前最多 99%）；8.6 的 150 ms 完整绘制规则保留，850 万点切换 p95 记为已知性能偏差 | 维护者手动验证 M4：窗口约 1,147 pt 宽、同时打开性能面板和 Inspector 时，性能面板盖住文件名、加载状态和错误原因；进度环没有数字。维护者选择"放不下时排到 HUD 下方"和"加数字百分比"，并决定保留 8.6 规则 | 8.4、8.6、9.4、第 11 节；M4 | App 测试全部通过；新增布局排列、真实面板在窄视口下不重叠、百分比格式的测试 | 否 |
| 2026-12-06 | M4 复测后的修正：9.4 的 toast 也由顶部布局摆放，顶部居中；会挡住 HUD 或性能面板时移到它们下方，仍居中 | 维护者复测：窗口较窄时 HUD 挡住 "Kept view" 提示，只能看到后半部分 | 9.4；M4 | App 测试全部通过；新增 toast 排列和真实视图下 toast 不被遮挡的测试（去掉下移逻辑时失败） | 否 |
| 2026-12-06 | M5 多云细则：没有可见点云时打开显示开关同时设为活动点云；↑/↓ 和活动点云转移按侧边栏行顺序（Visible 分组在前，距离相同取下面）；还有其他可见点云时放不下的文件不加载子集、拒绝打开显示开关；非活动可见点云用预读空出来的解码位置按列表顺序逐个加载，只按 epoch / revision / 仍然可见校验；打开显示开关后正在加载的行转圈；多云模式不变暗，活动点云加载、失败、取消都不影响其他可见点云的亮度和视角，Esc 只取消活动点云的加载；切换活动点云不提示 Kept view，双击行仍提示 Framed；可见集合 ≥ 2 时提示 Alignment not verified；By Cloud 色标只在多云模式显示（活动点云加粗，最多 12 行，超出写 "+ N more"，颜色按 FileId 在工作区内稳定） | M5 计划评审时维护者确认 | ADR-010、ADR-016；第 6 节、8.4、8.6、8.8、9.4；M5 | 核心、Metal、App 测试全部通过（含 ASan、WERROR）；新增多云核心测试和 App 测试，并确认去掉"打平取下面"和"不变暗"的实现时测试失败 | 否 |
| 2026-12-06 | M5 界面调整：9.4 多云模式的显示开关由眼睛图标改为 By Cloud 颜色的复选框（`FileRow` 带上颜色），可见的行不再加底色 | 维护者认为眼睛图标和底色不美观，在两种候选（彩色复选框、色点）和"悬停时才显示"中选了彩色复选框，并选择去掉底色 | 9.4；M5 | 核心、App 测试全部通过 | 否 |
| 2026-12-06 | M5 手动验证后的修正：9.4 文件列表关闭按字母选行；打开显示开关或单击行被拒绝时，复选框和选中高亮显示核心的实际状态；性能面板的帧率要求连续绘制至少 0.25 s | 维护者手动验证 M5：列表有焦点时按 F 选中了 far_A（维护者定位到按字母选行）；内存不足被拒绝后复选框仍勾选、选中高亮停在被拒绝的行；反复开关 Inspector 时出现 5 万多 fps（GPU 上排队的两帧几乎同时完成） | 9.4、第 11 节；M5 | 原生测试（新增桥接层的帧率测试）和 App 测试全部通过；新增列表有焦点时按 F 的托管测试（去掉修正时失败）、被拒绝的复选框和行的测试（修正前失败） | 否 |
| 2026-12-13 | M6 计划：8.1 新增"读取层结构"（`CloudHeader` + 共用 `RecordReader` 和 `DisplayBuilder`）和"LAS 格式要点"：只支持 1.2–1.4，版本和点格式不匹配只警告（影响读取正确性的才报错）；RGB 按全部有效点的最大通道值判断 8 / 16 位，复用颜色缓冲区，首次遇到大于 255 时清零已写入的 RGB 再统一取高 8 位；withheld 照常显示、Inspector 计数；LAZ 按内容判断，读文件头和坐标系、不解码；GeoTIFF / WKT 坐标系和 EVLR，不引入 EPSG 数据库、不重投影；水平 / 垂直单位分开，已知非米单位按原单位标注，未知按米并注明，地理坐标系在 HUD 提示；源坐标量化间距一律换算成米，提示阈值由"大于等于 1 cm"改为"大于 1 cm"（留 1e-6 相对容差）；9.2 声明 .las、不声明 .laz；9.4 只有 LAS / LAZ 行显示格式和版本，Inspector 显示文件头警告和 LAS 信息，界面文字不写死 PCD；第 10 节加入 LAS 测试和 laspy 样本；LAS 默认 ASPRS 调色板放到 M7 | M6 计划评审时维护者确认 | 8.1、8.3、8.5、9.2、9.4、第 10、11 节，ADR-002、ADR-005、ADR-007；M6、M7 | — | 否 |
| 2026-12-13 | M6 手动验证后的修正：8.1 第 4 点的局部坐标最大幅度按水平（x / y）和垂直（z）分开记录，都按文件的单位保存，50 km 的判断先换算成米；9.4 Inspector 的局部坐标最大幅度和显示重建坐标的量化间距按点云的单位标注，水平和垂直单位不同时分成 XY 和 Z 两个值；侧边栏量化提示的悬停文字改为 "spacing greater than 1 cm" | 维护者手动验证 M6：地理坐标系的文件（x / y 是度、z 是米）在 Inspector 里把来自 z 的 31.8 m 标成 31.8°，显示重建坐标的量化间距也标成度；检查后确认 50 km 的判断同样没有换算单位（英尺文件在 15 km 处就提示，以度为单位的文件永远不提示）；侧边栏的悬停文字还是旧阈值 "1 cm or more" | 8.1、9.4、第 10、11 节，ADR-002；M6 | 核心（含 ASan、WERROR、只构建核心）和 App 测试全部通过；新增的核心和 App 测试在恢复旧行为时失败 | 否 |
| 2026-12-15 | 9.4 Inspector：地理坐标系的 XY 显示重建量化间距后面附上换算成米的近似值（"(≈ 25.9 µm)"），由核心按坐标系单位换算后交给界面（`InspectorInfo::displayQuantizationHorizontalMetres`）；线性单位不附 | M6 验收汇报里提出的可选优化，维护者要求实现：以度为单位的间距（约 2.3e-10°）无法直接读懂 | 9.4；M6 | 核心（含 ASan、只构建核心、纯度检查）和 App 测试全部通过；新增断言在去掉或反转地理坐标系条件时失败 | 否 |
| 2026-12-16 | 9.4：色标数值和坐标按显示精度舍入为零时显示为 0，不带负号，看得出的负值保留负号；第 10 节：App 的 Debug 测量入口写进测试章节，新增固定间隔切换的测量（`-PointLoomBench cadence`、`scripts/measure_cadence.sh`） | 维护者实机复测 D2 时 Height 色标下限显示 "-0.0 m" / "-0.0 ft"（稳健范围下限是比 0 小一点的浮点舍入）；M6 收尾清单要求把测量用的临时补丁整理成能一次跑完六组的正式工具 | 9.4、第 10、11 节；M6 | App 测试全部通过，新增测试在去掉修正时失败；核心（WERROR、只构建核心、纯度检查）通过；测量工具在本机跑完六组 | 否 |
| 2026-12-17 | PR #4（维护者）：8.7 新增"视口尺寸变化"（沿用上次取景的包围盒按新宽高比调整距离，手动操作后保持手动视角直到下次取景，保持视角切换文件时延续原状态）；9.4 Inspector 顶部加 Display 分组（点大小步进器、Camera on Switch），工具栏去掉点大小和 Camera on Switch；Inspector 变宽时画布控件和色标不被遮挡 | 维护者调整 Inspector 布局时发现：窗口变窄、开合 Inspector 时控件被遮住，已取景的点云跑出视口 | 8.7、9.4；M7 前 | 核心和 App 测试、CI 通过（记录补于 PR #5 审阅后） | 否 |
| 2026-12-17 | PR #5（维护者）：9.4 悬浮侧边栏和 Inspector（外边距 8 pt、圆角 19 pt）、整窗 Metal 画布和局部子视口（裁剪矩形，指针坐标减去视口偏移）、画布上方的工具栏；界面跟随系统深浅色，Canvas Background（Auto / Dark / Light，本次会话内有效）；8.6 深色 / 浅色两套画布主题（背景、色带、调色板、标记和方向轴颜色都在 `ColorTables`）；8.6 / 8.8 多云模式点数多的点云先画，之后的点云深度比较用 `greater-equal`，第一个点云仍用 `greater`；方向轴加描边和端点；项目名统一写作 PointLoom（Bundle ID 不变，最近打开列表从旧的 UserDefaults 键迁移） | 维护者重做界面：系统分栏和 Inspector 的外观与画布不协调；浅色界面下深色画布太突兀；多云模式下从原始点云提取的导线和原始点云坐标重合时被挡住 | 8.6、8.8、9.4；M7 前 | 核心、Metal 和 App 测试、CI 通过；审阅后补了绘制顺序和深度相同时胜出的测试（还原旧行为时失败） | 否 |
| 2026-12-17 | PR #5 审阅后的修正：工具栏的分段控件只在打开"全键盘控制"时接受焦点（和系统 `NSSegmentedControl` 一样），否则点击后焦点留在控件上，← / → 改的是选中项而不是旋转视图（8.5）；删掉 `MetalRenderer.hpp` 里重复的浅色背景值（只在 `ColorTables` 定义） | 审阅发现：控件的 `acceptsFirstResponder` 恒为 true，按 AppKit 规则点击就会成为第一响应者，而 KeyboardRouter 在它有焦点时把 ← / → 交给它 | 8.5、8.6；M7 前 | 核心、Metal 和 App 测试通过；点击后按 ← 的实机检查列入手动清单（测试窗口不能成为 key window，合成的点击不送达） | 否 |
| 2026-12-17 | M7 第 1 阶段：8.6 EDL 后处理（半径 1 pt 的 8 个邻居，log2 深度差，`exp(−300 × 平均差)`，背景邻居算 0.004，视口外不算，叠加层在 EDL 之后画；同一颜色目标上的第二个 pass，深度附件要能被着色器读取）；8.6 Label 调色板默认 Automatic（LAS 用 ASPRS、PCD 用分类调色板，按点云选择，View ▸ Color ▸ Label Colors 可强制统一），渲染快照的调色板从整帧移到每个点云，色标用活动点云的调色板；7.2 Facade 加 `setEyeDomeLighting`，`LabelPalette` 加 `Automatic`；9.4 Inspector Display 分组加 EDL 开关，View 菜单加 Eye-Dome Lighting；点大小、EDL、Canvas Background 保存到下次启动；7.4 EDL 在 gamma 空间相乘，不需要 ADR；`render_bench` 加 `--cloud` / `--edl` / `--light` / `--save` | SPEC 第 11 节 M7，维护者 2026-12-17 确认的计划；单色点云看起来是平的 | 7.2、7.3、7.4、8.6、9.4、第 11 节；M7 | 核心（新增 EDL 开关、LAS / PCD 调色板和多云混合的测试）、Metal（EDL 压暗、视口边缘、叠加层不被压暗、空帧不变、同一帧里不同调色板）、App（偏好保存和恢复）测试全部通过，还原旧行为时新测试失败；警告视为错误、只构建核心、ASan、纯度检查通过 | 否 |
| 2026-12-17 | M7 第 2 阶段：8.3 自动刷新（FSEvents 监听当前文件夹，只算点云、文件夹和重新扫描通知，核心 0.3 s 去抖后按 ⌘R 的规则刷新，不提示、不抢焦点、不动相机，打开新工作区时丢掉；默认开）；9.2 设置窗口（⌘,）：内存预算（256 MiB–75% 物理内存，调小时丢缓存）、移动时每帧点数、旋转步长（1–45°）、Smart 阈值（0.5–20）、Camera on Switch、Pivot marker（Show Briefly / Always Show）、屏幕外自动拾取开关、自动刷新开关，Restore Defaults；全部保存到下次启动；7.2 Facade 加 `ViewerSettings`、`setSettings` / `settings` / `defaultSettings`、`notifyFolderChanged`，`UiSnapshot` 加 `workspaceFolder` | SPEC 第 11 节 M7 和 8.5 / 8.7 / 8.4 里写着"可以在设置里修改"的几项；维护者 2026-12-17 确认的计划 | 7.2、8.3、8.4、8.5、8.6、8.7、9.2、9.4、第 11 节；M7 | 核心（钳制和默认值、旋转步长、一直显示的转动中心标记、点预算、调小内存预算丢缓存、关掉自动拾取、0.3 s 去抖和取消）、App（设置保存 / 恢复 / Restore Defaults、FSEvents 过滤规则、真实 FSEvents 刷新和关闭监听）测试全部通过，还原旧行为时新测试失败；警告视为错误、只构建核心、ASan、纯度检查通过 | 否 |
| 2026-12-17 | M7 第 3 阶段：9.2 App 图标（`scripts/make_app_icon.swift` 生成 `AppIcon.appiconset`，`project.yml` 设 `ASSETCATALOG_COMPILER_APPICON_NAME`）；9.2 辅助功能：视口作为一个命名的 VoiceOver 元素，HUD、色标、Inspector 行合成元素，toast 播报，按键提示、侧边栏状态图标和面板开关有标签 | SPEC 第 11 节 M7；维护者 2026-12-17 确认的计划 | 9.2、第 11 节；M7 | App 测试全部通过（新增视口元素和色标标签的测试）；VoiceOver 走查列入手动清单 | 否 |
| 2026-12-17 | M7 第 4 阶段：第 13 节 LICENSE 用 MIT；构建时把 `LICENSE.txt` 和 `ThirdPartyNotices.txt` 放进 App 的 Resources，Help 菜单打开；`scripts/package_release.sh` 打包 Release zip；README 改写（功能、下载和首次打开、快捷键、构建、打包、许可证）；偏好只在和默认值不同时写入 | SPEC 第 11、13 节 M7；维护者 2026-12-17 选定 MIT | 第 11、13 节；M7 | App 测试全部通过；打包脚本实际跑通，zip 解压后能启动；干净克隆按 README 构建和测试通过 | 否 |
| 2026-12-17 | LICENSE 的版权人写 "HyperLambdaX"；0.1.0 暂不发布；PR #6–#10 合进 `main`，已合并的分支全部删除 | 维护者决定 | 第 13 节；M7 | 只改文字 | 否 |
| 2026-12-18 | #15 自动刷新增加 2 s 等待上限，遍历中合并后续通知 | 避免持续写入时无限推迟刷新或反复中断扫描 | ADR-018、8.3、M7 | 假时钟下连续写入、遍历中补刷测试通过 | 否 |
| 2026-12-18 | #16 拾取后按源记录索引回读坐标和属性，Inspector 可复制 XYZ | 保留源文件精度，区分显示坐标和源坐标 | 8.7、9.4、M7 | 数据集、拾取和 Inspector 格式测试通过，真实数据对照待测 | 否 |
| 2026-12-18 | #17 多来源工作区、分组及分区拖放 | 同时对比不同目录的原始点云和算法结果 | ADR-016、8.3、8.8、M7 | 工作区、引擎及拖放逻辑测试通过，分组折叠待实测 | 否 |
| 2026-12-18 | #18 新增 Rotation Mode（默认 Trackball，可选 Turntable）和 Rotation Sensitivity，← / → 始终绕世界 Z 轴 | 改善近俯视角的拖动方向，保留转台操作 | ADR-009、ADR-024、8.7、M7 | 相机数学、Metal 精度、偏好保存与恢复测试通过，鼠标和触控板手感待测 | 否 |
| 2026-12-18 | #19 右拖按相邻画布像素差平移，⌥P 恢复默认转动中心并保持画面，单云默认 Always Frame，保留已存偏好，补充拖放和文件定位提示 | 保持平移跟手，便于恢复视角操作和区分同名文件 | ADR-008、ADR-009、8.5、9.4、M7 | 模拟右拖、⌥P 和切云测试通过，实体触控板及 Finder 待测 | 否 |
| 2026-12-18 | #20 单文件和 Added Files 支持覆盖、删除和链接改指向，取景时丢弃过期拾取 | 防止外部结果改写后仍显示旧内容或旧回调移动视角 | 8.3、8.7、M7 | PR 记录首帧和导航内存各失败一次，各自重跑 5 次及全量 55 项通过，缺少原始失败现场 | 否 |
