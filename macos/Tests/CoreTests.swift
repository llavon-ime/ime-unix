import Foundation
import Dispatch
import LlavonIME

// Records what the engine commits and renders; runs on the test thread.
final class RecordingHost: EngineHost {
    var commits: [String] = []
    var redraws = 0
    var surrounding: (text: [UInt16], cursor: Int, anchor: Int)?

    func insertCommit(_ text: String) { commits.append(text) }
    func refreshUI() { redraws += 1 }
    func surroundingSample() -> (text: [UInt16], cursor: Int, anchor: Int)? { surrounding }
}

// Queues engine callbacks so they run on the thread that owns the core,
// mirroring how the macOS app hops to the main queue.
final class PumpQueue {
    private let lock = NSLock()
    private var jobs: [() -> Void] = []

    func post(_ work: @escaping () -> Void) {
        lock.lock()
        jobs.append(work)
        lock.unlock()
    }

    func pumpUntilIdle(idleMilliseconds: Int = 200, maximumMilliseconds: Int = 3000) {
        let maximumDeadline = Date().addingTimeInterval(Double(maximumMilliseconds) / 1000)
        var idleSince = Date()
        while Date() < maximumDeadline {
            lock.lock()
            let job = jobs.isEmpty ? nil : jobs.removeFirst()
            lock.unlock()
            if let job {
                job()
                idleSince = Date()
            } else {
                if Date().timeIntervalSince(idleSince) >= Double(idleMilliseconds) / 1000 { return }
                Thread.sleep(forTimeInterval: 0.01)
            }
        }
    }
}

