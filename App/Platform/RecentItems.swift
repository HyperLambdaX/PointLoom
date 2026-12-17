import Foundation
import Observation

/// File ▸ Open Recent (SPEC 9.2): folders and single files, stored as
/// bookmarks (never as plain paths), so they survive renames and moves. Only
/// paths the core opened successfully are added.
@MainActor
@Observable
final class RecentItems {
    struct Item: Identifiable, Equatable {
        let id = UUID()
        let bookmark: Data
        let displayName: String
        let isFolder: Bool
    }

    static let limit = 10
    nonisolated static let defaultKey = "PointLoomRecentItems"
    private static let legacyKey = "PointloomRecentItems"

    private(set) var items: [Item] = []
    @ObservationIgnored private let defaults: UserDefaults
    @ObservationIgnored private let key: String

    init(defaults: UserDefaults = .standard, key: String = RecentItems.defaultKey) {
        self.defaults = defaults
        self.key = key
        load()
    }

    /// Adds `url` at the top; an entry for the same item moves up instead of repeating.
    func add(_ url: URL, isFolder: Bool) {
        guard let bookmark = try? url.bookmarkData(options: [], includingResourceValuesForKeys: nil, relativeTo: nil)
        else { return }
        let target = url.standardizedFileURL.path
        items.removeAll { resolveQuietly($0)?.standardizedFileURL.path == target }
        items.insert(Item(bookmark: bookmark, displayName: url.lastPathComponent, isFolder: isFolder), at: 0)
        if items.count > Self.limit { items.removeLast(items.count - Self.limit) }
        save()
    }

    /// The item's current location, or nil when the bookmark no longer
    /// resolves (the caller shows an error and removes it). Stale bookmarks are renewed.
    func resolve(_ item: Item) -> URL? {
        var stale = false
        guard let url = try? URL(resolvingBookmarkData: item.bookmark, options: [.withoutUI],
                                 relativeTo: nil, bookmarkDataIsStale: &stale)
        else { return nil }
        if stale, let renewed = try? url.bookmarkData(options: [], includingResourceValuesForKeys: nil, relativeTo: nil),
           let index = items.firstIndex(of: item) {
            items[index] = Item(bookmark: renewed, displayName: url.lastPathComponent, isFolder: item.isFolder)
            save()
        }
        return url
    }

    func remove(_ item: Item) {
        items.removeAll { $0.id == item.id }
        save()
    }

    func clear() {
        items.removeAll()
        save()
    }

    private func resolveQuietly(_ item: Item) -> URL? {
        var stale = false
        return try? URL(resolvingBookmarkData: item.bookmark, options: [.withoutUI],
                        relativeTo: nil, bookmarkDataIsStale: &stale)
    }

    private func load() {
        let migrated: Bool
        let stored: [[String: Any]]
        if let current = defaults.array(forKey: key) as? [[String: Any]] {
            stored = current
            migrated = false
        } else if key == Self.defaultKey, let legacy = defaults.array(forKey: Self.legacyKey) as? [[String: Any]] {
            stored = legacy
            migrated = true
        } else {
            return
        }
        items = stored.compactMap { entry in
            guard let bookmark = entry["bookmark"] as? Data, let name = entry["name"] as? String else { return nil }
            return Item(bookmark: bookmark, displayName: name, isFolder: entry["folder"] as? Bool ?? false)
        }
        if migrated { save() }
    }

    private func save() {
        let stored: [[String: Any]] = items.map { ["bookmark": $0.bookmark, "name": $0.displayName, "folder": $0.isFolder] }
        defaults.set(stored, forKey: key)
    }
}
