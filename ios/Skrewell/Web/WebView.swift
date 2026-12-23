import SwiftUI
import WebKit
import os

/// index.html, full screen, from the app bundle, with its audio played by AudioHost (see native-bridge.js).
struct WebView: UIViewRepresentable {
    func makeCoordinator() -> WebHost { WebHost() }
    func makeUIView(context: Context) -> WKWebView { context.coordinator.view }
    func updateUIView(_ view: WKWebView, context: Context) {}
}

@MainActor
final class WebHost: NSObject {
    static let scheme = "skrewell"               // (an origin of its own: the page's storage stays with it)
    private let audio = AudioHost()
    private let files = Bundle.main.resourceURL!.appendingPathComponent("web").standardizedFileURL
    private var parked: WKURLSchemeTask?         // the page's waiting request for scope batches
    private var saved: URL?                      // the capture being written
    private var debug = false
    private var reloadWhenActive = false
    private let log = Logger(subsystem: "shailevy.skrewell2", category: "web")

    private(set) lazy var view: WKWebView = {
        let c = WKWebViewConfiguration()
        c.setURLSchemeHandler(self, forURLScheme: Self.scheme)
        let bridge = try! String(contentsOf: Bundle.main.url(forResource: "native-bridge", withExtension: "js")!, encoding: .utf8)
        c.userContentController.addUserScript(WKUserScript(source: bridge, injectionTime: .atDocumentStart, forMainFrameOnly: true))
        c.userContentController.addScriptMessageHandler(self, contentWorld: .page, name: "skrewell")
        let v = WKWebView(frame: .zero, configuration: c)
        v.navigationDelegate = self
        v.uiDelegate = self
        v.isOpaque = false
        v.backgroundColor = .black
        v.scrollView.backgroundColor = .black
        v.scrollView.bounces = false              // the title row stays pinned: no rubber band at the top or the end
        v.scrollView.alwaysBounceVertical = false
        return v
    }()

    override init() {
        super.init()
        Prefs.register()
        audio.onStatus = { [weak self] s in
            guard let self, let d = try? JSONSerialization.data(withJSONObject: s), let j = String(data: d, encoding: .utf8) else { return }
            self.view.evaluateJavaScript("window.__skrewellStatus && window.__skrewellStatus(\(j))", completionHandler: nil)
        }
        let h = audio.host
        let t = Thread { [weak self] in
            while true {
                skr_host_wait(h)
                DispatchQueue.main.async { MainActor.assumeIsolated { self?.answer() } }
            }
        }
        t.name = "scope"
        t.qualityOfService = .userInteractive
        t.start()
        NotificationCenter.default.addObserver(forName: UIApplication.didBecomeActiveNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                if self.reloadWhenActive || self.debug != Prefs.debug { self.load() }
            }
        }
        load()
    }

    private func load() {
        reloadWhenActive = false
        debug = Prefs.debug
        view.isInspectable = debug
        view.load(URLRequest(url: URL(string: "\(Self.scheme)://app/index.html" + (debug ? "?debug" : ""))!))
    }
}

// MARK: messages from the page

extension WebHost: WKScriptMessageHandlerWithReply {
    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage,
                               replyHandler reply: @escaping @MainActor @Sendable (Any?, String?) -> Void) {
        guard let m = message.body as? [String: Any], let op = m["op"] as? String else { return reply(nil, "bad message") }
        do {
            switch op {
            case "cmd": audio.commands(m["q"] as? [[String: Any]] ?? []); reply(nil, nil)
            case "clock": reply(skr_host_now() * 1000, nil)
            case "hello": audio.pageLoaded(); reply(nil, nil)
            case "start": try audio.open(); reply(audio.status(), nil)
            case "resume": try audio.ensureRunning(); reply(audio.status(), nil)
            case "stats": reply(audio.stats(), nil)
            case "log": audio.logStats(margin: (m["margin"] as? NSNumber)?.doubleValue ?? 0); reply(nil, nil)
            default: reply(nil, "unknown: \(op)")
            }
        } catch {
            log.error("\(op, privacy: .public): \(error.localizedDescription, privacy: .public)")
            reply(nil, error.localizedDescription)
        }
    }
}

