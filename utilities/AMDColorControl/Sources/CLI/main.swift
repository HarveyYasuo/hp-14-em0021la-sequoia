import Foundation

// MARK: - Options

struct CLIOptions {
    var command = "help"
    var positional: [String] = []
    var profile: String?
    var temperature: Double?
    var brightness: Double?
    var contrast: Double?
    var gamma: Double?
    var saturation: Double?
    var hue: Double?
    var name: String?
    var json = false
    var quiet = false
    var save = false

    static func parse(_ arguments: [String]) -> CLIOptions {
        var options = CLIOptions()
        var index = 0

        func value(_ option: String) -> String {
            index += 1
            guard index < arguments.count else {
                fail("falta el valor de \(option)")
            }
            return arguments[index]
        }

        func number(_ option: String) -> Double {
            let raw = value(option)
            guard let parsed = Double(raw) else {
                fail("valor no numérico para \(option): \(raw)")
            }
            return parsed
        }

        if arguments.isEmpty { return options }

        while index < arguments.count {
            let argument = arguments[index]
            switch argument {
            case "--json":
                options.json = true
            case "--quiet", "-q":
                options.quiet = true
            case "--save":
                options.save = true
            case "--help", "-h":
                options.command = "help"
            case "--profile":
                options.profile = value(argument)
            case "--temperature", "--temp", "--kelvin":
                options.temperature = number(argument)
            case "--brightness", "--brillo":
                options.brightness = number(argument)
            case "--contrast", "--contraste":
                options.contrast = number(argument)
            case "--gamma":
                options.gamma = number(argument)
            case "--saturation", "--saturacion":
                options.saturation = number(argument)
            case "--hue", "--matiz":
                options.hue = number(argument)
            case "--name", "--nombre":
                options.name = value(argument)
            default:
                if argument.hasPrefix("-") {
                    fail("opción desconocida: \(argument)")
                }
                if options.command == "help" && options.positional.isEmpty {
                    options.command = argument
                } else {
                    options.positional.append(argument)
                }
            }
            index += 1
        }

        return options
    }
}

// MARK: - Helpers

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data(("error: " + message + "\n").utf8))
    exit(2)
}

func emit(_ message: String) {
    FileHandle.standardOutput.write(Data((message + "\n").utf8))
}

func printJSON<T: Encodable>(_ value: T) {
    let encoder = JSONEncoder()
    encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
    if let data = try? encoder.encode(value),
       let text = String(data: data, encoding: .utf8) {
        emit(text)
    }
}

func builtinProfiles() -> [String: ColorProfile] {
    [
        "neutral": .neutral,
        "adrenalin": .adrenalin
    ]
}

func lookupProfile(_ name: String, store: StateStore) -> ColorProfile? {
    let key = name.lowercased()
    if let builtin = builtinProfiles()[key] { return builtin }
    let custom = store.loadProfiles()
    if let exact = custom[name] { return exact }
    return custom.first { $0.key.lowercased() == key }?.value
}

func mergedProfileNames(_ store: StateStore) -> [String] {
    var names = Set(builtinProfiles().keys.map { $0.capitalized })
    for key in store.loadProfiles().keys { names.insert(key) }
    return names.sorted { $0.localizedCaseInsensitiveCompare($1) == .orderedAscending }
}

func humanStatus(_ status: EngineStatus) -> String {
    var lines: [String] = []
    lines.append("Display: \(status.displayID)\(status.builtin ? " (interno)" : "") · activo=\(status.active) · online=\(status.online)")
    lines.append("LUT gamma: \(status.gammaCapacity) entradas")
    lines.append("Estado: \(status.enabled ? "ACTIVO" : "desactivado")")
    if let profile = status.profile {
        lines.append("Perfil: \(profile.name) · \(profile.summary)")
    } else {
        lines.append("Perfil: ninguno")
    }
    if let current = status.currentMid {
        lines.append(String(format: "LUT actual (centro): r=%.6f g=%.6f b=%.6f", current.red, current.green, current.blue))
    }
    if let baseline = status.baselineMid {
        lines.append(String(format: "Línea base (centro): r=%.6f g=%.6f b=%.6f", baseline.red, baseline.green, baseline.blue))
    }
    lines.append("Línea base guardada: \(status.baselinePresent ? "sí" : "no")")
    lines.append("Saturación aplicada: \(status.saturationApplied ? "sí" : "NO (requiere matriz/3D LUT)")")
    lines.append("Matiz aplicado: \(status.hueApplied ? "sí" : "NO (requiere matriz/3D LUT)")")
    lines.append("Cobertura: \(status.lutScope)")
    lines.append("Soportado: \(status.supportedControls.joined(separator: ", "))")
    lines.append("No soportado: \(status.unsupportedControls.joined(separator: ", "))")
    return lines.joined(separator: "\n")
}

