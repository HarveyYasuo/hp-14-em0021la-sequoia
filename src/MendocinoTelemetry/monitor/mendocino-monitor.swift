import Foundation
import Darwin

let maxBytes = 32_768
let lifetime: TimeInterval = 30
let defaultCache = FileManager.default.homeDirectoryForCurrentUser
    .appendingPathComponent("Library/Caches/HackintoshMendocino", isDirectory: true)
    .appendingPathComponent("cpu-frequency.json")
let customCache = ProcessInfo.processInfo.environment["MENDOCINO_MONITOR_CACHE"]
    .flatMap { $0.hasPrefix("/") ? URL(fileURLWithPath: $0) : nil }

struct Capture: Decodable {
    struct CPU: Decodable {
        let cpu: Int
        let apic: Int?
        let status: String
        let effective_mhz: Double?
        let sampled_at_unix_s: Double?
    }

    let schema: Int
    let captured_at_unix_s: Double
    let covered: Int
    let expected: Int
    let interrupted: Bool
    let elapsed_s: Double?
    let queries: Int?
    let cpus: [CPU]
}

enum CacheError: String, Error {
    case missing, malformed, stale, unreadable
}

func readLimited(_ handle: FileHandle) throws -> Data {
    var result = Data()
    while result.count <= maxBytes {
        guard let block = try handle.read(upToCount: maxBytes + 1 - result.count),
              !block.isEmpty else { return result }
        result.append(block)
    }
    throw CacheError.malformed
}

func validated(_ data: Data, now: TimeInterval) throws -> Capture {
    guard let capture = try? JSONDecoder().decode(Capture.self, from: data),
          capture.schema == 1, capture.expected == 8,
          capture.cpus.count == capture.expected,
          Set(capture.cpus.map(\.cpu)) == Set(0..<capture.expected),
          capture.covered == capture.cpus.filter({ $0.status == "ok" }).count else {
        throw CacheError.malformed
    }
    let age = now - capture.captured_at_unix_s
    guard age >= 0, age <= lifetime else { throw CacheError.stale }
    var apics = Set<Int>()
    for row in capture.cpus {
        if row.status == "ok" {
            guard let apic = row.apic, (0...255).contains(apic), apics.insert(apic).inserted,
                  let mhz = row.effective_mhz, mhz.isFinite, mhz >= 0,
                  let timestamp = row.sampled_at_unix_s, timestamp <= capture.captured_at_unix_s else {
                throw CacheError.malformed
            }
            guard now - timestamp <= lifetime else { throw CacheError.stale }
        } else {
            guard ["not-observed", "insufficient-span", "identity-changed", "invalid-counter-delta"].contains(row.status),
                  row.effective_mhz == nil, row.sampled_at_unix_s == nil else {
                throw CacheError.malformed
            }
        }
    }
    return capture
}

func readCache() throws -> (Data, Capture) {
    let useService = customCache == nil && FileManager.default.fileExists(atPath: serviceDirectory.path)
    let cache = customCache ?? (useService ? serviceCache : defaultCache)
    let handle: FileHandle
    do { handle = try FileHandle(forReadingFrom: cache) }
    catch let error as NSError where
        (error.domain == NSCocoaErrorDomain &&
         [NSFileNoSuchFileError, NSFileReadNoSuchFileError].contains(error.code)) ||
        (error.domain == NSPOSIXErrorDomain && error.code == Int(ENOENT)) {
        throw CacheError.missing
    }
    catch { throw CacheError.unreadable }
    defer { try? handle.close() }
    let data = try readLimited(handle)
    let capture = try validated(data, now: Date().timeIntervalSince1970)
    if useService {
        guard !capture.interrupted, let boot = bootTime(), capture.captured_at_unix_s >= boot else {
            throw CacheError.stale
        }
    }
    return (data, capture)
}

// The reader and the launchd coordinator share the cached diagnostic format.
func thermalFields() -> [String: String] {
    var bytes = [CChar](repeating: 0, count: 256)
    var size = bytes.count
    guard sysctlbyname("debug.rmb_tctl", &bytes, &size, nil, 0) == 0 else {
        return [:]
    }
    return String(cString: bytes).split(separator: " ").reduce(into: [String: String]()) { parsed, item in
        let pair = item.split(separator: "=", maxSplits: 1)
        if pair.count == 2 { parsed[String(pair[0])] = String(pair[1]) }
    }
}

