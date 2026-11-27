import PointloomBridge
import SwiftUI

struct ContentView: View {
    let model: EngineModel

    var body: some View {
        NavigationSplitView {
            SidebarView(model: model)
                .navigationSplitViewColumnWidth(min: 240, ideal: 260, max: 320)
        } detail: {
            ZStack {
                // The viewport stays below the toolbar: extending its dark
                // background under the toolbar made the title unreadable in the
                // light appearance and let the toolbar cover the HUD.
                if model.hasMetal {
                    ViewportView(model: model)
                } else {
                    Color(red: 0.086, green: 0.094, blue: 0.114)
                    Text(model.engineAvailable ? "Metal is not available on this Mac" : "The engine could not be started")
                        .foregroundStyle(.secondary)
                }
                if !model.snapshot.hasData {
                    EmptyStateView()
                }
                HudView(snapshot: model.snapshot)
            }
        }
        .frame(minWidth: 800, minHeight: 500)
    }
}

struct SidebarView: View {
    let model: EngineModel

    var body: some View {
        // The file list arrives in M2; the sidebar stays empty until then.
        Color.clear
    }
}

struct EmptyStateView: View {
    var body: some View {
        Text("Open a folder (⌘O) or a PCD file (⇧⌘O)")
            .font(.callout)
            .foregroundStyle(.white.opacity(0.45))
            .allowsHitTesting(false)
    }
}

#if DEBUG
#Preview("Synthetic Cloud") {
    let model = EngineModel()
    model.loadSyntheticCloud(points: 100_000)
    return ContentView(model: model)
        .frame(width: 1000, height: 640)
}

#Preview("Empty State") {
    ContentView(model: EngineModel())
        .frame(width: 1000, height: 640)
}
#endif
