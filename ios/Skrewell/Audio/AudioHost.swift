import AVFoundation
import UIKit
import os

/// The engine on the phone's output: AVAudioEngine around skr_host, always at the output's own rate.
/// Everything here runs on the main thread, except the render block, which only calls skr_host_render.
@MainActor
final class AudioHost {
    let host: OpaquePointer
    /// The output changed (rate, latency, running or not): the page is told.
    var onStatus: (([String: Any]) -> Void)?

    private let log = Logger(subsystem: "shailevy.skrewell2", category: "audio")
    private let session = AVAudioSession.sharedInstance()
    private var engine: AVAudioEngine?
    private var rate = 48000.0          // the engine's
    private var hwRate = 0.0            // the output's, when we started on it
    private var askedFrames = 0
    private var outputLatency = 0.0
    private var wanted = false          // the page has opened its audio context
    private(set) var playing = false
    private var interrupted = false
    private var active = true           // the app is in the foreground
    private var restarts = -1
    private var pendingRestart: DispatchWorkItem?
    private var ticks = 0
    /// The page's automation lines while the page is hidden (screen off): see skr_lines.h.
    private let lines: OpaquePointer = skr_lines_create()!
    private var linesTimer: DispatchSourceTimer?

    init() {
        guard let h = skr_host_create(48000) else { fatalError("out of memory") }
        host = h
        let nc = NotificationCenter.default
        func on(_ name: Notification.Name, _ f: @escaping @MainActor (Notification) -> Void) {
            _ = nc.addObserver(forName: name, object: nil, queue: .main) { n in MainActor.assumeIsolated { f(n) } }
        }
        on(AVAudioSession.routeChangeNotification) { [weak self] n in self?.routeChanged(n) }
        on(AVAudioSession.interruptionNotification) { [weak self] n in self?.interruption(n) }
        on(AVAudioSession.mediaServicesWereResetNotification) { [weak self] _ in
            self?.engine = nil
            self?.restartSoon("media services were reset")
        }
        on(.AVAudioEngineConfigurationChange) { [weak self] n in
            guard let self, let e = self.engine, n.object as? AVAudioEngine === e else { return }
            if self.stale { self.restartSoon("the engine's configuration changed") }
        }
        on(UIApplication.didEnterBackgroundNotification) { [weak self] _ in self?.background() }
        on(UIApplication.willEnterForegroundNotification) { [weak self] _ in self?.foreground() }
        on(UIApplication.didBecomeActiveNotification) { [weak self] _ in self?.foreground() }
        let t = Timer(timeInterval: 1, repeats: true) { [weak self] _ in MainActor.assumeIsolated { self?.tick() } }
        RunLoop.main.add(t, forMode: .common)
    }

    // MARK: the page

    /// A new audio context: the engine from scratch, silent until the page says run.
    func open() throws {
        send { skr_host_send(host, Int32(SKR_C_RESET), 0, nil, 0) }
        skr_host_commit(host)
        setPlaying(false)
        wanted = true
        try ensureRunning()
    }

    func ensureRunning() throws {
        guard wanted else { return }
        interrupted = false
        if engine == nil || stale { try restart("start") }
    }

    /// A new page was loaded: what the last one played fades out.
    func pageLoaded() { stopLines(); command(["c": "run", "on": false]); skr_host_commit(host) }

    /// The page's messages, in order; the engine takes them all between two blocks.
    func commands(_ q: [[String: Any]]) {
        q.forEach(command)
        skr_host_commit(host)
    }

    private func command(_ m: [String: Any]) {
        guard let c = m["c"] as? String else { return }
        func num(_ k: String) -> Double? { (m[k] as? NSNumber)?.doubleValue }
        func put(_ cmd: Int, _ a: [Double] = [], off: UInt32 = 0) {
            guard a.allSatisfy(\.isFinite) else { return }
            send { skr_host_send(host, Int32(cmd), off, a, Int32(a.count)) }
        }
        switch c {
        case "run":
            let on = (m["on"] as? NSNumber)?.boolValue ?? false
            put(SKR_C_RUN, [on ? 1 : 0])
            setPlaying(on)
        case "vol": if let x = num("x") { put(SKR_C_VOL, [x]) }
        case "pf": if let x = num("x"), let off = num("off"), off >= 0, off < 440 { put(SKR_C_PF, [x], off: UInt32(off)) }
        case "pm": if let x = num("m") { put(SKR_C_PM, [x]) }
        case "morph": if let x = num("ms") { put(SKR_C_MORPH, [x]) }
        case "snap": put(SKR_C_SNAP)
        case "patch":
            guard let s = m["b64"] as? String, let d = Data(base64Encoded: s) else { return }
            let bytes = [UInt8](d)
            send { skr_host_send_patch(host, bytes, UInt32(bytes.count)) }
        case "verb", "glue":
            guard let a = (m["a"] as? [NSNumber])?.map(\.doubleValue), a.count == (c == "verb" ? 7 : 5) else { return }
            put(c == "verb" ? SKR_C_VERB : SKR_C_GLUE, a)
        case "cap": if let n = num("n"), n >= 1, n <= 192000 * 30 { _ = skr_host_cap_begin(host, UInt32(n)) }
        case "lines":
            if (m["on"] as? NSNumber)?.boolValue == true, let a = (m["a"] as? [NSNumber])?.map(\.doubleValue), a.allSatisfy(\.isFinite) {
                if skr_lines_load(lines, a, UInt32(a.count)) { startLines() } else { log.error("lines: not a snapshot") }
            } else { stopLines() }
        default: log.error("unknown message \(c, privacy: .public)")
        }
    }

