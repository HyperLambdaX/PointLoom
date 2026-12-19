import AppKit
import CxxStdlib
import Dispatch
import Foundation
import Metal
import Observation
import PointLoomBridge
import QuartzCore

/// Implemented by the viewport so the model can ask for redraws.
@MainActor
protocol ViewportRedrawing: AnyObject {
    func setNeedsRedraw()
    func setContinuousRedraw(_ continuous: Bool)
    /// Draws a pending redraw now instead of at the next screen refresh, when
    /// the view can (ADR-023). Returns whether it drew.
    @discardableResult
    func drawPendingFrameNow() -> Bool
}

/// One row of the file list, converted from the core's FileRow once per
/// rowsRevision so SwiftUI works with plain Swift values.
struct FileItem: Identifiable, Equatable {
    let id: UInt64
    var groupId: UInt32 = 1
    var groupName: String = ""
    var fullPath = ""
    let name: String
    let subfolder: String
    let pointCount: UInt64
    let fileBytes: UInt64
    let matches: [Range<Int>]  // UTF-8 byte ranges of the search matches in `name`
    /// What the row shows: Loading (spinner), Failed (warning) or Unloaded
    /// (nothing). Ready reads as Unloaded: the list does not show it, and a
    /// prefetch that completes must not make SwiftUI diff the list.
    let state: pointloom.RowState
    let error: pointloom.FileError
    let precisionWarning: Bool
    /// Overlay mode: the display toggle is on (always false in single mode).
    var visible = false
    /// The cloud's By Cloud colour as 0xRRGGBB; the display toggle is drawn in it.
    var color: UInt32 = 0
    /// Overlay mode: visible but not matching the search, listed in the
    /// "Visible" group at the top (pinned rows come first).
    var pinned = false
    /// LAS / LAZ rows show "LAS 1.4" (SPEC 9.4); the version is 0 before the header is read.
    var format: pointloom.FileFormat = .Unknown
    var versionMajor: UInt8 = 0
    var versionMinor: UInt8 = 0
    /// The offending value of a failure, e.g. "1.1" for an unsupported LAS version.
    var errorDetail = ""
}

/// What the file list's header shows (SidebarView).
struct ListState: Equatable {
    var hasWorkspace = false
    var totalFiles: UInt32 = 0
    var matchingFiles: UInt32 = 0
    var scanning = false
    var overlay = false  // rows show display toggles
    var filteredSelection: String?
}

/// What the menus enable, check and title (AppCommands).
struct MenuState: Equatable {
    var hasData = false
    var hasFiles = false        // navigable rows, including pinned visible clouds
    var rowCount = 0
    var hasWorkspace = false
    var canBrowseEnclosingFolder = false
    var pickingPivot = false
    var canResetPivot = false
    var loading = false
    var colorMode: UInt8 = 0    // pointloom.ColorMode raw value
    var hasIntensity = false
    var hasColors = false
    var hasLabels = false
    var labelPalette: UInt8 = pointloom.LabelPalette.Automatic.rawValue
    var switchPolicy: UInt8 = pointloom.SwitchPolicy.AlwaysFrame.rawValue
    var eyeDomeLighting = false
    var hudVisible = true
    var inspectorVisible = false
    var perfVisible = false
    var overlay = false
}

/// What the viewport toolbar and Display inspector show.
struct ToolbarState: Equatable {
    var colorMode = ColorModeControl.State()
    var pointSize = 2
    var switchPolicy: UInt8 = pointloom.SwitchPolicy.AlwaysFrame.rawValue
    var eyeDomeLighting = false
    var overlay = false
}

/// What the window's layout depends on (ContentView); the overlays read the
/// snapshot themselves.
struct ContentState: Equatable {
    var hasWorkspace = false
    var hasData = false
    var scanning = false
    var failedWithNothingShown = false
    var showProgress = false
    var perfVisible = false
    var inspectorVisible = false
    var pickingPivot = false
    var title = ""
}

/// Receives engine events on any thread and forwards them to the model on the
/// main thread. It is the callback context handed to the C++ engine; the model
/// clears the callback before releasing it, so the engine never sees a dangling
/// context (SPEC 7.1 lifecycle).
final class EngineEventRelay: @unchecked Sendable {
    weak var model: EngineModel?
}

