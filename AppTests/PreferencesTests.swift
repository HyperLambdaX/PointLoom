import PointLoomBridge
import XCTest

/// Canvas Background, Point Size and Eye-Dome Lighting are kept between
/// launches (SPEC 9.4, M7); the core never sees the storage.
@MainActor
final class PreferencesTests: XCTestCase {
    private var suite: String?

    override func tearDown() {
        if let suite { UserDefaults().removePersistentDomain(forName: suite) }
        super.tearDown()
    }

    private func makeDefaults() throws -> UserDefaults {
        let name = "PointLoomPreferencesTests-\(UUID().uuidString)"
        suite = name
        return try XCTUnwrap(UserDefaults(suiteName: name))
    }

    func testDisplayChoicesAreSavedAndRestored() throws {
        let defaults = try makeDefaults()
        let first = EngineModel(physicalMemory: 16 << 30)
        first.restorePreferences(from: defaults)
        XCTAssertEqual(first.toolbarState.pointSize, 2, "nothing saved yet: the defaults")
        XCTAssertFalse(first.toolbarState.eyeDomeLighting, "EDL is off by default")
        XCTAssertEqual(first.canvasBackground, .auto)
        XCTAssertNil(defaults.object(forKey: EngineModel.PreferenceKey.pointSize), "defaults are not written")
        XCTAssertNil(defaults.object(forKey: EngineModel.PreferenceKey.switchPolicy))

        first.perform(.PointSizeUp)  // the + key goes through the core as well
        first.perform(.PointSizeUp)
        first.setEyeDomeLighting(true)
        first.canvasBackground = .light
        XCTAssertEqual(defaults.integer(forKey: EngineModel.PreferenceKey.pointSize), 4)
        XCTAssertTrue(defaults.bool(forKey: EngineModel.PreferenceKey.eyeDomeLighting))
        XCTAssertEqual(defaults.string(forKey: EngineModel.PreferenceKey.canvasBackground), "Light")
        first.shutdown()

        let second = EngineModel(physicalMemory: 16 << 30)
        defer { second.shutdown() }
        second.restorePreferences(from: defaults)
        XCTAssertEqual(second.toolbarState.pointSize, 4)
        XCTAssertTrue(second.toolbarState.eyeDomeLighting)
        XCTAssertTrue(second.menuState.eyeDomeLighting)
        XCTAssertEqual(second.canvasBackground, .light)
        XCTAssertEqual(second.resolvedCanvasTheme(systemIsDark: true), .Light)
    }

    func testWithoutRestoringNothingIsSaved() throws {
        let defaults = try makeDefaults()
        let model = EngineModel(physicalMemory: 16 << 30)
        defer { model.shutdown() }
        model.setEyeDomeLighting(true)
        model.canvasBackground = .dark
        XCTAssertNil(defaults.object(forKey: EngineModel.PreferenceKey.eyeDomeLighting))
    }

    func testSettingsWindowValuesAreSavedRestoredAndReset() throws {
        let defaults = try makeDefaults()
        let first = EngineModel(physicalMemory: 16 << 30)
        first.restorePreferences(from: defaults)
        XCTAssertEqual(first.settings, first.defaultSettings)
        XCTAssertTrue(first.folderWatching)
        first.updateSettings {
            $0.rotationStepDegrees = 10
            $0.pointBudget = 5_000_000
            $0.memoryBudgetBytes = 1 << 30
            $0.smartThreshold = 4.5
            $0.pivotMarkerAlways = true
            $0.autoPickOffscreen = false
            $0.rotationMode = pointloom.RotationMode.Turntable.rawValue
            $0.rotationSensitivity = 1.75
        }
        first.setSwitchPolicy(.KeepView)
        first.folderWatching = false
        first.updateSettings { $0.rotationStepDegrees = 400 }  // the core clamps it
        XCTAssertEqual(first.settings.rotationStepDegrees, 45)
        XCTAssertEqual(defaults.double(forKey: EngineModel.PreferenceKey.rotationStep), 45)
        first.shutdown()

        let second = EngineModel(physicalMemory: 16 << 30)
        defer { second.shutdown() }
        second.restorePreferences(from: defaults)
        XCTAssertEqual(second.settings.rotationStepDegrees, 45)
        XCTAssertEqual(second.settings.pointBudget, 5_000_000)
        XCTAssertEqual(second.settings.memoryBudgetBytes, 1 << 30)
        XCTAssertEqual(second.settings.smartThreshold, 4.5)
        XCTAssertTrue(second.settings.pivotMarkerAlways)
        XCTAssertFalse(second.settings.autoPickOffscreen)
        XCTAssertEqual(second.settings.rotationMode, pointloom.RotationMode.Turntable.rawValue)
        XCTAssertEqual(second.settings.rotationSensitivity, 1.75, accuracy: 1e-6)
        XCTAssertEqual(second.toolbarState.switchPolicy, pointloom.SwitchPolicy.KeepView.rawValue)
        XCTAssertFalse(second.folderWatching)
        XCTAssertEqual(second.snapshot.perf.memoryBudgetBytes, 1 << 30)

        second.restoreDefaultSettings()
        XCTAssertEqual(second.settings, second.defaultSettings)
        XCTAssertEqual(second.settings.rotationMode, pointloom.RotationMode.Trackball.rawValue)
        XCTAssertEqual(second.settings.rotationSensitivity, 1.0, accuracy: 1e-6)
        XCTAssertNil(defaults.object(forKey: EngineModel.PreferenceKey.rotationMode))
        XCTAssertNil(defaults.object(forKey: EngineModel.PreferenceKey.rotationSensitivity))
        XCTAssertEqual(second.toolbarState.switchPolicy, pointloom.SwitchPolicy.AlwaysFrame.rawValue)

        // Explicitly choosing Smart must persist across restarts (not be treated as default).
        second.setSwitchPolicy(.Smart)
        XCTAssertNotNil(defaults.object(forKey: EngineModel.PreferenceKey.switchPolicy))
        let third = EngineModel(physicalMemory: 16 << 30)
        defer { third.shutdown() }
        third.restorePreferences(from: defaults)
        XCTAssertEqual(third.toolbarState.switchPolicy, pointloom.SwitchPolicy.Smart.rawValue)
        XCTAssertTrue(second.folderWatching)
        XCTAssertNil(defaults.object(forKey: EngineModel.PreferenceKey.rotationStep))
        XCTAssertNil(defaults.object(forKey: EngineModel.PreferenceKey.memoryBudget))
    }
}