func thermalSnapshot() -> [String: Any] {
    let fields = thermalFields()
    guard let state = fields["state"] else { return ["state": "unavailable"] }
    var thermal: [String: Any] = ["state": state, "source": "Mendocino Tctl"]
    if let reads = fields["reads"].flatMap(UInt64.init) { thermal["reads"] = reads }
    if let age = fields["age_ms"].flatMap(UInt64.init) { thermal["age_ms"] = age }
    if let smc = fields["smc"] { thermal["smc"] = smc }
    if state == "ok", fields["valid"] == "1", let value = fields["last_Tctl_mC"].flatMap(Int.init) {
        thermal["tctl_c"] = Double(value) / 1000
        if let raw = fields["last_raw"] { thermal["raw"] = raw }
    }
    return thermal
}

func thermalLabel(_ thermal: [String: Any]) -> String {
    if let value = thermal["tctl_c"] as? Double { return String(format: "Tctl %.3f °C", value) }
    return "Tctl N/D"
}

func printJSON(_ cpu: [String: Any], _ thermal: [String: Any]) throws {
    var combined = cpu
    combined["thermal"] = thermal
    let data = try JSONSerialization.data(withJSONObject: combined, options: [.sortedKeys])
    FileHandle.standardOutput.write(data)
    print()
}

func swiftBar(_ capture: Capture, thermal: [String: Any]) {
    let label = thermalLabel(thermal)
    let valid = capture.cpus.compactMap(\.effective_mhz)
    if valid.isEmpty {
        print("CPU N/D | \(label)")
    } else {
        let mean = valid.reduce(0, +) / Double(valid.count)
        print(String(format: "CPU %.0f MHz %d/%d", mean, capture.covered, capture.expected) + " | " + label)
    }
    print("---")
    print(label)
    print("APERF: frecuencia efectiva por hilo")
    print(String(format: "Antigüedad: %.1f s", Date().timeIntervalSince1970 - capture.captured_at_unix_s))
    if capture.interrupted { print("Captura interrumpida") }
    for row in capture.cpus.sorted(by: { $0.cpu < $1.cpu }) {
        if let mhz = row.effective_mhz {
            print(String(format: "CPU %d: %.3f MHz", row.cpu, mhz))
        } else {
            print("CPU \(row.cpu): N/D (\(row.status))")
        }
    }
}

@main
enum MendocinoMonitor {
    static func main() throws {
        let args = Array(CommandLine.arguments.dropFirst())
        if args == ["--service"] {
            TelemetryService().run()
        } else if args == ["--publish"] {
            let cache = customCache ?? defaultCache
            do {
                let data = try readLimited(.standardInput)
                _ = try validated(data, now: Date().timeIntervalSince1970)
                try FileManager.default.createDirectory(at: cache.deletingLastPathComponent(), withIntermediateDirectories: true)
                try data.write(to: cache, options: .atomic)
            } catch {
                FileHandle.standardError.write(Data("No se publicó la caché: \(error)\n".utf8))
                exit(1)
            }
        } else if args.isEmpty || args == ["--json"] {
            let thermal = thermalSnapshot()
            do {
                let (data, capture) = try readCache()
                if args == ["--json"] {
                    guard let cpu = try JSONSerialization.jsonObject(with: data) as? [String: Any] else {
                        throw CacheError.malformed
                    }
                    try printJSON(cpu, thermal)
                } else { swiftBar(capture, thermal: thermal) }
            } catch {
                let reason = (error as? CacheError)?.rawValue ?? CacheError.unreadable.rawValue
                if args == ["--json"] { try printJSON(["status": "unavailable", "reason": reason], thermal) }
                else { print("CPU N/D | \(thermalLabel(thermal))\n---\nCaché CPU: \(reason)") }
            }
        } else {
            FileHandle.standardError.write(Data("Uso: mendocino-monitor [--publish | --json | --service]\n".utf8))
            exit(2)
        }
    }
}