// MARK: the page's files, and the scope batches

extension WebHost: WKURLSchemeHandler {
    func webView(_ webView: WKWebView, start task: WKURLSchemeTask) {
        guard let url = task.request.url else { return task.didFailWithError(URLError(.badURL)) }
        switch url.path {
        case "/__native/poll": park(task)
        case "/__native/capture": respond(task, audio.capture(), "application/octet-stream")
        default:
            let file = files.appendingPathComponent(url.path).standardizedFileURL
            guard file.path.hasPrefix(files.path + "/"), let d = try? Data(contentsOf: file) else {
                return respond(task, Data(), "text/plain", status: 404)
            }
            respond(task, d, Self.types[file.pathExtension] ?? "application/octet-stream")
        }
    }

    func webView(_ webView: WKWebView, stop task: WKURLSchemeTask) {
        if parked === task { parked = nil }
    }

    private static let types = ["html": "text/html; charset=utf-8", "css": "text/css", "js": "text/javascript",
                                "json": "application/json", "png": "image/png", "woff2": "font/woff2"]

    private func respond(_ task: WKURLSchemeTask, _ data: Data, _ type: String, status: Int = 200) {
        let r = HTTPURLResponse(url: task.request.url!, statusCode: status, httpVersion: "HTTP/1.1", headerFields: [
            "Content-Type": type, "Content-Length": String(data.count), "Cache-Control": "no-store",
        ])!
        task.didReceive(r)
        task.didReceive(data)
        task.didFinish()
    }

    /// The request waits for the next batch (or a second, with nothing playing).
    private func park(_ task: WKURLSchemeTask) {
        answer(always: true)
        parked = task
        skr_host_ask(audio.host)
        DispatchQueue.main.asyncAfter(deadline: .now() + 1) { [weak self] in
            MainActor.assumeIsolated {
                if let self, self.parked === task { self.answer(always: true) }
            }
        }
    }

    private func answer(always: Bool = false) {
        guard let task = parked else { return }
        guard always || skr_host_has_news(audio.host) else { return skr_host_ask(audio.host) }
        parked = nil
        respond(task, audio.poll(), "application/octet-stream")
    }
}

// MARK: links, the capture's file, a web process that died

extension WebHost: WKNavigationDelegate, WKUIDelegate, WKDownloadDelegate {
    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction, decisionHandler: @escaping @MainActor @Sendable (WKNavigationActionPolicy) -> Void) {
        if action.shouldPerformDownload { return decisionHandler(.download) }
        guard let url = action.request.url, url.scheme == "https" || url.scheme == "http" else { return decisionHandler(.allow) }
        UIApplication.shared.open(url)           // a link in the info page: Safari
        decisionHandler(.cancel)
    }

    func webView(_ webView: WKWebView, navigationAction: WKNavigationAction, didBecome download: WKDownload) { download.delegate = self }

    func download(_ download: WKDownload, decideDestinationUsing response: URLResponse, suggestedFilename: String,
                  completionHandler: @escaping @MainActor @Sendable (URL?) -> Void) {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        saved = dir.appendingPathComponent((suggestedFilename as NSString).lastPathComponent)
        completionHandler(saved)
    }

    func downloadDidFinish(_ download: WKDownload) {
        guard let file = saved, let root = view.window?.rootViewController else { return }
        let sheet = UIActivityViewController(activityItems: [file], applicationActivities: nil)
        sheet.popoverPresentationController?.sourceView = view
        root.present(sheet, animated: true)
    }

    func download(_ download: WKDownload, didFailWithError error: Error, resumeData: Data?) {
        log.error("capture: \(error.localizedDescription, privacy: .public)")
    }

    /// iOS may end the page's process in the background: the sound goes on, the page comes back when it's looked at.
    func webViewWebContentProcessDidTerminate(_ webView: WKWebView) {
        log.error("the web process ended")
        if UIApplication.shared.applicationState == .active { load() } else { reloadWhenActive = true }
    }
}