    /// The lines play from here, every 5 ms, until the page takes them back (or a new page loads).
    private func startLines() {
        guard linesTimer == nil else { return }
        let t = DispatchSource.makeTimerSource(queue: .main)
        t.schedule(deadline: .now(), repeating: .milliseconds(5), leeway: .milliseconds(1))
        t.setEventHandler { [weak self] in
            MainActor.assumeIsolated {
                guard let self, skr_lines_active(self.lines) else { return }
                _ = skr_lines_tick(self.lines, self.host, skr_host_now() * 1000)
            }
        }
        linesTimer = t
        t.resume()
        log.info("lines: the app plays them")
    }
    private func stopLines() {
        skr_lines_stop(lines)
        linesTimer?.cancel(); linesTimer = nil
    }

    /// The ring only fills up while nothing renders (an interruption): then the commands are applied from here.
    private func send(_ f: () -> Bool) {
        if f() { return }
        teardown()
        skr_host_commit(host)
        skr_host_flush(host)
        _ = f()
        restartSoon("commands were waiting")
    }

    private func setPlaying(_ on: Bool) {
        playing = on
        UIApplication.shared.isIdleTimerDisabled = on      // (the page's wake lock isn't there in a web view)
        if on && !interrupted && (engine == nil || stale) { restartSoon("play") }
    }

    // MARK: the output

    /// The engine has stopped, or the output runs at another rate than the one it was started for.
    private var stale: Bool {
        guard let e = engine else { return true }
        let now = e.outputNode.outputFormat(forBus: 0).sampleRate
        return !e.isRunning || (now > 0 && now != hwRate)
    }

    private func teardown() {
        engine?.stop()
        engine = nil
    }

    private func restart(_ why: String) throws {
        pendingRestart?.cancel(); pendingRestart = nil
        teardown()
        try session.setCategory(.playback, mode: .default)
        try session.setPreferredSampleRate(48000)          // a wish: the output has the last word
        try session.setActive(true)
        askedFrames = Prefs.ioFrames
        try session.setPreferredIOBufferDuration(Double(askedFrames) / session.sampleRate)

        let e = AVAudioEngine()
        let hw = e.outputNode.outputFormat(forBus: 0).sampleRate
        hwRate = hw > 0 ? hw : session.sampleRate
        // The engine's buffers are sized for up to 48 kHz; on a faster output the mixer converts.
        rate = min(hwRate, 48000)
        guard let format = AVAudioFormat(standardFormatWithSampleRate: rate, channels: 2) else {
            throw NSError(domain: "Skrewell", code: 1, userInfo: [NSLocalizedDescriptionKey: "no output format"])
        }
        skr_host_restart(host, Float(rate))
        let source = Self.source(host, format)
        e.attach(source)
        e.connect(source, to: e.mainMixerNode, format: format)
        e.prepare()
        try e.start()
        engine = e
        restarts += 1
        outputLatency = session.outputLatency
        logStatus(why)
        onStatus?(status())
    }

    /// (not on the main actor: iOS calls the block on its audio thread, where it may only call C)
    private nonisolated static func source(_ h: OpaquePointer, _ format: AVAudioFormat) -> AVAudioSourceNode {
        AVAudioSourceNode(format: format) { _, ts, frames, list in
            let b = UnsafeMutableAudioBufferListPointer(list)
            guard b.count > 1, let l = b[0].mData, let r = b[1].mData else { return noErr }
            let t = ts.pointee
            skr_host_render(h, t.mFlags.contains(.hostTimeValid) ? t.mHostTime : 0, t.mSampleTime,
                            l.assumingMemoryBound(to: Float.self), r.assumingMemoryBound(to: Float.self), frames)
            return noErr
        }
    }

