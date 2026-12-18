import AppKit
import Foundation
import PointLoomBridge
import XCTest

/// App-side M6 checks: LAS and LAZ rows, failure reasons that name the format,
/// units in the HUD and the Inspector, the coordinate system section, and the
/// texts that no longer say PCD. Built from real engine snapshots of the laspy
/// fixtures (Core/tests/fixtures/las).
@MainActor
final class LasUiTests: XCTestCase {
    private var folders: [URL] = []

    func testCopyXYZWaitsForTheSourceAndLabelsFallbackPrecision() throws {
        var snapshot = pointloom.UiSnapshot()
        snapshot.pickedPoint.valid = true
        snapshot.pickedPoint.sourceLoading = true
        snapshot.pickedPoint.displayWorld.x = 10
        snapshot.pickedPoint.sourceWorld.x = 20
        let reading = try XCTUnwrap(InspectorView.Info(snapshot).pickedPoint)
        XCTAssertNil(reading.copyText)
        snapshot.pickedPoint.sourceLoading = false
        snapshot.pickedPoint.sourceUnavailable = true
        let fallback = try XCTUnwrap(InspectorView.Info(snapshot).pickedPoint)
        XCTAssertEqual(fallback.precisionNote, "Display precision only (float32)")
        XCTAssertTrue(try XCTUnwrap(fallback.copyText).hasPrefix("10."))
        snapshot.pickedPoint.sourceUnavailable = false
        snapshot.pickedPoint.sourceLoaded = true
        let exact = try XCTUnwrap(InspectorView.Info(snapshot).pickedPoint)
        XCTAssertTrue(try XCTUnwrap(exact.copyText).hasPrefix("20."))
    }

    override func tearDown() {
        folders.forEach { try? FileManager.default.removeItem(at: $0) }
        folders.removeAll()
        super.tearDown()
    }

