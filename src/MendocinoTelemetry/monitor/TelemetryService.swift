import Foundation
import Darwin
import IOKit
import IOKit.pwr_mgt
import OSLog

let serviceDirectory = URL(fileURLWithPath: "/private/var/run/com.hkvm.mendocino-telemetry", isDirectory: true)
let serviceCache = serviceDirectory.appendingPathComponent("cpu-frequency.json")
private let binDirectory = URL(fileURLWithPath: "/Library/PrivilegedHelperTools/com.hkvm.mendocino-telemetry", isDirectory: true)

func bootTime() -> TimeInterval? {
    var stamp = timeval()
    var size = MemoryLayout<timeval>.size
    guard sysctlbyname("kern.boottime", &stamp, &size, nil, 0) == 0, size == MemoryLayout<timeval>.size else { return nil }
    return Double(stamp.tv_sec) + Double(stamp.tv_usec) / 1_000_000
}

private let serviceLogger = Logger(subsystem: "com.hkvm.mendocino-telemetry", category: "service")
private func logService(_ message: String) {
    serviceLogger.notice("\(message, privacy: .public)")
}
private func warnService(_ message: String) {
    serviceLogger.warning("\(message, privacy: .public)")
}

private let aperfDisableMarker = serviceDirectory.appendingPathComponent("disable-aperf")
private let highTctlMilliC = 80_000  // Advisory threshold based on the user's observed 76–80 °C range.
private let clearHighTctlMilliC = 78_000
private let highTctlHold: TimeInterval = 60
private let sensorStartupGrace: TimeInterval = 45
private let sensorLossGrace: TimeInterval = 15
private let warningRepeat: TimeInterval = 600
private let lossWarningRepeat: TimeInterval = 300
private let tctlLogInterval: TimeInterval = 60

private enum ChildPurpose { case cpu, smc, cppc }

private func thermalCommand(_ command: String) -> Bool {
    var bytes = Array(command.utf8)
    let count = bytes.count
    return sysctlbyname("debug.rmb_tctl", nil, nil, &bytes, count) == 0
}

// All state, including child completion and power notifications, runs on the main queue.
final class TelemetryService {
    private let cppcAutomation = CPPCAutomation()
    private var timer: DispatchSourceTimer?
    private var signals: [DispatchSourceSignal] = []
    private var powerConnection: io_connect_t = 0
    private var powerPort: IONotificationPortRef?
    private var powerNotifier: io_object_t = 0
    private var awake = true
    private var generation: UInt64 = 0
    private var nextCPU: TimeInterval = 0
    private var nextSMC: TimeInterval = 0
    private var thermalStarted = false
    private var smcDone = false
    private var aperfPaused = false
    private var childPurpose: ChildPurpose?
    private var serviceStartedAt = ProcessInfo.processInfo.systemUptime
    private var lastValidTctlAt: TimeInterval?
    private var sensorLossActive = false
    private var lastSensorLossWarningAt: TimeInterval = 0
    private var highTctlSince: TimeInterval?
    private var lastHighTctlWarningAt: TimeInterval = 0
    private var lastTctlLogAt: TimeInterval = -.infinity
    private var lastLoggedTctlMilliC: Int?
    private var child: Process?
    private var childDeadline: TimeInterval = 0
    private var childTimedOut = false
    private var cpuUnavailable = false