func usage() -> String {
    """
    amdcolorctl — control de color por LUT gamma para macOS

    Uso:
      amdcolorctl status [--json]
      amdcolorctl apply [--profile NOMBRE] [--temperature K] [--brightness B]
                        [--contrast C] [--gamma G] [--saturation S] [--hue H]
                        [--save --name NOMBRE]
      amdcolorctl enable
      amdcolorctl disable
      amdcolorctl reset
      amdcolorctl save-profile NOMBRE [--temperature K] [--brightness B]
                               [--contrast C] [--gamma G] [--saturation S] [--hue H]
      amdcolorctl list-profiles
      amdcolorctl delete-profile NOMBRE
      amdcolorctl selftest
      amdcolorctl login

    Rangos reales del prototipo:
      temperatura  4000…10000 K (neutro 6500)
      brillo       −100…100 (neutro 0, ganancia 0,5…1,5)
      contraste    0…200 (neutro 100)
      gamma        0,5…2,5 (neutro 1,0)
      saturación   0…200 (se guarda, NO se aplica)
      matiz        −180…180 (se guarda, NO se aplica)

    Perfiles integrados: Neutral, Adrenalin.
    Estado: ~/Library/Application Support/AMDColorControl/
    """
}

// MARK: - Self test

func runSelfTest(engine: ColorEngine) -> Int32 {
    var failures = 0

    func check(_ name: String, _ condition: Bool, _ detail: String = "") {
        if condition {
            emit("  OK   \(name)\(detail.isEmpty ? "" : " — \(detail)")")
        } else {
            emit("  FAIL \(name)\(detail.isEmpty ? "" : " — \(detail)")")
            failures += 1
        }
    }

    do {
        let controller = engine.controller
        check("display principal válido", controller.displayID != 0, "id=\(controller.displayID)")
        check("display interno", controller.isBuiltin, "builtin=\(controller.isBuiltin)")
        check("capacidad de LUT", controller.capacity > 1, "\(controller.capacity) entradas")

        let original = try controller.read()
        check("lectura de tabla", original.isValid, "\(original.count) entradas")

        let probe = ColorProfile(
            name: "selftest",
            temperature: 5000,
            brightness: -20,
            contrast: 130,
            gamma: 1.0
        )
        let probeTable = ColorMath.makeTable(base: original, profile: probe)
        try controller.write(probeTable)
        let changed = try controller.read()

        let before = original.midValue()
        let after = changed.midValue()
        let delta = abs(after.red - before.red)
            + abs(after.green - before.green)
            + abs(after.blue - before.blue)
        check("escritura cambia la salida", delta > 0.03, String(format: "delta=%.4f", delta))

        try controller.write(original)
        let restored = try controller.read()
        check(
            "restauración exacta",
            restored.approximatelyEquals(original, tolerance: 0.004),
            "tolerancia 0.004"
        )

        emit("")
        if failures == 0 {
            emit("SELFTEST: PASS")
            return 0
        }
        emit("SELFTEST: FAIL (\(failures) comprobaciones)")
        return 1
    } catch {
        emit("SELFTEST: FAIL — \(error.localizedDescription)")
        return 1
    }
}

// MARK: - Main

let options = CLIOptions.parse(Array(CommandLine.arguments.dropFirst()))
let store = StateStore()
let engine = ColorEngine(store: store)