/// The Settings window's values (SPEC 9.4, M7), as the core holds them
/// (clamped); a Swift copy of `pointloom.ViewerSettings`.
struct SettingsState: Equatable {
    var memoryBudgetBytes: UInt64 = 0
    var pointBudget: UInt64 = 3_000_000
    var rotationStepDegrees = 5.0
    var smartThreshold = 3.0
    var pivotMarkerAlways = false
    var autoPickOffscreen = true
    var rotationMode: UInt8 = pointloom.RotationMode.Trackball.rawValue
    var rotationSensitivity = 1.0

    init() {}

    init(_ s: pointloom.ViewerSettings) {
        memoryBudgetBytes = s.memoryBudgetBytes
        pointBudget = s.pointBudget
        rotationStepDegrees = s.rotationStepDegrees
        smartThreshold = s.smartThreshold
        pivotMarkerAlways = s.pivotMarkerAlways
        autoPickOffscreen = s.autoPickOffscreen
        rotationMode = s.rotationMode.rawValue
        rotationSensitivity = s.rotationSensitivity
    }

    var viewer: pointloom.ViewerSettings {
        var s = pointloom.ViewerSettings()
        s.memoryBudgetBytes = memoryBudgetBytes
        s.pointBudget = pointBudget
        s.rotationStepDegrees = rotationStepDegrees
        s.smartThreshold = smartThreshold
        s.pivotMarkerAlways = pivotMarkerAlways
        s.autoPickOffscreen = autoPickOffscreen
        s.rotationMode = pointloom.RotationMode(rawValue: rotationMode) ?? .Trackball
        s.rotationSensitivity = rotationSensitivity
        return s
    }
}

/// User choice for the viewport background; Auto follows the interface appearance.
enum CanvasBackground: String, CaseIterable {
    case auto = "Auto"
    case dark = "Dark"
    case light = "Light"
}

/// Owns the C++ engine for the App: forwards calls, publishes UI snapshots
/// (only when their revision changes) and schedules the engine's deadlines
/// with a one-shot timer (ADR-018). Holds no business logic.
@MainActor
@Observable
final class EngineModel {
    /// Latest structured state from the core. Views format it into text.
    private(set) var snapshot = pointloom.UiSnapshot()
    /// The navigation list; fetched only when the snapshot's rowsRevision
    /// changes and assigned only when it differs, so a file switch leaves the
    /// list alone (SwiftUI diffs a List whenever its data is assigned).
    private(set) var rows: [FileItem] = []
    /// The selected file (0: none), apart from the rows: a switch changes only this.
    private(set) var selectedFile: UInt64 = 0
    private(set) var searchText = ""
    // Narrow states, each assigned only when it changes, so a view is updated
    // only when what it shows changes (the snapshot changes on every switch).
    private(set) var listState = ListState()
    private(set) var menuState = MenuState()
    private(set) var toolbarState = ToolbarState()
    private(set) var contentState = ContentState()
    /// The inspector's column stays reserved until it has slid out. Kept here,
    /// where every visibility change arrives in order: a SwiftUI task keyed on
    /// the visibility can start late or run after its successor, which left
    /// the column reserved when the inspector was toggled twice within a frame.
    private(set) var inspectorReserved = false
    @ObservationIgnored private var inspectorRelease: Task<Void, Never>?
    private(set) var hasMetal = false
    private(set) var engineAvailable = false
    var canvasBackground: CanvasBackground = .auto {
        didSet { preferences?.set(canvasBackground.rawValue, forKey: PreferenceKey.canvasBackground) }
    }
    /// Where the display choices are kept between launches (SPEC 9.4, M7);
    /// set by `restorePreferences(from:)`. Tests leave it nil.
    @ObservationIgnored private var preferences: UserDefaults?
    /// The Settings window's values in effect, and this Mac's defaults.
    private(set) var settings = SettingsState()
    private(set) var defaultSettings = SettingsState()
    /// Refresh the open folder when files change (Settings, on by default).
    var folderWatching = true {
        didSet {
            preferences?.set(folderWatching, forKey: PreferenceKey.folderWatching)
            watchTargetChanged()
        }
    }
    /// The folder of the open workspace (`UiSnapshot::workspaceFolder`).
    private(set) var workspaceFolder: String?
    /// All folder roots currently in the workspace.
    private(set) var watchedFolders: [String] = []
    /// The folder the FolderWatcher should watch: nil when watching is off.
    var watchTarget: String? { folderWatching ? workspaceFolder : nil }
    /// All folders the FolderWatcher should watch: empty when watching is off.
    var watchTargets: [String] { folderWatching ? watchedFolders : [] }
    @ObservationIgnored var onWatchTargetChange: ((String?) -> Void)?
    @ObservationIgnored var onWatchTargetsChange: (([String]) -> Void)?