    private static let fixtures = URL(fileURLWithPath: #filePath)
        .deletingLastPathComponent().deletingLastPathComponent()
        .appendingPathComponent("Core/tests/fixtures/las")

    private func spin(until condition: () -> Bool, timeout: TimeInterval = 20) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while !condition() && Date() < deadline {
            RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01))
        }
        return condition()
    }

    /// ftus.las (WKT, US survey feet), geo.las (degrees), utm.las (GeoTIFF without a
    /// unit key), tile.laz (the compression bit set) and old.las (LAS 1.1).
    private func makeFolder() throws -> URL {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-las-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        folders.append(folder)
        func copy(_ fixture: String, _ name: String, patch: (inout Data) -> Void = { _ in }) throws {
            var data = try Data(contentsOf: Self.fixtures.appendingPathComponent(fixture))
            patch(&data)
            try data.write(to: folder.appendingPathComponent(name))
        }
        try copy("pf7_v14_ftus.las", "ftus.las")
        try copy("pf8_v14_geographic.las", "geo.las")
        try copy("pf1_v12_utm.las", "utm.las")
        try copy("pf6_v14_utm.las", "tile.laz") { $0[104] |= 0x80 }
        try copy("pf0_v12.las", "old.las") { $0[25] = 1 }
        return folder
    }

    private func open() throws -> EngineModel {
        let model = EngineModel(physicalMemory: 16 << 30)
        model.setViewport(widthPx: 1200, heightPx: 800, backingScale: 2)
        model.setCacheEnabled(false)
        XCTAssertEqual(model.openFolder(path: try makeFolder().path), .Opened)
        XCTAssertTrue(spin { !model.snapshot.scanning && model.rows.count == 5 && model.snapshot.hud.status != .Loading })
        return model
    }

    private func select(_ model: EngineModel, _ name: String) {
        guard let row = model.rows.first(where: { $0.name == name }) else { return XCTFail("no row \(name)") }
        model.selectFile(row.id, fitActive: false)
        XCTAssertTrue(spin { model.snapshot.hud.selected == row.id && model.snapshot.hud.status != .Loading })
    }

    func testRowsShowTheFormatAndLazAndOldVersionsSayWhy() throws {
        let model = try open()
        defer { model.shutdown() }
        let rows = Dictionary(uniqueKeysWithValues: model.rows.map { ($0.name, $0) })
        let ftus = try XCTUnwrap(rows["ftus.las"])
        XCTAssertTrue(Formatting.rowDetail(ftus).hasPrefix("LAS 1.4 · 40 pts"))
        XCTAssertTrue(Formatting.rowDetail(try XCTUnwrap(rows["utm.las"])).hasPrefix("LAS 1.2 · "))

        let laz = try XCTUnwrap(rows["tile.laz"])
        XCTAssertEqual(laz.state, .Failed)
        XCTAssertTrue(Formatting.rowDetail(laz).hasPrefix("LAZ 1.4 · 40 pts"))
        XCTAssertEqual(Formatting.fileError(laz.error, detail: laz.errorDetail, format: laz.format), "LAZ isn’t supported yet")

        let old = try XCTUnwrap(rows["old.las"])
        XCTAssertEqual(old.state, .Failed)
        XCTAssertEqual(Formatting.rowDetail(old).components(separatedBy: " · ").first, "LAS")  // no header: no version
        XCTAssertEqual(Formatting.fileError(old.error, detail: old.errorDetail, format: old.format), "LAS 1.1 isn’t supported")

        // PCD rows keep their detail line; header errors name the format.
        let pcdRow = FileItem(id: 1, name: "a.pcd", subfolder: "", pointCount: 2_100_000, fileBytes: 50_000_000,
                              matches: [], state: .Unloaded, error: .None, precisionWarning: false)
        XCTAssertFalse(Formatting.rowDetail(pcdRow).contains("PCD"))
        XCTAssertEqual(Formatting.fileError(.InvalidHeader, format: .Pcd), "the PCD header isn’t valid")
        XCTAssertEqual(Formatting.fileError(.InvalidHeader, format: .Las), "the LAS header isn’t valid")
        XCTAssertEqual(Formatting.fileError(.UnsupportedPointFormat, detail: "11", format: .Las),
                       "LAS point format 11 isn’t supported")

        // Selecting the LAZ file shows the reason at once.
        select(model, "tile.laz")
        XCTAssertEqual(model.snapshot.hud.status, .Failed)
        XCTAssertTrue(Formatting.hudLines(model.snapshot).contains { $0.hasSuffix("LAZ isn’t supported yet") })
        let info = InspectorView.Info(model.snapshot)
        XCTAssertEqual(info.format, "LAZ 1.4 · Point Format 6")
        XCTAssertEqual(info.failure, "Couldn’t read the file: LAZ isn’t supported yet")
        XCTAssertTrue(info.crs.contains { $0 == ("EPSG", "32650") })

        select(model, "old.las")
        XCTAssertTrue(Formatting.hudLines(model.snapshot).contains { $0.hasSuffix("LAS 1.1 isn’t supported") })
    }

    func testUnitsAndTheCoordinateSystemReachTheHudAndTheInspector() throws {
        let model = try open()
        defer { model.shutdown() }

        select(model, "ftus.las")
        var s = model.snapshot
        XCTAssertEqual(s.hud.horizontalUnit.kind, .UsSurveyFoot)
        XCTAssertTrue(Formatting.hudLines(s).contains { $0.hasSuffix(" US ft") && $0.contains(" × ") })
        var info = InspectorView.Info(s)
        XCTAssertEqual(info.format, "LAS 1.4 · Point Format 7")
        XCTAssertTrue(info.crs.contains { $0 == ("EPSG", "2227") })
        XCTAssertTrue(info.crs.contains { $0 == ("Horizontal Units", "US survey foot") })
        XCTAssertTrue(info.crs.contains { $0 == ("Source", "WKT") })
        XCTAssertTrue(info.wkt.contains("2227"))
        XCTAssertNil(info.unitsNote)
        XCTAssertTrue(info.las.contains { $0 == ("Withheld", "10") })
        XCTAssertTrue(info.las.contains { $0 == ("Software", "laspy 2.7.0") })
        XCTAssertTrue(info.origin.hasSuffix(" US ft"))
        // One unit for x / y and z: one local magnitude row, as before.
        XCTAssertEqual(info.localMagnitudes.map(\.0), ["Max Local Magnitude"])
        XCTAssertTrue(info.localMagnitudes[0].1.hasSuffix(" US ft"))
        XCTAssertTrue(info.coordinateNote.hasSuffix(" US ft."))
        XCTAssertTrue(info.fields.contains { $0 == InspectorView.Info.Field(name: "return number", detail: "4 bits") })
        XCTAssertEqual(info.grid, "")
        // The Height legend in the vertical unit.
        XCTAssertEqual(LegendView.Data(s).heightUnit, "US ft")

        // GeoTIFF with an EPSG code but no unit key: not inferred, noted.
        select(model, "utm.las")
        info = InspectorView.Info(model.snapshot)
        XCTAssertEqual(info.unitsNote, "Units not specified · assumed metres")
        XCTAssertTrue(info.crs.contains { $0 == ("Horizontal Units", "not specified") })
        XCTAssertTrue(info.crs.contains { $0 == ("Source", "GeoTIFF") })
        XCTAssertTrue(Formatting.hudLines(model.snapshot).contains { $0.hasSuffix(" m") && $0.contains(" × ") })
        XCTAssertEqual(info.localMagnitudes.map(\.0), ["Max Local Magnitude"])
        XCTAssertTrue(info.localMagnitudes[0].1.hasSuffix(" m"))

        // Geographic coordinates are flagged; x / y in degrees, z in metres.
        select(model, "geo.las")
        s = model.snapshot
        XCTAssertTrue(s.hud.geographic)
        let lines = Formatting.hudLines(s)
        XCTAssertTrue(lines.contains("Geographic coordinates (degrees) · not reprojected"))
        XCTAssertTrue(lines.contains { $0.contains("° × ") && $0.hasSuffix(" m") })
        info = InspectorView.Info(s)
        XCTAssertEqual(info.unitsNote, "Geographic coordinates (degrees) · not reprojected")
        XCTAssertTrue(info.origin.contains("°"))
        // Local magnitudes and spacing: x / y in degrees, z in metres, apart.
        // The z magnitude (1.08 m) is the larger number; it must not get "°".
        XCTAssertEqual(info.localMagnitudes.map(\.0), ["Max Local Magnitude XY", "Max Local Magnitude Z"])
        XCTAssertTrue(info.localMagnitudes[0].1.hasSuffix("°"))
        XCTAssertEqual(info.localMagnitudes[1].1, "1.08 m")
        // The angular x / y spacing also in metres from the core, marked approximate.
        XCTAssertTrue(info.coordinateNote.contains("° (≈ "))
        XCTAssertTrue(info.coordinateNote.contains(" µm) in XY, "))
        XCTAssertTrue(info.coordinateNote.hasSuffix(" µm in Z."))
    }

    /// The maintainer's M6 check (e_geographic_pf3.las): x / y within 0.0029°,
    /// z 51.645-83.406 m. The largest local magnitude is the 31.761 m of z.
    func testGeographicLocalMagnitudesKeepTheirUnits() {
        var s = pointloom.UiSnapshot()
        s.inspector.loaded = true
        s.inspector.horizontalUnit.kind = .Degree
        s.inspector.verticalUnit.kind = .Metre
        s.inspector.maxLocalHorizontal = 0.0029
        s.inspector.maxLocalVertical = 31.761
        s.inspector.displayQuantizationHorizontal = 0x1p-32  // float32 spacing at 0.0029
        s.inspector.displayQuantizationVertical = 0x1p-19    // at 31.761
        s.inspector.displayQuantizationHorizontalMetres = 0x1p-32 * 111_319.49
        s.inspector.crs.geographic = true
        var info = InspectorView.Info(s)
        XCTAssertEqual(info.localMagnitudes.map(\.0), ["Max Local Magnitude XY", "Max Local Magnitude Z"])
        XCTAssertEqual(info.localMagnitudes.map(\.1), ["0.00290°", "31.8 m"])
        XCTAssertEqual(info.coordinateNote,
                       "Display-reconstructed coordinates; spacing ≈ 0.000000000233° (≈ 25.9 µm) in XY, 1.91 µm in Z.")

        // Any angular unit (grads here) gets the metres.
        s.inspector.horizontalUnit.kind = .Other
        s.inspector.horizontalUnit.name = std.string("grad")
        s.inspector.displayQuantizationHorizontalMetres = 0x1p-32 * 111_319.49 * 0.9
        info = InspectorView.Info(s)
        XCTAssertEqual(info.coordinateNote,
                       "Display-reconstructed coordinates; spacing ≈ 0.000000000233 grad (≈ 23.3 µm) in XY, 1.91 µm in Z.")

        // Linear units stay as they are: feet need no "≈ metres".
        s.inspector.crs.geographic = false
        s.inspector.horizontalUnit.kind = .Foot
        s.inspector.displayQuantizationHorizontal = 0x1p-14
        s.inspector.displayQuantizationHorizontalMetres = 0x1p-14 * 0.3048
        info = InspectorView.Info(s)
        XCTAssertEqual(info.coordinateNote, "Display-reconstructed coordinates; spacing ≈ 0.0000610 ft in XY, 1.91 µm in Z.")

        // Same units (metres assumed for unspecified): one row, the larger value.
        s.inspector.horizontalUnit.kind = .Unspecified
        s.inspector.maxLocalHorizontal = 412.3
        s.inspector.displayQuantizationHorizontal = 0x1p-15
        info = InspectorView.Info(s)
        XCTAssertEqual(info.localMagnitudes.map(\.0), ["Max Local Magnitude"])
        XCTAssertEqual(info.localMagnitudes.map(\.1), ["412 m"])
        XCTAssertEqual(info.coordinateNote, "Display-reconstructed coordinates; spacing ≈ 30.5 µm.")
    }

    func testUnitFormatting() {
        var feet = pointloom.AxisUnitInfo()
        feet.kind = .Foot
        var metres = pointloom.AxisUnitInfo()
        metres.kind = .Metre
        var degrees = pointloom.AxisUnitInfo()
        degrees.kind = .Degree
        var grads = pointloom.AxisUnitInfo()
        grads.kind = .Other
        grads.name = std.string("grad")
        XCTAssertEqual(Formatting.geographicNote(grads), "Geographic coordinates (grad) · not reprojected")
        let unspecified = pointloom.AxisUnitInfo()
        var e = pointloom.Vec3d()
        e.x = 412.2
        e.y = 86
        e.z = 52.4
        XCTAssertEqual(Formatting.extent(e, horizontal: unspecified, vertical: unspecified), "412 × 86 × 52 m")
        XCTAssertEqual(Formatting.extent(e, horizontal: feet, vertical: feet), "412 × 86 × 52 ft")
        XCTAssertEqual(Formatting.extent(e, horizontal: feet, vertical: metres), "412 ft × 86 ft × 52 m")
        e.x = 1e20
        XCTAssertTrue(Formatting.extent(e, horizontal: feet, vertical: feet).hasSuffix(" × 86 × 52 ft"))
        e.x = 0.005
        e.y = 0.003
        XCTAssertEqual(Formatting.extent(e, horizontal: grads, vertical: metres, geographic: true),
                       "0.005 grad × 0.003 grad × 52 m")
        var p = pointloom.Vec3d()
        p.x = 500123.25
        p.y = 3500456.5
        p.z = 40
        XCTAssertEqual(Formatting.coordinates(p), "500123.250, 3500456.500, 40.000")
        XCTAssertEqual(Formatting.coordinates(p, horizontal: metres, vertical: metres), "500123.250, 3500456.500, 40.000")
        XCTAssertEqual(Formatting.coordinates(p, horizontal: feet, vertical: feet), "500123.250, 3500456.500, 40.000 ft")
        XCTAssertEqual(Formatting.coordinates(p, horizontal: feet, vertical: metres), "500123.250, 3500456.500 ft, 40.000 m")
        p.x = 117.0012345
        p.y = 31.5
        XCTAssertEqual(Formatting.coordinates(p, horizontal: degrees, vertical: metres), "117.0012345°, 31.5000000°, 40.000 m")
        XCTAssertEqual(Formatting.legendValue(52.26, mode: .Height, heightUnit: "ft"), "52.3 ft")
        XCTAssertEqual(Formatting.legendValue(52.25, mode: .Intensity, heightUnit: "ft"), "52.25")
    }

    /// The maintainer's D2 check showed "-0.0 m" and "-0.0 ft" at the bottom of
    /// the Height legend: the metres layer (z 0 / 9.144 / 18.288 m, origin z
    /// 9.144) has a robust minimum of 9.144 + Float(-9.144), a float rounding
    /// below 0, and the feet layer shares that range converted to feet.
    func testValuesThatRoundToZeroHaveNoSign() {
        let low = 9.144 + Double(Float(-9.144))
        XCTAssertLessThan(low, 0)
        XCTAssertEqual(Formatting.legendValue(low, mode: .Height, heightUnit: "m"), "0.0 m")
        XCTAssertEqual(Formatting.legendValue(low / 0.3048, mode: .Height, heightUnit: "ft"), "0.0 ft")
        XCTAssertEqual(Formatting.legendValue(-0.04, mode: .Height, heightUnit: "m"), "0.0 m")
        // The D2 upper ends, and heights below 0 that show stay negative.
        XCTAssertEqual(Formatting.legendValue(18.288, mode: .Height, heightUnit: "m"), "18.3 m")
        XCTAssertEqual(Formatting.legendValue(60, mode: .Height, heightUnit: "ft"), "60.0 ft")
        XCTAssertEqual(Formatting.legendValue(-0.06, mode: .Height, heightUnit: "m"), "-0.1 m")
        XCTAssertEqual(Formatting.legendValue(-12.34, mode: .Height, heightUnit: "ft"), "-12.3 ft")
        XCTAssertEqual(Formatting.legendValue(-0.001, mode: .Intensity), "0")
        XCTAssertEqual(Formatting.legendValue(-0.25, mode: .Intensity), "-0.25")

        // Coordinates at their own precision (mm; 1e-7 for degrees).
        var p = pointloom.Vec3d()
        p.x = -85
        p.y = -0.0000004
        p.z = low
        XCTAssertEqual(Formatting.coordinates(p), "-85.000, 0.000, 0.000")
        p.z = -0.0006
        XCTAssertEqual(Formatting.coordinates(p), "-85.000, 0.000, -0.001")
        var degrees = pointloom.AxisUnitInfo()
        degrees.kind = .Degree
        p.x = -0.00000004
        p.y = -0.0000001
        XCTAssertEqual(Formatting.coordinates(p, horizontal: degrees), "0.0000000°, -0.0000001°, -0.001 m")
    }

    /// M7: the colour bar reads as one sentence with its units.
    func testTheLegendHasAnAccessibilityLabelWithUnits() {
        var legend = LegendView.Data()
        legend.mode = .Height
        legend.available = true
        legend.low = -5.3e-8
        legend.high = 18.288
        legend.heightUnit = "m"
        XCTAssertEqual(Formatting.legendAccessibilityLabel(legend), "Height legend, 0.0 m to 18.3 m")
        XCTAssertTrue(Formatting.keyHintsAccessibilityLabel.contains("left and right arrows rotate"))
    }

    func testSubMillimetreCoordinatesShowFourDecimalPlaces() {
        XCTAssertEqual(Formatting.coordinateDigits(sourceQuantizationMetres: 0.0001), 4)
        XCTAssertEqual(Formatting.coordinateDigits(sourceQuantizationMetres: 0.0005), 4)
        XCTAssertEqual(Formatting.coordinateDigits(sourceQuantizationMetres: 0.001), 3)
        XCTAssertEqual(Formatting.coordinateDigits(sourceQuantizationMetres: 0.0), 3)

        var a = pointloom.Vec3d()
        a.x = 500000.1230; a.y = 3500000.5670; a.z = 42.1000
        var b = pointloom.Vec3d()
        b.x = 500000.1234; b.y = 3500000.5678; b.z = 42.1004
        XCTAssertEqual(Formatting.coordinates(a, fractionDigits: 4), "500000.1230, 3500000.5670, 42.1000")
        XCTAssertEqual(Formatting.coordinates(b, fractionDigits: 4), "500000.1234, 3500000.5678, 42.1004")
    }
}