    func run() -> Never {
        guard geteuid() == 0 else {
            logService("el servicio requiere launchd del sistema")
            exit(1)
        }
        umask(0o022)
        if mkdir(serviceDirectory.path, 0o755) != 0 && errno != EEXIST {
            logService("no se pudo crear el directorio de caché")
            exit(1)
        }
        var info = stat()
        guard lstat(serviceDirectory.path, &info) == 0, (info.st_mode & S_IFMT) == S_IFDIR,
              info.st_uid == 0, (info.st_mode & 0o022) == 0 else {
            logService("el directorio de caché no es de root o permite escritura externa")
            exit(1)
        }
        invalidateCPU()

        powerConnection = IORegisterForSystemPower(Unmanaged.passUnretained(self).toOpaque(), &powerPort, {
            context, _, message, argument in
            guard let context else { return }
            Unmanaged<TelemetryService>.fromOpaque(context).takeUnretainedValue()
                .powerEvent(message, token: argument.map { Int(bitPattern: $0) } ?? 0)
        }, &powerNotifier)
        guard powerConnection != 0, let powerPort else {
            logService("no se pudo registrar la notificación de energía")
            exit(1)
        }
        IONotificationPortSetDispatchQueue(powerPort, .main)

        for number in [SIGTERM, SIGINT] {
            signal(number, SIG_IGN)
            let source = DispatchSource.makeSignalSource(signal: number, queue: .main)
            source.setEventHandler { self.shutdown() }
            signals.append(source)
            source.resume()
        }
        let timer = DispatchSource.makeTimerSource(queue: .main)
        timer.schedule(deadline: .now(), repeating: .seconds(5), leeway: .milliseconds(400))
        timer.setEventHandler { self.tick() }
        self.timer = timer
        timer.resume()
        dispatchMain()
    }

    private func invalidateCPU() {
        _ = unlink(serviceCache.path)
    }

    private func powerEvent(_ message: UInt32, token: Int) {
        switch message {
        case UInt32(MendocinoCanSystemSleep):
            IOAllowPowerChange(powerConnection, token)
        case UInt32(MendocinoSystemWillSleep):
            cppcAutomation.preventAfterSleep()
            awake = false
            generation &+= 1
            invalidateCPU()
            if let child, child.isRunning { child.terminate() }
            if thermalStarted {
                _ = thermalCommand("stop")
                thermalStarted = false
            }
            lastValidTctlAt = nil
            highTctlSince = nil
            sensorLossActive = false
            logService("reposo: cachés APERF/Tctl invalidadas; muestreo térmico detenido")
            IOAllowPowerChange(powerConnection, token)
        case UInt32(MendocinoSystemHasPoweredOn):
            awake = true
            nextCPU = 0
            nextSMC = 0
            thermalStarted = false
            serviceStartedAt = ProcessInfo.processInfo.systemUptime
            lastValidTctlAt = nil
            sensorLossActive = false
            highTctlSince = nil
            logService("reanudación: esperando hooks y caché Tctl válida antes de reanudar")
        default:
            break
        }
    }

    private func shutdown() -> Never {
        timer?.cancel()
        generation &+= 1
        if let child, child.isRunning { child.terminate() }
        invalidateCPU()
        if thermalStarted { _ = thermalCommand("stop") }
        IODeregisterForSystemPower(&powerNotifier)
        IOServiceClose(powerConnection)
        if let powerPort { IONotificationPortDestroy(powerPort) }
        exit(0)
    }