    /// The engine, as seen from Swift (a reference-counted bridge object that
    /// forwards the Facade; ADR-019).
    @ObservationIgnored private var engine: pointloom.mac.EngineHost?
    @ObservationIgnored private var relay: Unmanaged<EngineEventRelay>?
    @ObservationIgnored private var deadlineTimer: DispatchSourceTimer?
    @ObservationIgnored private var observers: [NSObjectProtocol] = []
    /// The file on screen (HudInfo::displayed); a change is a file switch.
    @ObservationIgnored private var displayedFile: UInt64 = 0
    @ObservationIgnored weak var viewport: ViewportRedrawing?

    /// True while a deadline timer is armed (for tests).
    var hasScheduledDeadline: Bool { deadlineTimer != nil }

    /// The camera of the next frame as plain numbers (for tests: a view that
    /// must not move compares equal before and after). Empty without an engine.
    func cameraDigest() -> [Float] {
        guard let engine else { return [] }
        return Array(engine.debugCameraDigest())
    }

    init(physicalMemory: UInt64 = ProcessInfo.processInfo.physicalMemory) {
        guard let engine = pointloom.mac.EngineHost.create(physicalMemory) else { return }
        self.engine = engine
        engineAvailable = true
        hasMetal = engine.hasMetal()
        settings = SettingsState(engine.settings())
        defaultSettings = SettingsState(engine.defaultSettings())

        let relay = EngineEventRelay()
        relay.model = self
        let retained = Unmanaged.passRetained(relay)
        self.relay = retained
        engine.setEventCallback(EngineModel.eventCallback, retained.toOpaque())
        refreshSnapshot()
    }

    /// Stops callbacks, cancels timers and destroys the engine. Idempotent.
    func shutdown() {
        deadlineTimer?.cancel()
        deadlineTimer = nil
        observers.forEach { NotificationCenter.default.removeObserver($0) }
        observers.removeAll()
        // Order matters: once setEventCallback(nil) returns the engine will not
        // touch the relay again, so it can be released.
        engine?.setEventCallback(nil, nil)
        relay?.release()
        relay = nil
        engine = nil  // last reference: EngineHost tears everything down (SPEC 7.1)
        engineAvailable = false
    }

    // MARK: - Workspace

    func openFolder(path: String) -> pointloom.OpenResult {
        guard let engine else { return .Failed }
        let result = path.withCString { engine.openFolder($0) }
        afterEngineCall()
        return result
    }

    func openFile(path: String) -> pointloom.OpenResult {
        guard let engine else { return .Failed }
        let result = path.withCString { engine.openFile($0) }
        afterEngineCall()
        return result
    }

    func addFile(path: String, overlayInViewport: Bool) -> pointloom.OpenResult {
        guard let engine else { return .Failed }
        let result = path.withCString { engine.addFile($0, overlayInViewport) }
        afterEngineCall()
        return result
    }

    func addFolder(path: String, overlayInViewport: Bool) -> pointloom.OpenResult {
        guard let engine else { return .Failed }
        let result = path.withCString { engine.addFolder($0, overlayInViewport) }
        afterEngineCall()
        return result
    }

    func removeFile(_ id: UInt64) {
        engine?.removeFile(id)
        afterEngineCall()
    }

    func clearWorkspace() {
        engine?.clearWorkspace()
        afterEngineCall()
    }