@main
struct CoreTests {
    static func main() {
        guard let tablePath = ProcessInfo.processInfo.environment["LLAVON_IME_TABLE_PATH"] else {
            FileHandle.standardError.write("set LLAVON_IME_TABLE_PATH\n".data(using: .utf8)!)
            exit(2)
        }

        // Keep model-enabled fallback checks isolated from the installed IME.
        let runtime = FileManager.default.temporaryDirectory
            .appendingPathComponent("llavon-ime-swift-tests-\(ProcessInfo.processInfo.processIdentifier)")
        try! FileManager.default.createDirectory(at: runtime, withIntermediateDirectories: true)
        setenv("XDG_RUNTIME_DIR", runtime.path, 1)
        defer { try? FileManager.default.removeItem(at: runtime) }

        let overridesPath = "/tmp/llavon-ime-core-tests-\(ProcessInfo.processInfo.processIdentifier).txt"
        let queue = PumpQueue()
        let core = EngineCore()
        core.setPostToMain { work in queue.post(work) }
        core.start(options: EngineStartOptions(tablePath: tablePath,
                                               phraseOverridesPath: overridesPath,
                                               servicePath: "/tmp/llavon-ime-no-service",
                                               modelPath: nil,
                                               tablesDir: nil,
                                               autoStartService: false,
                                               enableAccessibility: false))

        let host = RecordingHost()
        let context = core.allocateContext()
        core.attach(context, host: host)

        // Physical Shift transitions can distinguish a tap from both keys
        // being held, even while AppKit's combined Shift flag stays set.
        precondition(KeyTranslation.symbol(keyCode: 0x38, charactersIgnoringModifiers: nil) == 0xffe1)
        precondition(KeyTranslation.symbol(keyCode: 0x3c, charactersIgnoringModifiers: nil) == 0xffe2)
        precondition(!KeyTranslation.modifierIsRelease(keyCode: 0x38, flags: 0x02, shift: true))
        precondition(KeyTranslation.modifierIsRelease(keyCode: 0x38, flags: 0x04, shift: true))
        precondition(KeyTranslation.modifierIsRelease(keyCode: 0x3c, flags: 0, shift: false))

        // Releases reach the engine and are never consumed.
        let releaseHandled = core.sendKey(context, keyCode: 0, charactersIgnoringModifiers: "a",
                                          modifiers: KeyModifiers(), capsLock: false, isRelease: true)
        precondition(!releaseHandled, "release events must not be consumed")

        // Bopomofo composition commits through the host on Return.
        precondition(!core.hasPendingComposition)
        type(core, context, "su")
        precondition(core.hasPendingComposition, "an unfinished reading must block update termination")
        for _ in 0..<3 { _ = core.hasPendingComposition }
        precondition(host.commits.isEmpty, "update readiness must not commit the reading")
        _ = core.sendKey(context, keyCode: 0x35, charactersIgnoringModifiers: "\u{1b}",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        precondition(!core.hasPendingComposition)
        type(core, context, "su3")
        queue.pumpUntilIdle()
        let returnHandled = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        precondition(returnHandled, "Return must be consumed")
        precondition(host.commits == ["你"], "expected 你, got \(host.commits)")
        precondition(!core.hasPendingComposition)

        // The second client is empty, but the first still owns pending text.
        let otherHost = RecordingHost()
        let other = core.allocateContext()
        core.attach(other, host: otherHost)
        type(core, context, "su")
        type(core, other, "su3")
        _ = core.sendKey(other, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        precondition(core.hasPendingComposition, "all attached clients must be inspected")
        precondition(host.commits == ["你"])
        _ = core.sendKey(context, keyCode: 0x35, charactersIgnoringModifiers: "\u{1b}",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        // The other client's Return waits for the unavailable backend's reply.
        queue.pumpUntilIdle()
        precondition(otherHost.commits == ["你"])
        precondition(!core.hasPendingComposition)
        core.detach(other)

        // Down opens the candidate list with the engine's render state.
        type(core, context, "su3")
        queue.pumpUntilIdle()
        _ = core.sendKey(context, keyCode: 0x7d, charactersIgnoringModifiers: nil,
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        guard let snapshot = core.snapshot(context) else {
            fatalError("expected a render snapshot")
        }
        precondition(snapshot.hasCandidates && !snapshot.candidates.isEmpty, "expected candidates")
        precondition(snapshot.target == RenderTargetC.candidates, "expected the candidate target")
        precondition(!snapshot.selectionKeys.isEmpty, "expected selection keys")
        precondition(!snapshot.preedit.isEmpty, "expected a preedit")

        // The formal service-management ABI leaves frontend contexts and
        // composition alive; Swift has no knowledge of the socket wire format.
        let commitsBeforeRestart = host.commits
        precondition(core.restartPredictionService())
        queue.pumpUntilIdle()
        precondition(core.snapshot(context)?.preedit.map { $0.text } == snapshot.preedit.map { $0.text })
        precondition(host.commits == commitsBeforeRestart)
        precondition(core.hasPendingComposition)

        // Marking mode renders the tooltip, the hint target and underlines.
        _ = core.sendKey(context, keyCode: 0x35, charactersIgnoringModifiers: "\u{1b}",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        type(core, context, "su3cl3")
        queue.pumpUntilIdle()
        var shift = KeyModifiers()
        shift.shift = true
        for _ in 0..<2 {
            _ = core.sendKey(context, keyCode: 0x7b, charactersIgnoringModifiers: nil,
                             modifiers: shift, capsLock: false, isRelease: false)
        }
        guard let marking = core.snapshot(context) else {
            fatalError("expected a marking snapshot")
        }
        precondition(marking.target == RenderTargetC.markingHint, "expected the marking hint target")
        precondition(!marking.auxUp.isEmpty, "expected the marking tooltip")
        precondition(marking.preedit.contains { $0.underlined }, "expected an underlined segment")

        // The surrounding-text callback path is exercised for a prediction.
        host.surrounding = (Array("history".utf16), 7, 7)
        type(core, context, "su3")
        queue.pumpUntilIdle()
        precondition(host.redraws > 0, "expected the engine to redraw")

        core.detach(context)
        core.stop()
        try? FileManager.default.removeItem(atPath: overridesPath)

        Self.testEngineConfig()
        Self.testKeyboardLayouts(tablePath: tablePath)
        Self.testCandidateSelection(tablePath: tablePath)
        Self.testSmartEditing(tablePath: tablePath)
        Self.testSmartCursorInsertion(tablePath: tablePath)
        Self.testSmartLocalErrors(tablePath: tablePath)
        Self.testSmartReportedBoundaries(tablePath: tablePath)
        Self.testCandidatePageWindow()
        Self.testKeyNormalization()
        print("core tests passed")
    }

    private static func testKeyboardLayouts(tablePath: String) {
        let layouts = [("standard", "su3cl3"), ("hsu", "nefhwf"), ("ibm", "7a,-;,"),
                       ("et", "ne3hz3"), ("ginyieh", "d-avla"), ("et26", "nejhzj"),
                       ("dachen_cp26", "surclr")]
        for (layout, keys) in layouts {
            for smart in [false, true] {
                let queue = PumpQueue()
                let core = EngineCore()
                core.setPostToMain { queue.post($0) }
                let json = #"{"keyboard_layout":"\#(layout)","smart_english":\#(smart)}"#
                core.start(options: EngineStartOptions(tablePath: tablePath, configJson: json,
                                                       autoStartService: false, enableAccessibility: false))
                let host = RecordingHost()
                let context = core.allocateContext()
                core.attach(context, host: host)
                precondition(ConfigJSON.object(core.configJson())?["keyboard_layout"] as? String == layout)
                type(core, context, keys + (smart ? "hello" : ""))
                let expected = smart ? "你好hello" : "你好"
                if smart {
                    _ = core.sendKey(context, keyCode: 0x7d, charactersIgnoringModifiers: nil,
                                     modifiers: KeyModifiers(), capsLock: false, isRelease: false)
                    guard let snapshot = core.snapshot(context),
                          let row = snapshot.candidates.firstIndex(of: expected) else {
                        fatalError("\(layout): mixed candidate missing")
                    }
                    precondition(snapshot.candidates.contains(keys + "hello"), "raw candidate must remain")
                    core.selectCandidate(context, index: Int32(row))
                }
                _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                                 modifiers: KeyModifiers(), capsLock: false, isRelease: false)
                queue.pumpUntilIdle()
                precondition(host.commits.last == expected, "\(layout), smart=\(smart): \(host.commits)")
                core.detach(context)
                core.stop()
                queue.pumpUntilIdle()
            }
        }
    }

    private static func testCandidateSelection(tablePath: String) {
        let queue = PumpQueue()
        let core = EngineCore()
        core.setPostToMain { queue.post($0) }
        core.start(options: EngineStartOptions(tablePath: tablePath,
            configJson: #"{"smart_english":false}"#,
            autoStartService: false, enableAccessibility: false))
        let host = RecordingHost()
        let context = core.allocateContext()
        core.attach(context, host: host)

        type(core, context, "su3")
        _ = core.sendKey(context, keyCode: 0x31, charactersIgnoringModifiers: " ",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        guard let opened = core.snapshot(context), opened.candidates.count > 2 else {
            fatalError("expected multiple candidates")
        }
        let keyboardChoice = opened.candidates[1]
        let redrawsBeforeMove = host.redraws
        precondition(core.sendKey(context, keyCode: 0x7d, charactersIgnoringModifiers: nil,
                                  modifiers: KeyModifiers(), capsLock: false, isRelease: false),
                     "Down must be consumed by the candidate list")
        precondition(core.snapshot(context)?.cursor == 1, "Down must move the candidate cursor")
        precondition(host.redraws > redrawsBeforeMove, "Down must redraw marked text")
        let redrawsBeforeSelection = host.redraws
        precondition(core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                                  modifiers: KeyModifiers(), capsLock: false, isRelease: false),
                     "Return must select the candidate under the cursor")
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == keyboardChoice,
                     "Return must apply the highlighted candidate")
        precondition(core.snapshot(context)?.hasCandidates == false)
        precondition(host.redraws > redrawsBeforeSelection,
                     "candidate selection must replace the client's marked text")
        _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        queue.pumpUntilIdle()
        precondition(host.commits.last == keyboardChoice,
                     "committed text must preserve the keyboard-selected candidate")

        type(core, context, "su3")
        _ = core.sendKey(context, keyCode: 0x31, charactersIgnoringModifiers: " ",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        guard let clickable = core.snapshot(context), clickable.candidates.count > 2 else {
            fatalError("expected clickable candidates")
        }
        let clickedChoice = clickable.candidates[2]
        let redrawsBeforeClick = host.redraws
        core.selectCandidate(context, index: 2)
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == clickedChoice,
                     "panel selection must apply the clicked candidate")
        precondition(host.redraws > redrawsBeforeClick,
                     "panel selection must replace the client's marked text")
        _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        queue.pumpUntilIdle()
        precondition(host.commits.last == clickedChoice,
                     "committed text must preserve the clicked candidate")

        core.detach(context)
        core.stop()
        queue.pumpUntilIdle()
    }

    private static func testSmartEditing(tablePath: String) {
        let layouts = [("standard", "su3cl3"), ("hsu", "nefhwf"), ("ibm", "7a,-;,"),
                       ("et", "ne3hz3"), ("ginyieh", "d-avla"), ("et26", "nejhzj"),
                       ("dachen_cp26", "surclr")]
        for (layout, keys) in layouts {
            let queue = PumpQueue()
            let core = EngineCore()
            core.setPostToMain { queue.post($0) }
            let json = #"{"keyboard_layout":"\#(layout)","smart_english":true}"#
            core.start(options: EngineStartOptions(tablePath: tablePath, configJson: json,
                                                   autoStartService: false, enableAccessibility: false))
            let host = RecordingHost()
            let context = core.allocateContext()
            core.attach(context, host: host)
            type(core, context, keys)
            _ = core.sendKey(context, keyCode: 0x33, charactersIgnoringModifiers: nil,
                             modifiers: KeyModifiers(), capsLock: false, isRelease: false)
            precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你", "\(layout): deletes 好")
            var shift = KeyModifiers()
            shift.shift = true
            _ = core.sendKey(context, keyCode: 0x33, charactersIgnoringModifiers: nil,
                             modifiers: shift, capsLock: false, isRelease: false)
            precondition(core.snapshot(context)?.preedit.map(\.text).joined() == String(keys.prefix(2)),
                         "\(layout): raw Shift must reach the shared engine")
            core.detach(context)
            core.stop()
            queue.pumpUntilIdle()
        }
        let queue = PumpQueue()
        let core = EngineCore()
        core.setPostToMain { queue.post($0) }
        core.start(options: EngineStartOptions(tablePath: tablePath,
                                               configJson: #"{"smart_english":true}"#,
                                               autoStartService: false, enableAccessibility: false))
        let host = RecordingHost()
        let context = core.allocateContext()
        core.attach(context, host: host)
        type(core, context, "us3") // ㄧ then ㄋ then third tone
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你")
        _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        queue.pumpUntilIdle()
        precondition(host.commits.last == "你")
        core.detach(context)
        core.stop()
        queue.pumpUntilIdle()
    }

    private static func testSmartCursorInsertion(tablePath: String) {
        let layouts = [("standard", "su3cl3"), ("hsu", "nefhwf"), ("ibm", "7a,-;,"),
                       ("et", "ne3hz3"), ("ginyieh", "d-avla"), ("et26", "nejhzj"),
                       ("dachen_cp26", "surclr")]
        for (layout, keys) in layouts {
            let queue = PumpQueue()
            let core = EngineCore()
            core.setPostToMain { queue.post($0) }
            core.start(options: EngineStartOptions(tablePath: tablePath,
                configJson: #"{"keyboard_layout":"\#(layout)","smart_english":true}"#,
                autoStartService: false, enableAccessibility: false))
            let host = RecordingHost()
            let context = core.allocateContext()
            core.attach(context, host: host)
            type(core, context, keys)
            _ = core.sendKey(context, keyCode: 0x7b, charactersIgnoringModifiers: nil,
                             modifiers: KeyModifiers(), capsLock: false, isRelease: false)
            type(core, context, "hello" + keys)
            precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你hello你好好",
                         "\(layout): insertion must precede the settled suffix")
            precondition(core.snapshot(context)?.caret == 8)
            precondition(host.commits.isEmpty)
            _ = core.sendKey(context, keyCode: 0x7c, charactersIgnoringModifiers: nil,
                             modifiers: KeyModifiers(), capsLock: false, isRelease: false)
            precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你hello你好好")
            precondition(core.snapshot(context)?.caret == 9)
            _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                             modifiers: KeyModifiers(), capsLock: false, isRelease: false)
            queue.pumpUntilIdle()
            precondition(host.commits.last == "你hello你好好")
            type(core, context, keys)
            var shift = KeyModifiers()
            shift.shift = true
            _ = core.sendKey(context, keyCode: 0x7b, charactersIgnoringModifiers: nil,
                             modifiers: shift, capsLock: false, isRelease: false)
            type(core, context, keys)
            precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你你好好")
            precondition(core.snapshot(context)?.preedit.allSatisfy { !$0.underlined } == true,
                         "\(layout): typing cancels the mark without returning to its anchor")
            var control = KeyModifiers()
            control.control = true
            _ = core.sendKey(context, keyCode: 0x2b, charactersIgnoringModifiers: ",",
                             modifiers: control, capsLock: false, isRelease: false)
            precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你你好，好")
            _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                             modifiers: KeyModifiers(), capsLock: false, isRelease: false)
            queue.pumpUntilIdle()
            precondition(host.commits.last == "你你好，好")

            type(core, context, keys)
            let edgeText = core.snapshot(context)?.preedit.map(\.text).joined()
            for _ in 0..<3 {
                let redraws = host.redraws
                let handled = core.sendKey(context, keyCode: 0x7b, charactersIgnoringModifiers: nil,
                                           modifiers: KeyModifiers(), capsLock: false, isRelease: false)
                precondition(handled, "\(layout): Left must stay handled at the preedit boundary")
                precondition(host.redraws > redraws, "\(layout): Left must reassert marked text")
                precondition(core.snapshot(context)?.preedit.map(\.text).joined() == edgeText)
            }
            for _ in 0..<3 {
                let redraws = host.redraws
                let handled = core.sendKey(context, keyCode: 0x7c, charactersIgnoringModifiers: nil,
                                           modifiers: KeyModifiers(), capsLock: false, isRelease: false)
                precondition(handled, "\(layout): Right must stay handled at the preedit boundary")
                precondition(host.redraws > redraws, "\(layout): Right must reassert marked text")
                precondition(core.snapshot(context)?.preedit.map(\.text).joined() == edgeText)
            }
            _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                             modifiers: KeyModifiers(), capsLock: false, isRelease: false)
            queue.pumpUntilIdle()
            precondition(host.commits.last == "你好")
            core.detach(context)
            core.stop()
            queue.pumpUntilIdle()
        }
    }

    private static func testSmartLocalErrors(tablePath: String) {
        let layouts = [("standard", "su3cl3", "sss"), ("hsu", "nefhwf", "nnn"),
                       ("ibm", "7a,-;,", "777"), ("et", "ne3hz3", "nnn"),
                       ("ginyieh", "d-avla", "ddd"), ("et26", "nejhzj", "nnn"),
                       ("dachen_cp26", "surclr", "sss")]
        for (layout, keys, broken) in layouts {
            let queue = PumpQueue()
            let core = EngineCore()
            core.setPostToMain { queue.post($0) }
            let json = #"{"keyboard_layout":"\#(layout)","smart_english":true}"#
            core.start(options: EngineStartOptions(tablePath: tablePath, configJson: json,
                                                   autoStartService: false, enableAccessibility: false))
            let host = RecordingHost()
            let context = core.allocateContext()
            core.attach(context, host: host)
            type(core, context, keys + broken)
            precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你好" + broken,
                         "\(layout): malformed syllable must stay local")
            for _ in broken {
                _ = core.sendKey(context, keyCode: 0x33, charactersIgnoringModifiers: nil,
                                 modifiers: KeyModifiers(), capsLock: false, isRelease: false)
            }
            precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你好",
                         "\(layout): deleting wrong keys preserves Chinese")
            _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                             modifiers: KeyModifiers(), capsLock: false, isRelease: false)
            queue.pumpUntilIdle()
            precondition(host.commits.last == "你好")
            if layout != "dachen_cp26" {
                let longError = String(repeating: String(broken.first!), count: 24)
                type(core, context, keys + longError)
                precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你好" + longError,
                             "\(layout): long local error must not erase Chinese")
                for _ in longError {
                    _ = core.sendKey(context, keyCode: 0x33, charactersIgnoringModifiers: nil,
                                     modifiers: KeyModifiers(), capsLock: false, isRelease: false)
                }
                precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你好")
                _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                                 modifiers: KeyModifiers(), capsLock: false, isRelease: false)
                queue.pumpUntilIdle()
                precondition(host.commits.last == "你好")
            }
            core.detach(context)
            core.stop()
            queue.pumpUntilIdle()
        }
    }

    private static func testSmartReportedBoundaries(tablePath: String) {
        let queue = PumpQueue()
        let core = EngineCore()
        core.setPostToMain { queue.post($0) }
        core.start(options: EngineStartOptions(tablePath: tablePath,
            configJson: #"{"smart_english":true,"shift_letter_keys":"directly_put_to_buffer"}"#,
            autoStartService: false, enableAccessibility: false))
        let host = RecordingHost()
        let context = core.allocateContext()
        core.attach(context, host: host)
        type(core, context, "xu/4j94vu04y94appao6u.3wj61ul ")
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "另外現在app沒有圖標")
        type(core, context, "o4")
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "另外現在app沒有圖標欸")
        _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        queue.pumpUntilIdle()
        precondition(host.commits.last == "另外現在app沒有圖標欸")
        type(core, context, "o4]")
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "欸」")
        _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        queue.pumpUntilIdle()
        precondition(host.commits.last == "欸」")
        type(core, context, "j g n0 ")
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "巫師三")
        _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        queue.pumpUntilIdle()
        precondition(host.commits.last == "巫師三")
        type(core, context, "j g ")
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "j g ")
        _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        queue.pumpUntilIdle()
        precondition(host.commits.last == "j g ")
        precondition(core.reloadConfigJson(#"{"keyboard_layout":"ibm","smart_english":true,"shift_letter_keys":"directly_put_to_buffer"}"#))
        type(core, context, ".")
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == ".")
        _ = core.sendKey(context, keyCode: 0x33, charactersIgnoringModifiers: nil,
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        precondition(core.snapshot(context)?.compositionEmpty == true)
        // Shift/direct-to-buffer retains its existing lowercase contract.
        type(core, context, "README.md")
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "readme.md")
        _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        queue.pumpUntilIdle()
        precondition(host.commits.last == "readme.md")
        type(core, context, "7a,")
        precondition(core.snapshot(context)?.preedit.map(\.text).joined() == "你")
        _ = core.sendKey(context, keyCode: 0x24, charactersIgnoringModifiers: "\r",
                         modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        queue.pumpUntilIdle()
        precondition(host.commits.last == "你")
        core.detach(context)
        core.stop()
        queue.pumpUntilIdle()
    }

    private static func testCandidatePageWindow() {
        func window(_ count: Int, _ page: Int, _ size: Int, _ cursor: Int,
                    maxRows: Int = CandidatePageWindow.defaultMaxVisibleRows) -> CandidatePageWindow {
            CandidatePageWindow.compute(candidateCount: count, page: page, pageSize: size,
                                        cursor: cursor, maxVisibleRows: maxRows)
        }
        func expect(_ actual: CandidatePageWindow, _ start: Int, _ end: Int, _ label: String) {
            precondition(actual == CandidatePageWindow(start: start, end: end),
                         "\(label): expected \(start)..<\(end), got \(actual.start)..<\(actual.end)")
        }

        // A syllable with 132 homophones must never draw more than one page.
        expect(window(132, 0, 10, 0), 0, 10, "first page")
        expect(window(132, 5, 10, 2), 50, 60, "middle page")
        expect(window(132, 13, 10, 1), 130, 132, "partial last page")
        expect(window(1, 0, 10, 0), 0, 1, "single candidate")
        expect(window(0, 0, 10, 0), 0, 0, "empty list")

        // Tab-expanded pages report the full count as the page size; the window
        // follows the cursor instead of growing to 132 rows.
        expect(window(132, 0, 132, 0), 0, 10, "expanded at the top")
        expect(window(132, 0, 132, 60), 55, 65, "expanded around the cursor")
        expect(window(132, 0, 132, 131), 122, 132, "expanded at the bottom")

        // A page configured taller than the panel keeps the cursor visible.
        expect(window(40, 0, 15, 14), 5, 15, "oversized page bottom")
        expect(window(40, 0, 15, 0), 0, 10, "oversized page top")
    }

    // The AppKit adapter must hand the engine the same key shape fcitx5's
    // AppKit shapes are resolved into the state-only shape the engine expects;
    // see KeyTranslation.normalized and the engine's normalize_key.
    private static func testKeyNormalization() {
        var shift = KeyModifiers()
        shift.shift = true
        var caps = KeyModifiers()
        caps.capsLock = true
        var capsShift = KeyModifiers()
        capsShift.capsLock = true
        capsShift.shift = true
        var ctrlShift = KeyModifiers()
        ctrlShift.control = true
        ctrlShift.shift = true

        // Letters: the adapter resolves CapsLock (which the engine cannot see
        // in the keysym) and folds Shift so the case carries the intent.
        var translated = KeyTranslation.normalized(sym: 0x61, modifiers: shift) // a
        precondition(translated.sym == 0x41 && !translated.modifiers.shift, "shift+a")
        translated = KeyTranslation.normalized(sym: 0x61, modifiers: caps) // a
        precondition(translated.sym == 0x41 && translated.modifiers.capsLock, "caps+a")
        translated = KeyTranslation.normalized(sym: 0x41, modifiers: capsShift) // A
        precondition(translated.sym == 0x61 && !translated.modifiers.shift, "caps+shift+a")

        // Everything else keeps Shift in the state; the engine folds it, so the
        // macOS and fcitx5 shapes agree. AppKit reports either the shifted or
        // the base keysym depending on the key, and both must work.
        for sym: UInt32 in [0x32, 0x40, 0x2f, 0x3f, 0x2c, 0x3c, 0x60, 0x7e,
                            0xff08, 0xff1b, 0xffff, 0xff8d, 0xffbd, 0xffb1,
                            0x20, 0xff0d, 0xff09, 0xff51, 0xff50, 0xff57, 0xff63] {
            let kept = KeyTranslation.normalized(sym: sym, modifiers: shift)
            precondition(kept.sym == sym && kept.modifiers.shift, "keeps Shift: \(sym)")
        }

        // Ctrl+Shift+letter stays a shortcut: the case folds, the state stays.
        translated = KeyTranslation.normalized(sym: 0x61, modifiers: ctrlShift)
        precondition(translated.sym == 0x41 && translated.modifiers.shift, "ctrl+shift+a")
    }

    // The host consumes validated runtime JSON; the shared app owns the schema.
    private static func testEngineConfig() {
        let core = EngineCore()
        core.start(options: EngineStartOptions(tablePath: ProcessInfo.processInfo.environment["LLAVON_IME_TABLE_PATH"], configJson: #"{"candidate_page_size":7,"candidate_layout":"vertical","smart_english":true}"#, autoStartService: false, enableAccessibility: false))
        defer { core.stop() }
        precondition(ConfigJSON.object(core.configJson())?["candidate_page_size"] as? Int == 7)
        precondition(core.reloadConfigJson(#"{"candidate_page_size":4,"selection_keys":"asdfghjkl"}"#))
        precondition(ConfigJSON.object(core.configJson())?["candidate_page_size"] as? Int == 4)
        precondition(ConfigJSON.object(core.configJson())?["selection_keys"] as? String == "asdfghjkl")

        // The app mirrors the fcitx5 addon by keeping the effective model path
        // in the config JSON: missing/empty gets filled, an existing path wins.
        guard let filled = ConfigJSON.fillingModelPath(nil, with: "/tmp/filled.gguf"),
              let filledData = filled.data(using: .utf8),
              let filledObject = try? JSONSerialization.jsonObject(with: filledData) as? [String: Any] else {
            fatalError("expected a filled config JSON")
        }
        precondition(filledObject["model_path"] as? String == "/tmp/filled.gguf", "expected model_path to be filled")
        precondition(ConfigJSON.fillingModelPath(#"{"model_path":"/keep.gguf"}"#, with: "/new.gguf")
                     == #"{"model_path":"/keep.gguf"}"#, "expected an existing model path to win")
        let replaced = ConfigJSON.fillingModelPath(#"{"model_path":""}"#, with: "/new.gguf")
        precondition(replaced?.contains("/new.gguf") == true, "expected an empty model path to be replaced")
        precondition(ConfigJSON.fillingModelPath(#"{"model_path":""}"#, with: nil)
                     == #"{"model_path":""}"#, "expected no path to leave the config alone")

        let mlxActive = EngineCore.formatInferenceStatus([
            "connected": true, "model_loaded": true, "configured_provider": "auto",
            "active_provider": "mlx", "active_backend": "Metal", "active_device": "Apple M4",
        ])
        precondition(mlxActive == "MLX（Metal — Apple M4）", "unexpected MLX status: \(mlxActive)")
        let mlxFallback = EngineCore.formatInferenceStatus([
            "connected": true, "model_loaded": true, "configured_provider": "auto",
            "active_provider": "llama_cpp", "active_backend": "Metal", "active_device": "Apple M4",
            "fallback_reason": "Failed to load the default metallib",
        ])
        precondition(mlxFallback.contains("llama.cpp") && mlxFallback.contains("已從 MLX 回退"),
                     "unexpected fallback status: \(mlxFallback)")
        let failed = EngineCore.formatInferenceStatus([
            "connected": false, "model_loaded": false, "configured_provider": "mlx",
            "configured_device": "gpu", "last_error": "Failed to load",
        ])
        precondition(failed.contains("載入失敗") && failed.contains("Failed to load"),
                     "unexpected failed status: \(failed)")
        precondition(core.inferenceStatusSummary().contains("尚未啟動"))
    }

    private static func type(_ core: EngineCore, _ context: UInt64, _ text: String) {
        for scalar in text.unicodeScalars {
            _ = core.sendKey(context, keyCode: 0, charactersIgnoringModifiers: String(scalar),
                             modifiers: KeyModifiers(), capsLock: false, isRelease: false)
        }
    }
}
