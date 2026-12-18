import AppKit
import PointLoomBridge

/// Opening folders and files from the menus, the open panels, Open Recent,
/// drag and drop and the Dock (ADR-022): the App gets a path, asks the core to
/// open it, and adds it to Open Recent only when the core says it opened.
@MainActor
final class WorkspaceOpener {
    let model: EngineModel
    let recents: RecentItems

    init(model: EngineModel, recents: RecentItems) {
        self.model = model
        self.recents = recents
    }

    func showOpenFolderPanel() {
        model.releaseAllInputs()
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.allowsMultipleSelection = false
        panel.prompt = "Open"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        open(url)
    }

    func showOpenFilePanel() {
        model.releaseAllInputs()
        let panel = NSOpenPanel()
        panel.canChooseDirectories = false
        panel.canChooseFiles = true
        panel.allowsMultipleSelection = false
        panel.prompt = "Open"
        // Filter by extension, not by type identifier (see OpenTargets).
        let filter = PointCloudPanelFilter()
        panel.delegate = filter
        let response = panel.runModal()
        panel.delegate = nil
        guard response == .OK, let url = panel.url else { return }
        open(url)
    }

    enum DropZone {
        case emptyHome
        case sidebar
        case viewport
    }

    func showAddFilesPanel() {
        model.releaseAllInputs()
        let panel = NSOpenPanel()
        panel.canChooseDirectories = false
        panel.canChooseFiles = true
        panel.allowsMultipleSelection = true
        panel.prompt = "Add"
        let filter = PointCloudPanelFilter()
        panel.delegate = filter
        let response = panel.runModal()
        panel.delegate = nil
        guard response == .OK, !panel.urls.isEmpty else { return }
        handleDrop(panel.urls, zone: .sidebar)
    }

    func showAddFolderPanel() {
        model.releaseAllInputs()
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.allowsMultipleSelection = false
        panel.prompt = "Add"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        handleDrop([url], zone: .sidebar)
    }

    /// Handles one or more dropped URLs according to the drop zone and whether
    /// a workspace is already open.
    @discardableResult
    func handleDrop(_ urls: [URL], zone: DropZone) -> Bool {
        let valid = urls.compactMap { url in OpenTargets.target(for: url).map { (url, $0) } }
        guard !valid.isEmpty else {
            if let first = urls.first {
                showAlert(message: "“\(first.lastPathComponent)” isn’t a folder or a point cloud file.")
            }
            return false
        }
        var anyOpened = false
        let overlay = zone == .viewport
        for (idx, (url, target)) in valid.enumerated() {
            let shouldReplace = !model.contentState.hasWorkspace && idx == 0
            let result: pointloom.OpenResult
            let isFolder: Bool
            switch target {
            case .folder(let folder):
                result = shouldReplace
                    ? model.openFolder(path: folder.path)
                    : model.addFolder(path: folder.path, overlayInViewport: overlay)
                isFolder = true
            case .file(let file):
                result = shouldReplace
                    ? model.openFile(path: file.path)
                    : model.addFile(path: file.path, overlayInViewport: overlay)
                isFolder = false
            }
            if result == .Opened {
                anyOpened = true
                if shouldReplace { recents.add(url, isFolder: isFolder) }
            } else {
                showOpenError(result, name: url.lastPathComponent)
            }
        }
        return anyOpened
    }

    /// Opens a folder as a folder and a point cloud file as a single file.
    @discardableResult
    func open(_ url: URL) -> Bool {
        guard let target = OpenTargets.target(for: url) else {
            showAlert(message: "“\(url.lastPathComponent)” isn’t a folder or a point cloud file.")
            return false
        }
        let result: pointloom.OpenResult
        let isFolder: Bool
        switch target {
        case .folder(let folder):
            result = model.openFolder(path: folder.path)
            isFolder = true
        case .file(let file):
            result = model.openFile(path: file.path)
            isFolder = false
        }
        guard result == .Opened else {
            showOpenError(result, name: url.lastPathComponent)
            return false
        }
        recents.add(url, isFolder: isFolder)
        return true
    }

    func openRecent(_ item: RecentItems.Item) {
        guard let url = recents.resolve(item) else {
            recents.remove(item)
            showAlert(message: "“\(item.displayName)” can’t be found.",
                      detail: "It was removed from the Open Recent menu.")
            return
        }
        if !open(url) { recents.remove(item) }
    }

    /// Whether a dropped URL can be opened (for the drop highlight).
    func canOpen(_ url: URL) -> Bool { OpenTargets.target(for: url) != nil }

    private func showOpenError(_ result: pointloom.OpenResult, name: String) {
        switch result {
        case .NotFound:
            showAlert(message: "“\(name)” can’t be found.")
        case .NotAFolder:
            showAlert(message: "“\(name)” isn’t a folder.")
        case .NotAFile:
            showAlert(message: "“\(name)” isn’t a point cloud file.")
        case .AccessDenied:
            showAlert(message: "PointLoom doesn’t have permission to open “\(name)”.",
                      detail: "Check Privacy & Security in System Settings.")
        default:
            showAlert(message: "“\(name)” couldn’t be opened.")
        }
    }

    private func showAlert(message: String, detail: String = "") {
        model.releaseAllInputs()
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = message
        alert.informativeText = detail
        alert.runModal()
    }
}

/// Lets the Open File panel enable folders (to navigate) and .pcd files in any letter case.
final class PointCloudPanelFilter: NSObject, NSOpenSavePanelDelegate {
    func panel(_ sender: Any, shouldEnable url: URL) -> Bool {
        OpenTargets.enabledInOpenFilePanel(url)
    }
}