    func setQuery(_ text: String) {
        guard let engine else { return }
        searchText = text
        text.withCString { engine.setQuery($0) }
        afterEngineCall()
    }

    func selectFile(_ id: UInt64, fitActive: Bool) {
        engine?.selectFile(id, fitActive)
        afterEngineCall()
    }

    /// Overlay mode's display toggle of a row (SPEC 8.8). Returns whether the
    /// cloud is visible afterwards: a refused toggle leaves it as it was.
    @discardableResult
    func setVisible(_ id: UInt64, _ visible: Bool) -> Bool {
        engine?.setVisible(id, visible)
        afterEngineCall()
        return rows.first { $0.id == id }?.visible ?? false
    }

    /// Single or Overlay (the toolbar's control); O toggles through the core.
    func setOverlayMode(_ overlay: Bool) {
        if (snapshot.mode == .Overlay) != overlay { perform(.ToggleOverlayMode) }
    }

    // MARK: - Commands

    func perform(_ action: pointloom.Action) {
        engine?.perform(action)
        afterEngineCall()
    }

    func setPointSize(_ pointSizePt: Float) {
        engine?.setPointSize(pointSizePt)
        afterEngineCall()
    }

    func setSwitchPolicy(_ policy: pointloom.SwitchPolicy) {
        engine?.setSwitchPolicy(policy)
        afterEngineCall()
    }

    func setEyeDomeLighting(_ enabled: Bool) {
        engine?.setEyeDomeLighting(enabled)
        afterEngineCall()
    }

    // MARK: - Settings window

    /// Changes Settings window values; the core clamps them, and what it keeps is saved.
    func updateSettings(_ change: (inout SettingsState) -> Void) {
        var next = settings
        change(&next)
        applySettings(next)
        if let preferences {
            preferences.set(settings.memoryBudgetBytes == defaultSettings.memoryBudgetBytes ? 0 : settings.memoryBudgetBytes,
                            forKey: PreferenceKey.memoryBudget)
            preferences.set(settings.pointBudget, forKey: PreferenceKey.pointBudget)
            preferences.set(settings.rotationStepDegrees, forKey: PreferenceKey.rotationStep)
            preferences.set(settings.smartThreshold, forKey: PreferenceKey.smartThreshold)
            preferences.set(settings.pivotMarkerAlways, forKey: PreferenceKey.pivotMarkerAlways)
            preferences.set(settings.autoPickOffscreen, forKey: PreferenceKey.autoPickOffscreen)
            preferences.set(Int(settings.rotationMode), forKey: PreferenceKey.rotationMode)
            preferences.set(settings.rotationSensitivity, forKey: PreferenceKey.rotationSensitivity)
        }
    }

    /// Settings window ▸ Restore Defaults: its values, Camera on Switch and folder watching.
    func restoreDefaultSettings() {
        applySettings(defaultSettings)
        for key in PreferenceKey.settings { preferences?.removeObject(forKey: key) }
        setSwitchPolicy(.AlwaysFrame)
        folderWatching = true
    }

    /// Tells the core about a change in the watched folder (FolderWatcher).
    func notifyFolderChanged() {
        engine?.notifyFolderChanged()
        afterEngineCall()
    }

    private func applySettings(_ next: SettingsState) {
        engine?.setSettings(next.viewer)
        if let engine { settings = SettingsState(engine.settings()) }
        afterEngineCall()
    }

    private func watchTargetChanged() {
        onWatchTargetChange?(watchTarget)
        onWatchTargetsChange?(watchTargets)
    }

    // MARK: - Preferences

    enum PreferenceKey {
        static let canvasBackground = "PointLoomCanvasBackground"
        static let pointSize = "PointLoomPointSize"
        static let eyeDomeLighting = "PointLoomEyeDomeLighting"
        static let switchPolicy = "PointLoomSwitchPolicy"
        static let folderWatching = "PointLoomFolderWatching"
        static let memoryBudget = "PointLoomMemoryBudget"  // bytes; 0 or absent: the default
        static let pointBudget = "PointLoomPointBudget"
        static let rotationStep = "PointLoomRotationStep"
        static let smartThreshold = "PointLoomSmartThreshold"
        static let pivotMarkerAlways = "PointLoomPivotMarkerAlways"
        static let autoPickOffscreen = "PointLoomAutoPickOffscreen"
        static let rotationMode = "PointLoomRotationMode"
        static let rotationSensitivity = "PointLoomRotationSensitivity"
        /// What Settings ▸ Restore Defaults clears.
        static let settings = [memoryBudget, pointBudget, rotationStep, smartThreshold, pivotMarkerAlways,
                               autoPickOffscreen, rotationMode, rotationSensitivity, switchPolicy, folderWatching]
    }

