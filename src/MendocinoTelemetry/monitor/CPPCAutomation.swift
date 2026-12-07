import Foundation
import Darwin
import IOKit

// Main-queue state only. No timer or hardware path of its own.
final class CPPCAutomation {
    private let directory = "/Library/PrivilegedHelperTools/com.hkvm.mendocino-telemetry"
    private let state = serviceDirectory.appendingPathComponent("cppc-boot-state.json")
    private var finished = false
    private let started = ProcessInfo.processInfo.systemUptime

    private func trusted(_ path: String, directory: Bool) -> Bool {
        var s = stat()
        return lstat(path, &s) == 0 && s.st_uid == 0 && (s.st_mode & 0o022) == 0 &&
            (s.st_mode & S_IFMT) == (directory ? S_IFDIR : S_IFREG)
    }
    private func record(_ status: String) -> Bool {
        guard let boot = bootTime() else { return false }
        do {
            let data = try JSONSerialization.data(withJSONObject: ["boot": boot, "status": status])
            try data.write(to: state, options: .atomic)
            return chmod(state.path, 0o600) == 0
        } catch { return false }
    }
    func preventAfterSleep() {
        // Persist even when opt-in is absent, so enabling/restarting later in
        // this same boot cannot initialize CPPC after an observed sleep.
        finished = true
        _ = record("sleep-observed-no-automatic-resume")
    }
    func advance(at now: TimeInterval,
                 launch: (_ completion: @escaping (Int32, Data) -> Void) -> Void,
                 log: @escaping (String) -> Void) -> Bool {
        if finished { return false }
        guard trusted("/Library/PrivilegedHelperTools", directory: true),
              trusted(directory, directory: true),
              trusted(directory + "/enable-cppc-auto", directory: false) else { return false }
        guard let boot = bootTime() else { finished = true; log("CPPC auto: boot identity unavailable"); return false }
        if FileManager.default.fileExists(atPath: state.path) {
            guard trusted(state.path, directory: false),
                  let data = try? Data(contentsOf: state),
                  let value = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
                  let previousBoot = value["boot"] as? Double else {
                finished = true; log("CPPC auto: invalid latch; writes blocked"); return false
            }
            if previousBoot == boot {
                finished = true; log("CPPC auto: boot latch exists; no retry"); return false
            }
        }
        let provider = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("MendocinoPowerManagement"))
        guard provider != 0 else {
            if now - started > 120 {
                finished = true; _ = record("provider-unavailable")
                log("CPPC auto: provider unavailable after 120 s; no attempt")
            }
            return false
        }
        IOObjectRelease(provider)
        guard trusted(directory + "/mendocino-pmctl", directory: false) else {
            finished = true; _ = record("untrusted-client"); log("CPPC auto: client permissions invalid"); return false
        }
        // Latch BEFORE starting the child. Crash/timeout/service restart can
        // never lead to an automatic retry in this boot.
        finished = true
        guard record("attempt-started-uncertain-until-completion") else {
            log("CPPC auto: cannot persist latch; no child launched"); return false
        }
        log("CPPC auto: one boot attempt; protocol v2 query before any write")
        launch { status, data in
            let output = String(data: data, encoding: .utf8) ?? ""
            let result = status == 0 ? "completed" : "failed-or-uncertain-no-retry"
            _ = self.record(result)
            log("CPPC auto: " + result + " " + String(output.prefix(2048)))
        }
        return true
    }
}