    /// Route changes come in bursts and the output's rate settles during them: one restart, just after.
    private func restartSoon(_ why: String) {
        guard wanted else { return }
        pendingRestart?.cancel()
        let w = DispatchWorkItem { [weak self] in MainActor.assumeIsolated { self?.restartNow(why) } }
        pendingRestart = w
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.03, execute: w)
    }

    private func restartNow(_ why: String) {
        pendingRestart = nil
        guard !interrupted, playing || active else { return }
        do { try restart(why) } catch {
            log.error("restart (\(why, privacy: .public)): \(error.localizedDescription, privacy: .public)")
            teardown()                                     // tick() tries again
            onStatus?(status())
        }
    }

    private func routeChanged(_ n: Notification) {
        let raw = n.userInfo?[AVAudioSessionRouteChangeReasonKey] as? UInt ?? 0
        switch AVAudioSession.RouteChangeReason(rawValue: raw) {
        case .some(.newDeviceAvailable), .some(.oldDeviceUnavailable): restartSoon("another output")
        default: if engine != nil && stale { restartSoon("route change \(raw)") }
        }
    }

    private func interruption(_ n: Notification) {
        let raw = n.userInfo?[AVAudioSessionInterruptionTypeKey] as? UInt ?? 0
        if AVAudioSession.InterruptionType(rawValue: raw) == .began {
            interrupted = true
            pendingRestart?.cancel(); pendingRestart = nil
            log.notice("interrupted")
        } else {
            interrupted = false
            restartSoon("the interruption ended")
        }
    }

    /// Playing goes on in the background; silence doesn't need to.
    private func background() {
        active = false
        guard !playing, engine != nil else { return }
        teardown()
        try? session.setActive(false, options: .notifyOthersOnDeactivation)
    }

    private func foreground() {
        active = true
        interrupted = false                                // (an interruption's end isn't always announced)
        if wanted && (engine == nil || stale || askedFrames != Prefs.ioFrames) { restartSoon("foreground") }
    }

    /// Once a second: the latency (a Bluetooth output's settles late), and an engine that should run and doesn't.
    private func tick() {
        guard wanted, !interrupted, playing || active else { return }
        if engine == nil || stale {
            if pendingRestart == nil { restartSoon("not running") }
            return
        }
        let l = session.outputLatency
        if abs(l - outputLatency) > 0.0005 {
            outputLatency = l
            logStatus("latency")
            onStatus?(status())
        }
    }

    // MARK: the scope

    private var pollBuffer = [UInt8](repeating: 0, count: Int(skr_host_poll_size(8)))
    func poll() -> Data {
        let size = UInt32(pollBuffer.count)
        let n = skr_host_poll(host, outputLatency, &pollBuffer, size)
        return Data(pollBuffer[0..<Int(n)])
    }

    func capture() -> Data {
        var n: UInt32 = 0, sr: Float = 0
        guard let p = skr_host_cap_get(host, &n, &sr) else { return Data() }
        var d = Data(capacity: 16 + Int(n) * 8)
        withUnsafeBytes(of: Double(sr)) { d.append(contentsOf: $0) }
        withUnsafeBytes(of: (n, UInt32(0))) { d.append(contentsOf: $0) }
        d.append(UnsafeBufferPointer(start: p, count: Int(n) * 2))
        skr_host_cap_free(host)
        return d
    }

    // MARK: the debug view and the log

    func status() -> [String: Any] {
        ["rate": rate, "ioMs": session.ioBufferDuration * 1000, "outMs": outputLatency * 1000, "running": engine?.isRunning ?? false]
    }

    func stats() -> [String: Any] {
        var s = skr_host_stats()
        skr_host_get_stats(host, &s)
        return status().merging([
            "hwRate": hwRate, "ioFrames": s.io_frames, "leadMs": s.lead_ms, "loadMax": s.load_max, "late": s.late,
            "gaps": s.gaps, "dropped": s.dropped, "restarts": max(0, restarts), "route": route,
        ]) { a, _ in a }
    }

    private var route: String { session.currentRoute.outputs.map(\.portName).joined(separator: " + ") }

    private func logStatus(_ why: String) {
        log.notice("""
            \(why, privacy: .public): \(self.route, privacy: .public), output \(self.hwRate) Hz, engine \(self.rate) Hz, \
            IO buffer \(self.session.ioBufferDuration * 1000) ms (asked \(self.askedFrames) frames), output latency \(self.outputLatency * 1000) ms
            """)
    }

    /// Every 10 s while the debug view is on (it asks once a second).
    func logStats(margin: Double) {
        ticks += 1
        guard ticks % 10 == 0 else { return }
        logStatus("running")
        log.notice("scope batches at least \(margin) ms ahead")
    }
}