do {
    switch options.command.lowercased() {
    case "status":
        let status = try engine.status()
        if options.json { printJSON(status) } else { emit(humanStatus(status)) }

    case "apply":
        var profile: ColorProfile
        if let name = options.profile {
            guard let found = lookupProfile(name, store: store) else {
                fail("perfil no encontrado: \(name)")
            }
            profile = found
        } else {
            profile = store.loadState().activeProfile ?? .neutral
        }

        if let value = options.temperature { profile.temperature = value }
        if let value = options.brightness { profile.brightness = value }
        if let value = options.contrast { profile.contrast = value }
        if let value = options.gamma { profile.gamma = value }
        if let value = options.saturation { profile.saturation = value }
        if let value = options.hue { profile.hue = value }
        profile.enabled = true

        if options.save {
            guard let name = options.name, !name.isEmpty else {
                fail("--save requiere --name NOMBRE")
            }
            if builtinProfiles()[name.lowercased()] != nil {
                fail("no se puede sobrescribir el perfil integrado \(name)")
            }
            var saved = profile
            saved.name = name
            var profiles = store.loadProfiles()
            profiles[name] = saved
            try store.saveProfiles(profiles)
        }

        let result = try engine.apply(profile)
        if !options.quiet {
            emit("Aplicado: \(result.profile.name) · \(result.profile.summary)")
            emit(String(
                format: "LUT %d entradas · centro r=%.4f g=%.4f b=%.4f (antes r=%.4f g=%.4f b=%.4f)",
                result.tableCount,
                result.afterMid.red, result.afterMid.green, result.afterMid.blue,
                result.beforeMid.red, result.beforeMid.green, result.beforeMid.blue
            ))
            emit("Saturación y matiz: guardados, NO aplicados (la LUT 1D no mezcla canales).")
        }

    case "enable":
        let profile = store.loadState().activeProfile ?? .adrenalin
        let result = try engine.apply(profile)
        if !options.quiet {
            emit("Activado: \(result.profile.name) · \(result.profile.summary)")
        }

    case "disable":
        try engine.disable()
        if !options.quiet {
            emit("Desactivado: LUT restaurada a la línea base.")
        }

    case "reset":
        try engine.reset()
        if !options.quiet {
            emit("Restablecido: tablas de ColorSync y estado limpio.")
        }

    case "save-profile":
        guard let name = options.positional.first, !name.isEmpty else {
            fail("uso: amdcolorctl save-profile NOMBRE [opciones]")
        }
        if builtinProfiles()[name.lowercased()] != nil {
            fail("no se puede sobrescribir el perfil integrado \(name)")
        }
        var profile = store.loadState().activeProfile ?? .neutral
        if let value = options.temperature { profile.temperature = value }
        if let value = options.brightness { profile.brightness = value }
        if let value = options.contrast { profile.contrast = value }
        if let value = options.gamma { profile.gamma = value }
        if let value = options.saturation { profile.saturation = value }
        if let value = options.hue { profile.hue = value }
        profile.name = name
        profile = profile.clamped()
        var profiles = store.loadProfiles()
        profiles[name] = profile
        try store.saveProfiles(profiles)
        if !options.quiet {
            emit("Perfil guardado: \(name) · \(profile.summary)")
        }

    case "list-profiles":
        let custom = store.loadProfiles()
        if options.json {
            var all = builtinProfiles()
            for (key, value) in custom { all[key] = value }
            printJSON(all)
        } else {
            emit("Integrados:")
            emit("  Neutral    · \(ColorProfile.neutral.summary)")
            emit("  Adrenalin  · \(ColorProfile.adrenalin.summary)")
            if custom.isEmpty {
                emit("Personalizados: ninguno")
            } else {
                emit("Personalizados:")
                for name in custom.keys.sorted() {
                    emit("  \(name) · \(custom[name]!.summary)")
                }
            }
        }

    case "delete-profile":
        guard let name = options.positional.first, !name.isEmpty else {
            fail("uso: amdcolorctl delete-profile NOMBRE")
        }
        if builtinProfiles()[name.lowercased()] != nil {
            fail("no se puede borrar el perfil integrado \(name)")
        }
        var profiles = store.loadProfiles()
        guard profiles.removeValue(forKey: name) != nil else {
            fail("perfil no encontrado: \(name)")
        }
        try store.saveProfiles(profiles)
        if !options.quiet { emit("Perfil borrado: \(name)") }

    case "selftest":
        exit(runSelfTest(engine: engine))

    case "login":
        if let result = try engine.applySaved() {
            if !options.quiet {
                emit("Sesión iniciada: reaplicado \(result.profile.name).")
            }
        } else if !options.quiet {
            emit("Sesión iniciada: no hay perfil activo que reaplicar.")
        }

    case "help", "--help":
        emit(usage())

    default:
        fail("comando desconocido: \(options.command)\n\n\(usage())")
    }
} catch {
    FileHandle.standardError.write(Data(("error: " + error.localizedDescription + "\n").utf8))
    exit(1)
}
