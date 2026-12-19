# 架构决策记录（ADR）

本目录记录 PointLoom 的架构决策。ADR-001 至 ADR-018 按 `SPEC.md` 第 6 节整理；ADR-019、ADR-020 是 M0 中确定的，ADR-021 是 M1 中确定的，ADR-022 是 M2 中确定的，ADR-023 是 M4 补充修正中确定的，内容以 SPEC v0.5 为准；`SPEC.md` 是需求和架构的唯一依据，两者不一致时以 SPEC 为准。

日期取该 ADR 在 `SPEC.md` 第 14 节变更记录中首次出现的日期；之后的修订写在各 ADR 的"备注"里，并以第 14 节为准。

## 索引

| 编号 | 标题 | 状态 | 链接 |
|---|---|---|---|
| ADR-001 | App 用 SwiftUI，渲染用 Metal（metal-cpp，独立的 PointLoomMetal） | 已接受 | [ADR-001](ADR-001-swiftui-metal-cpp.md) |
| ADR-002 | 坐标链：double 世界坐标 + 每个点云一个原点 + float 局部坐标 + 相对相机渲染 | 已接受 | [ADR-002](ADR-002-coordinate-chain.md) |
| ADR-003 | 活动点云和可见点云分开 | 已接受 | [ADR-003](ADR-003-active-vs-visible-clouds.md) |
| ADR-004 | 选中立即响应，加载异步完成 | 已接受 | [ADR-004](ADR-004-async-loading-view-request-id.md) |
| ADR-005 | 格式顺序：先 PCD，M6 做 LAS，LAZ 不在计划内 | 已接受 | [ADR-005](ADR-005-format-order.md) |
| ADR-006 | v1 不做 LOD / 八叉树 | 已接受 | [ADR-006](ADR-006-no-lod-octree.md) |
| ADR-007 | 读取器自己写（C++），不引入 PCL / PDAL | 已接受 | [ADR-007](ADR-007-custom-readers.md) |
| ADR-008 | 切换文件时的相机策略 | 已接受 | [ADR-008](ADR-008-camera-switch-policy.md) |
| ADR-009 | Z-up 转台相机，相机位姿与转动中心分开存储，平移不移动转动中心 | 已接受 | [ADR-009](ADR-009-turntable-camera-separate-pivot.md) |
| ADR-010 | 加载期间旧点云变暗显示，不清空视口 | 已接受 | [ADR-010](ADR-010-dim-old-cloud-while-loading.md) |
| ADR-011 | 业务逻辑完整的核心 + 独立的平台适配层 | 已接受 | [ADR-011](ADR-011-thick-core-platform-adapters.md) |
| ADR-012 | 核心通过分配器接口和渲染快照与 GPU 后端交互 | 已接受 | [ADR-012](ADR-012-gpu-allocator-render-snapshot.md) |
| ADR-013 | 核心状态只在主线程上修改，v1 的渲染也在主线程 | 已接受 | [ADR-013](ADR-013-main-thread-state.md) |
| ADR-014 | 数据分三层：数据源、显示用点云、GPU 资源 | 已接受 | [ADR-014](ADR-014-three-layer-data-model.md) |
| ADR-015 | 文件用分块读取，不用 mmap | 已接受 | [ADR-015](ADR-015-chunked-reads-no-mmap.md) |
| ADR-016 | 多云叠加用"单云 / 多云"两种模式 | 已接受 | [ADR-016](ADR-016-single-overlay-modes.md) |
| ADR-017 | 按键只有一条派发路径 | 已接受 | [ADR-017](ADR-017-single-key-dispatch-path.md) |
| ADR-018 | 核心通过注入的时钟读取时间，自己不创建平台定时器 | 已接受 | [ADR-018](ADR-018-injected-clock.md) |
| ADR-019 | Swift 通过桥接层的 EngineHost（SWIFT_SHARED_REFERENCE）使用 Engine | 已接受 | [ADR-019](ADR-019-swift-import-engine.md) |
| ADR-020 | App 链接原生库的方式：Xcode 调用 CMake 构建静态库；只支持 Apple Silicon | 已接受 | [ADR-020](ADR-020-native-libraries-linking.md) |
| ADR-021 | 块级打乱在解码时完成，不用打乱临时区 | 已接受 | [ADR-021](ADR-021-in-decode-block-shuffle.md) |
| ADR-022 | 打开对话框由 App 直接弹出 | 已接受 | [ADR-022](ADR-022-app-shows-open-panel.md) |
| ADR-023 | 切换文件后的第一帧在调用返回前立即绘制 | 已接受 | [ADR-023](ADR-023-draw-switch-frame-at-once.md) |
| ADR-024 | 默认 Trackball 旋转模式与可选 Turntable 模式 | 已接受 | [ADR-024](ADR-024-trackball-rotation-mode.md) |

## 如何新增 ADR

1. 新的架构决策，或要偏离已有 ADR 时，先和维护者确认，再写 ADR（见 `CLAUDE.md` 工作规则）。
2. 编号取下一个未使用的三位数；文件名用 `ADR-NNN-short-english-slug.md`（英文 kebab-case），正文用中文。
3. 按下面的模板写，在本文件的索引表里加一行。
4. 在 `SPEC.md` 第 14 节追加一行变更记录；按第 6 节"以后出现新的架构决策，同样补一条"，在第 6 节补上这条 ADR 的摘要。
5. 修改已有决策时，在原 ADR 的"备注"里记下修订日期和内容；被新决策取代时不删除旧文件，把它的状态改为"已被 ADR-NNN 取代"。

状态取值：提议 / 已接受 / 已废弃 / 已被 ADR-NNN 取代。

### 模板

```markdown
# ADR-NNN 标题

- 状态：已接受
- 日期：YYYY-MM-DD
- 相关：SPEC.md 第 x 节

## 背景

要解决什么问题，有哪些约束（引用 SPEC 的相关章节）。

## 决策

具体决定了什么。写清楚"必须"的部分和可以调整的部分。

## 理由

为什么这样选；考虑过、但没有选的方案。

## 影响

带来的后果，包括代价、取舍、对测试和里程碑的要求。

## 备注

（可选）修订记录、待验证的事项。
```
