import CoreServices
import Foundation

/// Watches the open workspace's folder with FSEvents (SPEC 8.3, M7) and tells
/// the core, which waits for 0.3 s without another change and then refreshes
/// by the ⌘R rules. Nothing here takes the focus or moves the camera. Events
/// arrive on the main queue; only point clouds, folders and dropped-event
/// notices count, so log files written next to the clouds do not refresh.
@MainActor
final class FolderWatcher {
    private weak var model: EngineModel?
    nonisolated(unsafe) private var stream: FSEventStreamRef?
    private(set) var watchedPaths: [String] = []
    var watchedPath: String? { watchedPaths.first }

    /// Extensions the folder scan lists (the open dialog's filter, ADR-022).
    nonisolated static let cloudExtensions: Set<String> = ["pcd", "las", "laz"]

    init(model: EngineModel) {
        self.model = model
        model.onWatchTargetsChange = { [weak self] paths in self?.watch(paths) }
        watch(model.watchTargets)
    }

    /// Starts watching a single `path`, or stops with nil.
    func watch(_ path: String?) {
        watch(path.map { [$0] } ?? [])
    }

    /// Starts watching `paths`, or stops when empty.
    func watch(_ paths: [String]) {
        guard paths != watchedPaths else { return }
        stop()
        watchedPaths = paths
        guard !paths.isEmpty else { return }
        var context = FSEventStreamContext(version: 0, info: Unmanaged.passUnretained(self).toOpaque(),
                                           retain: nil, release: nil, copyDescription: nil)
        let callback: FSEventStreamCallback = { _, info, count, paths, flags, _ in
            guard let info else { return }
            let watcher = Unmanaged<FolderWatcher>.fromOpaque(info).takeUnretainedValue()
            let names = Unmanaged<CFArray>.fromOpaque(paths).takeUnretainedValue() as? [String] ?? []
            let relevant = (0..<count).contains { i in
                FolderWatcher.isRelevant(path: i < names.count ? names[i] : "", flags: flags[i])
            }
            guard relevant else { return }
            MainActor.assumeIsolated { watcher.model?.notifyFolderChanged() }
        }
        let options = FSEventStreamCreateFlags(kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagUseCFTypes
                                               | kFSEventStreamCreateFlagWatchRoot)
        guard let created = FSEventStreamCreate(nil, callback, &context, paths as CFArray,
                                                FSEventStreamEventId(kFSEventStreamEventIdSinceNow), 0.2, options)
        else { return }
        FSEventStreamSetDispatchQueue(created, DispatchQueue.main)
        FSEventStreamStart(created)
        stream = created
    }

    deinit {
        if let stream {
            FSEventStreamStop(stream)
            FSEventStreamInvalidate(stream)
            FSEventStreamRelease(stream)
        }
    }

    func stop() {
        guard let stream else { return }
        FSEventStreamStop(stream)
        FSEventStreamInvalidate(stream)
        FSEventStreamRelease(stream)
        self.stream = nil
    }

    /// Point clouds and folders count; so do the notices that events were
    /// dropped or the watched folder itself moved, since anything may have changed.
    nonisolated static func isRelevant(path: String, flags: FSEventStreamEventFlags) -> Bool {
        let rescan = FSEventStreamEventFlags(kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagUserDropped
                                             | kFSEventStreamEventFlagKernelDropped | kFSEventStreamEventFlagRootChanged)
        if flags & rescan != 0 { return true }
        if flags & FSEventStreamEventFlags(kFSEventStreamEventFlagItemIsDir) != 0 { return true }
        return cloudExtensions.contains((path as NSString).pathExtension.lowercased())
    }
}
