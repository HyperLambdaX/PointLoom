import Foundation

/// What a dropped, chosen or recent URL opens. Decided by the file system and
/// the `.pcd` extension (any letter case), never by a type identifier alone:
/// the system may know .pcd under another identifier, or not at all.
enum OpenTarget: Equatable {
    case folder(URL)
    case file(URL)
}

enum OpenTargets {
    static func isPCD(_ url: URL) -> Bool {
        url.pathExtension.lowercased() == "pcd"
    }

    /// The Open File panel enables folders (to navigate into) and .pcd files.
    /// Asks the file system: a folder URL need not end with a slash.
    static func enabledInOpenFilePanel(_ url: URL) -> Bool {
        if isPCD(url) { return true }
        return (try? url.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true
    }

    static func target(for url: URL) -> OpenTarget? {
        var isDirectory: ObjCBool = false
        guard FileManager.default.fileExists(atPath: url.path, isDirectory: &isDirectory) else { return nil }
        if isDirectory.boolValue {
            return .folder(url)
        }
        return isPCD(url) ? .file(url) : nil
    }
}