    /// Applies the saved choices and keeps saving them from now on: Canvas
    /// Background, Point Size (also changed with + / −), Eye-Dome Lighting,
    /// Camera on Switch, folder watching and the Settings window's values.
    func restorePreferences(from defaults: UserDefaults) {
        var restored = settings
        if defaults.object(forKey: PreferenceKey.memoryBudget) != nil {
            restored.memoryBudgetBytes = UInt64(max(0, defaults.integer(forKey: PreferenceKey.memoryBudget)))
        }
        if defaults.object(forKey: PreferenceKey.pointBudget) != nil {
            restored.pointBudget = UInt64(max(0, defaults.integer(forKey: PreferenceKey.pointBudget)))
        }
        if defaults.object(forKey: PreferenceKey.rotationStep) != nil {
            restored.rotationStepDegrees = defaults.double(forKey: PreferenceKey.rotationStep)
        }
        if defaults.object(forKey: PreferenceKey.smartThreshold) != nil {
            restored.smartThreshold = defaults.double(forKey: PreferenceKey.smartThreshold)
        }
        if defaults.object(forKey: PreferenceKey.pivotMarkerAlways) != nil {
            restored.pivotMarkerAlways = defaults.bool(forKey: PreferenceKey.pivotMarkerAlways)
        }
        if defaults.object(forKey: PreferenceKey.autoPickOffscreen) != nil {
            restored.autoPickOffscreen = defaults.bool(forKey: PreferenceKey.autoPickOffscreen)
        }
        if defaults.object(forKey: PreferenceKey.rotationMode) != nil {
            restored.rotationMode = UInt8(clamping: defaults.integer(forKey: PreferenceKey.rotationMode))
        }
        if defaults.object(forKey: PreferenceKey.rotationSensitivity) != nil {
            restored.rotationSensitivity = defaults.double(forKey: PreferenceKey.rotationSensitivity)
        }
        applySettings(restored)
        if defaults.object(forKey: PreferenceKey.switchPolicy) != nil,
           let policy = pointloom.SwitchPolicy(rawValue: UInt8(clamping: defaults.integer(forKey: PreferenceKey.switchPolicy))) {
            engine?.setSwitchPolicy(policy)
        }
        if defaults.object(forKey: PreferenceKey.folderWatching) != nil {
            folderWatching = defaults.bool(forKey: PreferenceKey.folderWatching)
        }
        if let raw = defaults.string(forKey: PreferenceKey.canvasBackground),
           let background = CanvasBackground(rawValue: raw) {
            canvasBackground = background
        }
        if defaults.object(forKey: PreferenceKey.pointSize) != nil {
            engine?.setPointSize(Float(defaults.integer(forKey: PreferenceKey.pointSize)))
        }
        engine?.setEyeDomeLighting(defaults.bool(forKey: PreferenceKey.eyeDomeLighting))
        preferences = defaults
        afterEngineCall()
    }

    private func savePreferences(_ toolbar: ToolbarState) {
        guard let preferences else { return }
        // Nothing stored means the default, so a default is not written (a
        // later default can still change). integer / bool also read launch
        // arguments (strings such as "YES"): those are not written back either.
        func store(_ value: Int, _ key: String, default fallback: Int) {
            let stored = preferences.object(forKey: key) == nil ? fallback : preferences.integer(forKey: key)
            if stored != value { preferences.set(value, forKey: key) }
        }
        store(toolbar.pointSize, PreferenceKey.pointSize, default: 2)
        store(toolbar.eyeDomeLighting ? 1 : 0, PreferenceKey.eyeDomeLighting, default: 0)
        store(Int(toolbar.switchPolicy), PreferenceKey.switchPolicy, default: Int(pointloom.SwitchPolicy.AlwaysFrame.rawValue))
    }

