import SwiftUI

@main
struct SkrewellApp: App {
    var body: some Scene {
        WindowGroup {
            // The page is laid out for a browser: it gets the safe area, black around it.
            ZStack {
                Color.black.ignoresSafeArea()
                WebView().ignoresSafeArea(.keyboard)
            }
            .preferredColorScheme(.dark)
        }
    }
}

/// Settings app > Skrewell2
enum Prefs {
    static func register() { UserDefaults.standard.register(defaults: ["debug": false, "ioFrames": "128"]) }
    static var debug: Bool { UserDefaults.standard.bool(forKey: "debug") }
    static var ioFrames: Int {
        let n = Int(UserDefaults.standard.string(forKey: "ioFrames") ?? "") ?? 128
        return min(1024, max(32, n))
    }
}
