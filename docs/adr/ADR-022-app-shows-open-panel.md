# ADR-022 打开对话框由 App 直接弹出

- 状态：已接受
- 日期：2026-11-28
- 相关：SPEC.md 第 3.2 节、第 7.2 节、第 9.2 节；ADR-011、ADR-017

## 背景

SPEC 7.2 给了两种方式：核心发出 `ShowOpenPanel` 事件、由 App 弹出 `NSOpenPanel`；或者 App 在菜单里直接弹出对话框，再调用 `openFolder` / `openFile`。要求选定一种并记录。

## 决策

- **App 直接弹出 `NSOpenPanel`**：File ▸ Open Folder…（⌘O）和 Open File…（⇧⌘O）由 App 的菜单处理，拿到路径后调用 `Engine::openFolder` / `Engine::openFile`。Open Recent、拖到窗口或 Dock 图标、Finder 的"打开方式"也一样：App 拿到路径，交给核心打开。
- `openFolder` / `openFile` 返回 `OpenResult`（Opened / NotFound / NotAFolder / NotAFile / AccessDenied / Failed）。**只有核心确认打开成功（Opened）后，App 才把它加入 Open Recent**；失败时 App 根据结果显示错误。
- 核心的 `Action` 里去掉 `OpenFolder`、`OpenFile`，`EventKind` 里去掉 `ShowOpenPanel`。**Browse Enclosing Folder 和 Reload Folder 继续是核心的 Action**：它们不需要对话框，核心知道当前文件和文件夹。
- 打开对话框的过滤和拖放的判断都按扩展名（`.pcd`，不区分大小写），不只认类型标识：系统可能用别的标识认 .pcd，或者根本没有类型声明。

## 理由

- 对话框、拖放、最近打开都是平台服务，按 3.2 放在适配层；核心只接收路径。
- 少一次"核心发事件 → App 弹框 → 再调核心"的往返，菜单命令的路径和其他打开方式完全一致。
- 核心返回结构化的结果，"打开成功才加入最近打开"可以在 App 里简单地实现，核心不需要知道最近打开列表的存在。

## 影响

- 弹出模态对话框前，App 调用 `releaseAllInputs()`；对话框打开期间 KeyboardRouter 把焦点报为 `Modal`。
- 以后如果要开 App Sandbox，只需把 bookmark 改成 security-scoped（SPEC 9.2），核心不受影响。