    func setLabelPalette(_ palette: pointloom.LabelPalette) {
        engine?.setLabelPalette(palette)
        afterEngineCall()
    }

    func loadSyntheticCloud(points: UInt32) {
        engine?.debugLoadSyntheticCloud(points)
        afterEngineCall()
    }

    /// Debug: turns the cache and prefetching off (to measure loads that miss
    /// the cache) or back on.
    func setCacheEnabled(_ enabled: Bool) {
        engine?.debugSetCacheEnabled(enabled)
        afterEngineCall()
    }

    /// The core's state of one row, Ready included (measurements wait for a
    /// prefetch with it; the list itself does not show Ready).
    func coreRowState(_ id: UInt64) -> pointloom.RowState {
        guard let engine else { return .Unloaded }
        return engine.fileRows().first { $0.id == id }?.state ?? .Unloaded
    }

    /// Frame rate of the last second of continuous drawing, measured by the
    /// bridge when frames complete (the performance panel polls it).
    func frameStats() -> pointloom.mac.FrameStats {
        engine?.frameStats() ?? pointloom.mac.FrameStats()
    }

    /// What the GPU is doing right now, read from the engine rather than the
    /// last published snapshot (frames are drawn without an engine call):
    /// the points of the last frame drawn, the frames not completed yet, and
    /// whether a decode is running (the fixed-interval measurement).
    func gpuProbe() -> (lastFramePoints: UInt64, loadedPoints: UInt64, framesInFlight: Int, decoding: Bool) {
        guard let engine else { return (0, 0, 0, false) }
        let perf = engine.snapshot().perf
        return (perf.lastFramePoints, perf.visibleLoadedPoints, Int(engine.framesInFlight()),
                perf.memoryReservedBytes > 0)
    }

    // MARK: - Viewport and input

    func resolvedCanvasTheme(systemIsDark: Bool) -> pointloom.CanvasTheme {
        switch canvasBackground {
        case .auto: systemIsDark ? .Dark : .Light
        case .dark: .Dark
        case .light: .Light
        }
    }

    func syncCanvasTheme(systemIsDark: Bool, drawNow: Bool = false) {
        engine?.setCanvasTheme(resolvedCanvasTheme(systemIsDark: systemIsDark))
        afterEngineCall()
        if drawNow { viewport?.drawPendingFrameNow() }
    }

    func setViewport(widthPx: UInt32, heightPx: UInt32, backingScale: Float) {
        engine?.setViewport(widthPx, heightPx, backingScale)
        afterEngineCall()
    }

    /// Returns true when the core handled the key (the App swallows it).
    func handleKey(_ event: pointloom.KeyEvent, focus: pointloom.Focus) -> Bool {
        guard let engine else { return false }
        let handled = engine.handleKey(event, focus)
        afterEngineCall()
        return handled
    }

    func handlePointer(_ event: pointloom.PointerEvent) {
        engine?.handlePointer(event)
        afterEngineCall()
    }

    func releaseAllInputs() {
        engine?.releaseAllInputs()
        afterEngineCall()
    }

    func onMemoryPressure(level: Int32) {
        engine?.onMemoryPressure(level)
        afterEngineCall()
    }

    // MARK: - Rendering

    var metalDevice: MTLDevice? {
        guard let engine else { return nil }
        return pointloom.mac.MetalViewRenderer.device(engine)
    }

    @discardableResult
    func draw(drawable: CAMetalDrawable?, pass: MTLRenderPassDescriptor?, originPx: CGPoint) -> Bool {
        guard let engine else { return false }
        let drawn = pointloom.mac.MetalViewRenderer.draw(engine, drawable, pass, UInt32(originPx.x), UInt32(originPx.y))
        // Building the snapshot advances clock-driven animations, which may
        // have just finished (centring) or need the next deadline.
        scheduleDeadline()
        // The performance panel shows what the frame drew (points within the budget).
        if snapshot.perfVisible { refreshSnapshot() }
        viewport?.setContinuousRedraw(engine.wantsContinuousRedraw())
        return drawn
    }