    private func tick() {
        guard awake else { return }
        let now = ProcessInfo.processInfo.systemUptime
        updateAperfGate(at: now)
        let thermal = thermalFields()
        monitorThermal(thermal, at: now)
        if let child {
            if now >= childDeadline && !childTimedOut {
                childTimedOut = true
                child.terminate()
            }
            return
        }

        if cppcAutomation.advance(at: now, launch: { completion in
            self.runChild("mendocino-pmctl", ["--cppc-auto"], purpose: .cppc, at: now, completion: completion)
        }, log: logService) { return }

        if (!thermalStarted || (!smcDone && now >= nextSMC)) && advanceThermal(thermal, at: now) { return }

        guard !aperfPaused, now >= nextCPU else { return }
        nextCPU = now + 15
        let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("MendocinoTelemetry"))
        guard service != 0 else { return }
        IOObjectRelease(service)
        logService("captura APERF automática iniciada; intervalo objetivo 15 s")
        runChild("mendocino-telemetry", ["--all-cpus", "--json"], purpose: .cpu, at: now) { status, data in
            do {
                let sample = try validated(data, now: Date().timeIntervalSince1970)
                // Exit 1 can describe useful partial coverage. Interrupted/empty captures cannot.
                guard (status == 0 || status == 1), !sample.interrupted, sample.covered > 0,
                      let boot = bootTime(), sample.captured_at_unix_s >= boot else { throw CacheError.malformed }
                try data.write(to: serviceCache, options: .atomic)
                self.cpuUnavailable = false
                logService(String(format: "captura APERF completa: cobertura %d/8, consultas %d, duración %.3f s",
                                   sample.covered, sample.queries ?? 0, sample.elapsed_s ?? 0))
            } catch {
                self.invalidateCPU()
                if !self.cpuUnavailable { logService("captura APERF no disponible") }
                self.cpuUnavailable = true
            }
        }
    }

    // The kernel owns Tctl's transition gates and its 2 s cadence.
    private func advanceThermal(_ thermal: [String: String], at now: TimeInterval) -> Bool {
        if !thermalStarted && thermal["hooks"] == "0x7" {
            if thermal["state"] == "ok", thermal["valid"] == "1" {
                thermalStarted = true
                logService("caché Tctl ya válida; servicio adopta el muestreo protegido")
            } else if ["stale", "waiting-otg0"].contains(thermal["state"] ?? "") {
                thermalStarted = true
                logService("muestreo Tctl ya iniciado; esperando muestra vigente")
            } else if ["ready", "stopped"].contains(thermal["state"] ?? ""), thermalCommand("start") {
                thermalStarted = true
                logService("monitor Tctl iniciado tras verificar hooks 0x7")
            }
        }
        if smcDone { return false }
        if thermal["smc"] == "TC0E" {
            smcDone = true
            return false
        }
        guard thermalStarted, thermal["state"] == "ok", thermal["valid"] == "1",
              thermal["smc"] == "off" else { return false }
        let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSMC"))
        guard service != 0 else { return false }
        IOObjectRelease(service)
        nextSMC = now + 30
        runChild("mendocino-tctl-smc", ["--publish"], purpose: .smc, at: now) { status, _ in
            if status == 3 {
                self.smcDone = true
                logService("TC0E pertenece a otro proveedor")
            } else if status == 0 {
                logService("publicación TC0E solicitada; el estado se comprueba en el sysctl")
            }
        }
        return true
    }

    private func runChild(_ tool: String, _ arguments: [String], purpose: ChildPurpose, at start: TimeInterval,
                          completion: @escaping (Int32, Data) -> Void) {
        let process = Process()
        let pipe = Pipe()
        process.executableURL = binDirectory.appendingPathComponent(tool)
        process.arguments = arguments
        process.standardOutput = pipe
        process.standardError = FileHandle.nullDevice
        let entered = generation
        let wallStart = Date()
        process.terminationHandler = { process in
            DispatchQueue.main.async {
                guard self.child === process else { return }
                self.child = nil
                self.childPurpose = nil
                guard self.awake, self.generation == entered else { return }
                if self.childTimedOut || process.terminationReason != .exit ||
                    abs(wallStart.timeIntervalSinceNow) > 10 {
                    completion(-1, Data())
                    return
                }
                // Outputs are fixed and small (at most eight CPU entries).
                let output = (try? readLimited(pipe.fileHandleForReading)) ?? Data()
                completion(process.terminationStatus, output)
            }
        }
        do {
            try process.run()
            try? pipe.fileHandleForWriting.close()
            child = process
            childPurpose = purpose
            childDeadline = start + 6
            childTimedOut = false
        } catch {
            completion(-1, Data())
        }
    }

    private func updateAperfGate(at now: TimeInterval) {
        let disabled = FileManager.default.fileExists(atPath: aperfDisableMarker.path)
        guard disabled != aperfPaused else { return }
        aperfPaused = disabled
        if disabled {
            invalidateCPU()
            nextCPU = .greatestFiniteMagnitude
            if childPurpose == .cpu, let child, child.isRunning {
                generation &+= 1
                child.terminate()
            }
            logService("APERF automático pausado por disable-aperf; Tctl continúa sin cambios")
        } else {
            nextCPU = now
            logService("APERF automático reanudado; Tctl y TC0E permanecen independientes")
        }
    }

    private func monitorThermal(_ fields: [String: String], at now: TimeInterval) {
        let valid = fields["state"] == "ok" && fields["valid"] == "1" &&
            fields["age_ms"].flatMap(UInt64.init).map { $0 <= 5_000 } == true
        if valid, let milliC = fields["last_Tctl_mC"].flatMap(Int.init) {
            lastValidTctlAt = now
            if sensorLossActive {
                sensorLossActive = false
                logService("lectura Tctl recuperada y vigente")
            }
            if now - lastTctlLogAt >= tctlLogInterval,
               lastLoggedTctlMilliC == nil || abs(milliC - (lastLoggedTctlMilliC ?? milliC)) >= 2_000 {
                logService(String(format: "Tctl %.3f °C; datos desde caché protegida, reads=%@, edad=%@ ms",
                                   Double(milliC) / 1000, fields["reads"] ?? "?", fields["age_ms"] ?? "?"))
                lastTctlLogAt = now
                lastLoggedTctlMilliC = milliC
            }
            if milliC >= highTctlMilliC {
                if highTctlSince == nil { highTctlSince = now }
                if let highTctlSince, now - highTctlSince >= highTctlHold,
                   now - lastHighTctlWarningAt >= warningRepeat {
                    let processSummary = topProcessSummary()
                    warnService(String(format: "Tctl alta sostenida: %.3f °C durante al menos 60 s; umbral de aviso operativo 80 °C, no es un umbral ACPI ni una orden de ventilador. %@",
                                       Double(milliC) / 1000, processSummary))
                    lastHighTctlWarningAt = now
                }
            } else if milliC <= clearHighTctlMilliC {
                highTctlSince = nil
            }
            return
        }

        let elapsedWithoutValid = now - (lastValidTctlAt ?? serviceStartedAt)
        let grace = lastValidTctlAt == nil ? sensorStartupGrace : sensorLossGrace
        guard elapsedWithoutValid >= grace else { return }
        if !sensorLossActive || now - lastSensorLossWarningAt >= lossWarningRepeat {
            let state = fields["state"] ?? "sysctl-unavailable"
            warnService("lectura térmica Tctl no válida durante \(Int(elapsedWithoutValid)) s (state=\(state)); no se reutiliza una muestra caducada")
            sensorLossActive = true
            lastSensorLossWarningAt = now
        }
    }

    private func topProcessSummary() -> String {
        let process = Process()
        let pipe = Pipe()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/top")
        process.arguments = ["-l", "1", "-n", "8", "-o", "cpu", "-stats", "pid,command,cpu"]
        process.standardOutput = pipe
        process.standardError = FileHandle.nullDevice
        do {
            try process.run()
            let data = pipe.fileHandleForReading.readDataToEndOfFile()
            process.waitUntilExit()
            guard process.terminationStatus == 0,
                  let output = String(data: data, encoding: .utf8) else {
                return "captura top no disponible"
            }
            let pattern = try NSRegularExpression(pattern: #"^\s*\d+\s+(.+?)\s+([0-9]+(?:\.[0-9]+)?)\s*$"#)
            let rows = output.components(separatedBy: .newlines).compactMap { line -> (String, Double)? in
                let range = NSRange(line.startIndex..., in: line)
                guard let match = pattern.firstMatch(in: line, range: range),
                      let nameRange = Range(match.range(at: 1), in: line),
                      let cpuRange = Range(match.range(at: 2), in: line),
                      let cpu = Double(line[cpuRange]) else { return nil }
                let rawName = String(line[nameRange]).trimmingCharacters(in: .whitespaces)
                let safeName = String(rawName.filter { $0.isLetter || $0.isNumber || "._()- " .contains($0) }.prefix(40))
                return (safeName.isEmpty ? "process" : safeName, cpu)
            }
            let active = rows.filter { $0.1 >= 1.0 }.prefix(5)
            guard !active.isEmpty else { return "top: ningún proceso superó 1% en la muestra de 1 s" }
            let summary = active.map { "\($0.0)=\(String(format: "%.1f", $0.1))%" }.joined(separator: ", ")
            return "procesos CPU top/1 s: \(summary)"
        } catch {
            return "captura top no disponible"
        }
    }
}

