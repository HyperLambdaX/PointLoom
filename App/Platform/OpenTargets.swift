import Foundation

/// What a dropped, chosen or recent URL opens. Decided by the file system and
/// the extension (any letter case), never by a type identifier alone: the
/// system may know .pcd / .las under another identifier, or not at all.
enum OpenTarget: Equatable {
    case folder(URL)
    case file(URL)
}

enum OpenTargets {
    /// Files Pointloom displays: .pcd and .las (the Open File panel, the Dock).
    static func isDisplayable(_ url: URL) -> Bool {
        ["pcd", "las"].contains(url.pathExtension.lowercased())
    }

    /// Files a drop or a recent item opens: also .laz, which then says
    /// "LAZ isn't supported yet" instead of nothing happening (SPEC 9.2).
    static func isPointCloud(_ url: URL) -> Bool {
        isDisplayable(url) || url.pathExtension.lowercased() == "laz"
    }

    /// The Open File panel enables folders (to navigate into), .pcd and .las files.
    /// Asks the file system: a folder URL need not end with a slash.
    static func enabledInOpenFilePanel(_ url: URL) -> Bool {
        if isDisplayable(url) { return true }
        return (try? url.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true
    }

    static func target(for url: URL) -> OpenTarget? {
        var isDirectory: ObjCBool = false
        guard FileManager.default.fileExists(atPath: url.path, isDirectory: &isDirectory) else { return nil }
        if isDirectory.boolValue {
            return .folder(url)
        }
        return isPointCloud(url) ? .file(url) : nil
    }
}