    // MARK: - Events

    /// Invoked by the core on any thread; must not call back into the engine.
    private static let eventCallback: pointloom.EventCallback = { context, kind in
        guard let context else { return }
        let relay = Unmanaged<EngineEventRelay>.fromOpaque(context).takeUnretainedValue()
        // A redraw request raised by a call on the main thread is marked at
        // once, so a file switch's first frame can be drawn when the call
        // returns (ADR-023). Only the flag is set here: the engine is still
        // inside that call.
        if kind == .NeedsRedraw && Thread.isMainThread {
            MainActor.assumeIsolated { relay.model?.viewport?.setNeedsRedraw() }
            return
        }
        let rawKind = kind.rawValue
        DispatchQueue.main.async {
            MainActor.assumeIsolated {
                guard let kind = pointloom.EventKind(rawValue: rawKind) else { return }
                relay.model?.handleEngineEvent(kind)
            }
        }
    }

    private func handleEngineEvent(_ kind: pointloom.EventKind) {
        switch kind {
        case .PendingWork:
            processEvents()
        case .NeedsRedraw:
            viewport?.setNeedsRedraw()
        default:
            break
        }
    }

    func processEvents() {
        engine?.processPendingEvents()
        afterEngineCall()
    }

    private func afterEngineCall() {
        let displayedBefore = displayedFile
        refreshSnapshot()
        scheduleDeadline()
        guard let engine else { return }
        viewport?.setContinuousRedraw(engine.wantsContinuousRedraw())
        // A file switch draws its first frame now, ahead of SwiftUI's update
        // of the window, unless two or more frames are on the GPU (with one,
        // one of the layer's three drawables is free, so acquiring it does
        // not block); other redraws wait for the display link (ADR-023).
        if displayedFile != 0 && displayedFile != displayedBefore && engine.framesInFlight() <= 1 {
            viewport?.drawPendingFrameNow()
        }
    }

    private func refreshSnapshot() {
        guard let engine else { return }
        let latest = engine.snapshot()
        let rowsChanged = latest.rowsRevision != snapshot.rowsRevision
        if latest.revision != snapshot.revision || rowsChanged {
            if latest.workspaceEpoch != snapshot.workspaceEpoch { searchText = "" }
            snapshot = latest
            updateNarrowStates()
        }
        if rowsChanged {
            let fresh = engine.fileRows().map { row in
                FileItem(
                    id: row.id,
                    groupId: row.groupId,
                    groupName: String(row.groupName),
                    fullPath: String(row.fullPath),
                    name: String(row.name),
                    subfolder: String(row.subfolder),
                    pointCount: row.pointCount,
                    fileBytes: row.fileBytes,
                    matches: row.matches.map { Int($0.begin)..<Int($0.end) },
                    state: row.state == .Ready ? .Unloaded : row.state,
                    error: row.error,
                    precisionWarning: row.precisionWarning,
                    visible: row.visible,
                    color: UInt32(row.color.r) << 16 | UInt32(row.color.g) << 8 | UInt32(row.color.b),
                    pinned: row.pinned,
                    format: row.format,
                    versionMajor: row.versionMajor,
                    versionMinor: row.versionMinor,
                    errorDetail: String(row.errorDetail))
            }
            if fresh != rows {
                rows = fresh
                if menuState.rowCount != rows.count { menuState.rowCount = rows.count }
            }
        }
    }

