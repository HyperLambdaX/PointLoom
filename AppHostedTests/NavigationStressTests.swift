import AppKit
import PointLoomBridge
import XCTest

@testable import PointLoom

/// SPEC 10: the navigation stress test in the real App (a shorter run of
/// Debug ▸ Run Navigation Stress Test): switches, cancels and picks through
/// the same calls as the menus and keys, then memory back where it started
/// and never above the budget.
@MainActor
final class NavigationStressTests: XCTestCase {
    private var folder: URL?

    override func tearDown() {
        if let folder { try? FileManager.default.removeItem(at: folder) }
        super.tearDown()
    }

    func testSwitchingAndCancellingKeepsMemoryWithinTheBudgetAndReturnsIt() async throws {
        let model = try XCTUnwrap(AppDelegate.model)
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("pointloom-stress-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        self.folder = folder
        for i in 1...8 {
            try LoadingFixtures.binaryPCD(count: 500 * i).write(to: folder.appendingPathComponent("s\(i).pcd"))
        }
        let opened: pointloom.OpenResult = .Opened
        model.setOverlayMode(false)
        XCTAssertEqual(model.openFolder(path: folder.path), opened)
        let deadline = Date().addingTimeInterval(20)
        while !(model.snapshot.hasData && !model.snapshot.scanning && model.rows.count == 8) && Date() < deadline {
            try await Task.sleep(for: .milliseconds(10))
        }
        guard model.snapshot.hasData, !model.snapshot.scanning, model.rows.count == 8 else {
            return XCTFail("The eight-file stress workspace did not finish loading.")
        }

        let result = await DebugBench(model: model).runStressTest(operations: 60, cancels: 20)
        if let error = result.error { return XCTFail(error) }
        XCTAssertEqual(result.operations, 60)
        XCTAssertGreaterThan(result.selectionChanges, 0)
        XCTAssertEqual(result.cancelRequests, 20)
        XCTAssertLessThanOrEqual(result.cancellations, result.cancelRequests)
        XCTAssertLessThanOrEqual(result.peakBytes, result.budgetBytes, result.text)
        XCTAssertGreaterThan(result.baselineBytes, 0)
        XCTAssertEqual(result.endBytes, result.baselineBytes, result.text)
        XCTAssertGreaterThan(result.latencies.count + result.offScreen, 0, result.text)
    }
}

enum LoadingFixtures {
    static func binaryPCD(count: Int) -> Data {
        var data = Data("""
            VERSION 0.7
            FIELDS x y z
            SIZE 4 4 4
            TYPE F F F
            COUNT 1 1 1
            WIDTH \(count)
            HEIGHT 1
            VIEWPOINT 0 0 0 1 0 0 0
            POINTS \(count)
            DATA binary

            """.utf8)
        for i in 0..<count {
            let point = [Float(i) * 0.01, Float(i % 37) * 0.05, Float(i % 11) * 0.02]
            for value in point {
                withUnsafeBytes(of: value.bitPattern.littleEndian) { data.append(contentsOf: $0) }
            }
        }
        return data
    }
}
