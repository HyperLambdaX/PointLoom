# ADR-005 格式顺序：先 PCD，M6 做 LAS，LAZ 不在计划内

- 状态：已接受
- 日期：2026-11-22
- 相关：SPEC.md 第 2 节、第 6 节、第 8.1 节、第 11 节（M6）、第 12 节

## 背景

点云文件格式很多，v1 需要确定支持哪些格式以及先后顺序。

## 决策

- MVP（M0–M5）只支持 PCD，三种 DATA 格式都要支持：`ascii`、`binary`、`binary_compressed`（第 8.1 节）。
- M6 支持 LAS 1.2–1.4 的未压缩格式（点格式 0–10）。
- LAZ 不在计划内；遇到 `.laz` 时显示 "LAZ isn't supported yet"。

## 理由

- MVP 的目标是解决两个痛点（第 1.1 节），不是覆盖更多格式；PCD 的格式要点必须全部正确处理（第 8.1 节）。
- 未压缩的 LAS 可以用自己写的读取器完成（ADR-007）；LAZ 需要解压库，届时要评估 PDAL 或 LASzip（ADR-007、第 12 节），超出第 4 节允许的依赖范围。

## 影响

- MVP 期间扫描只认 `.pcd`（扩展名不区分大小写）；M6 时扫描、搜索、侧边栏、Info.plist 的类型声明都加上 `.las`，条目显示格式标记。
- M6 的 LAS 读取：xyz = 整数 × scale + offset，按 double 计算；源坐标量化间距 = scale；能识别 GeoTIFF / WKT 坐标参考系的 VLR 并在 Inspector 里显示，不做重投影。
- LAZ（到时再评估 PDAL 或 LASzip）和 PLY 列在 v1 之后的候选中（第 12 节）。