    /// Derives the narrow states from the snapshot, assigning each only when
    /// it changed (Observation notifies on every assignment).
    private func updateNarrowStates() {
        let s = snapshot
        displayedFile = s.hud.displayed
        if selectedFile != s.hud.selected { selectedFile = s.hud.selected }
        let overlay = s.mode == .Overlay
        var list = ListState(hasWorkspace: s.workspaceKind != .None, totalFiles: s.totalFiles,
                             matchingFiles: s.matchingFiles, scanning: s.scanning, overlay: overlay)
        if !overlay && s.hud.selected != 0 && s.hud.index == 0 {
            list.filteredSelection = String(s.hud.selectedName)
        }
        if list != listState { listState = list }
        var menu = MenuState()
        menu.hasData = s.hasData
        menu.hasFiles = s.canNavigate
        menu.rowCount = rows.count
        menu.hasWorkspace = s.workspaceKind != .None
        menu.canBrowseEnclosingFolder = s.canBrowseEnclosingFolder
        menu.pickingPivot = s.pickingPivot
        menu.canResetPivot = s.canResetPivot
        menu.loading = s.hud.status == .Loading
        menu.colorMode = s.colorMode.rawValue
        menu.hasIntensity = s.hasIntensity
        menu.hasColors = s.hasColors
        menu.hasLabels = s.hasLabels
        menu.labelPalette = s.labelPalette.rawValue
        menu.switchPolicy = s.switchPolicy.rawValue
        menu.eyeDomeLighting = s.eyeDomeLighting
        menu.hudVisible = s.hudVisible
        menu.inspectorVisible = s.inspectorVisible
        menu.perfVisible = s.perfVisible
        menu.overlay = overlay
        if menu != menuState { menuState = menu }
        let toolbar = ToolbarState(colorMode: ColorModeControl.State(s), pointSize: Int(s.pointSizePt.rounded()),
                                   switchPolicy: s.switchPolicy.rawValue, eyeDomeLighting: s.eyeDomeLighting,
                                   overlay: overlay)
        if toolbar != toolbarState {
            toolbarState = toolbar
            savePreferences(toolbar)
        }
        var content = ContentState()
        content.hasWorkspace = s.workspaceKind != .None
        let folder = s.workspaceKind == .None ? nil : String(s.workspaceFolder)
        let folders: [String] = s.workspaceKind == .None ? [] : s.watchedFolders.map { String($0) }
        if folder != workspaceFolder || folders != watchedFolders {
            workspaceFolder = folder
            watchedFolders = folders
            watchTargetChanged()
        }
        content.hasData = s.hasData
        content.scanning = s.scanning
        content.failedWithNothingShown = !s.hasData && s.hud.status == .Failed
        content.showProgress = s.hud.showProgress
        content.perfVisible = s.perfVisible
        content.inspectorVisible = s.inspectorVisible
        content.pickingPivot = s.pickingPivot
        let name = String(s.workspaceName)
        content.title = name.isEmpty ? "PointLoom" : name
        if content.inspectorVisible != contentState.inspectorVisible { reserveInspector(content.inspectorVisible) }
        if content != contentState { contentState = content }
    }

    private func reserveInspector(_ visible: Bool) {
        inspectorRelease?.cancel()
        inspectorRelease = nil
        if visible {
            inspectorReserved = true
        } else if NSWorkspace.shared.accessibilityDisplayShouldReduceMotion {
            inspectorReserved = false
        } else if inspectorReserved {
            // Matches the 0.25 s slide in ContentView.
            inspectorRelease = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(260))
                guard let self, !Task.isCancelled, !self.contentState.inspectorVisible else { return }
                self.inspectorReserved = false
            }
        }
    }

    /// Re-arms the single one-shot timer for the engine's next deadline.
    private func scheduleDeadline() {
        deadlineTimer?.cancel()
        deadlineTimer = nil
        guard let engine else { return }
        let seconds = engine.nextDeadline()
        guard seconds >= 0 else { return }
        let timer = DispatchSource.makeTimerSource(queue: .main)
        timer.schedule(deadline: .now() + seconds, leeway: .milliseconds(1))
        timer.setEventHandler { [weak self] in
            MainActor.assumeIsolated {
                self?.deadlineTimer = nil
                self?.processEvents()
            }
        }
        timer.resume()
        deadlineTimer = timer
    }

    // MARK: - System notifications

    /// Releases held inputs when the window loses focus or the App deactivates,
    /// so a held key or drag never keeps going (SPEC 7.2).
    func observeFocusLoss(center: NotificationCenter = .default) {
        let names: [Notification.Name] = [
            Notification.Name("NSWindowDidResignKeyNotification"),
            Notification.Name("NSApplicationDidResignActiveNotification"),
        ]
        for name in names {
            let token = center.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.releaseAllInputs() }
            }
            observers.append(token)
        }
    }
}
