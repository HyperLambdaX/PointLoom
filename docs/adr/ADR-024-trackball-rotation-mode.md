# ADR-024：默认 Trackball 旋转模式与可选 Turntable 模式

- 日期：2026-12-18
- 状态：已采纳
- 相关：ADR-009（转台相机与独立转动中心）、`SPEC.md` 8.5 / 8.7 / 9.4

## 背景

PointLoom 原先仅提供 Z-up Turntable（转台）相机（`yaw` / `pitch`，无滚转）。在近俯视视角（如 `pitch ≈ -80°`）下，从屏幕上半区向右拖动时地面点向左移动，与 CloudCompare 等三维点云软件的虚拟轨迹球（Virtual Trackball）手感相反，提高了长期 CloudCompare 用户的迁移成本。

## 决策

1. **引入 `RotationMode`（`Trackball` / `Turntable`），默认设为 `Trackball`**，并在 `Settings ▸ Camera` 提供切换与 `Rotation Sensitivity`（`0.25× – 3.00×`，默认 `1.00×`），持久化保存，`Restore Defaults` 恢复为 `Trackball` / `1.00×`。
2. **独立四元数虚拟轨迹球数学**：`CameraState` 增加可选四元数姿态 `orientation`（`freeOrientation` 标记）。`rotateTrackball()` 基于标准的 Shoemake / Holroyd 半球–双曲面投影独立实现（不参考或复制任何 GPL 代码），在相机空间计算 `v1 -> v2` 的逆旋转并施加到相机姿态与 `eyeWorld - pivotWorld` 上，保持独立转动中心（ADR-009）在屏幕上的像素位置不变，并允许自由滚转与俯仰。
3. **保留 Z-up 约定与快捷操作**：
   - `←` / `→` 方向键在任何 `RotationMode` 下都始终绕世界 Z 轴旋转（`rotateWorldZ`）。
   - 切换 `Trackball` ↔ `Turntable` 时保持当前视点、缩放距离与 Pivot（仅在切回 `Turntable` 时放平滚转）。
   - 视图重置（`Reset View`）归零滚转。
   - 独立 Pivot、反向 Z 投影、双精度世界坐标链保持不变。
