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
}
