import SwiftUI

@main
struct AMDColorControlApp: App {
    @StateObject private var model = AppModel()

    var body: some Scene {
        WindowGroup("AMD Color Control") {
            ContentView()
                .environmentObject(model)
                .frame(minWidth: 560, idealWidth: 620, minHeight: 640)
        }
        .windowResizability(.contentSize)
        .commands {
            CommandGroup(replacing: .newItem) {}
        }
    }
}
