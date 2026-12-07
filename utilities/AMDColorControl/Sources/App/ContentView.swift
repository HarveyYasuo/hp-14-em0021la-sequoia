import SwiftUI

struct ContentView: View {
    @EnvironmentObject private var model: AppModel
    @State private var selectedProfile = "Adrenalin"
    @State private var newProfileName = ""

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 18) {
                header
                activation
                controls
                unsupported
                actions
                profiles
                footer
            }
            .padding(22)
        }
        .background(Color(nsColor: .windowBackgroundColor))
        .onAppear {
            let name = model.profile.name
            if name == "Neutral" || name == "Adrenalin" || model.customProfileNames.contains(name) {
                selectedProfile = name
            }
        }
    }

    private var header: some View {
        VStack(alignment: .leading, spacing: 5) {
            Text("AMD Color Control")
                .font(.largeTitle.bold())
            Text("LUT gamma del panel interno · Radeon 610M · macOS")
                .font(.callout)
                .foregroundStyle(.secondary)
            Text(model.statusMessage)
                .font(.callout)
                .foregroundStyle(.secondary)
                .textSelection(.enabled)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    private var activation: some View {
        GroupBox {
            HStack {
                Toggle(
                    "Activar ajustes de color",
                    isOn: Binding(
                        get: { model.enabled },
                        set: { model.setEnabled($0) }
                    )
                )
                Spacer()
                Text(model.enabled ? "ACTIVO" : "DESACTIVADO")
                    .font(.caption.bold())
                    .foregroundStyle(model.enabled ? .green : .secondary)
            }
            .padding(4)
        }
    }

    private var controls: some View {
        GroupBox("Ajustes aplicados a la salida") {
            VStack(alignment: .leading, spacing: 14) {
                sliderRow(
                    title: "Temperatura",
                    value: $model.profile.temperature,
                    range: ColorProfile.temperatureRange,
                    step: 100,
                    format: "%.0f K",
                    onCommit: { if model.enabled { model.applyCurrent() } }
                )
                sliderRow(
                    title: "Brillo digital",
                    value: $model.profile.brightness,
                    range: ColorProfile.brightnessRange,
                    step: 1,
                    format: "%.0f",
                    onCommit: { if model.enabled { model.applyCurrent() } }
                )
                sliderRow(
                    title: "Contraste",
                    value: $model.profile.contrast,
                    range: ColorProfile.contrastRange,
                    step: 1,
                    format: "%.0f",
                    onCommit: { if model.enabled { model.applyCurrent() } }
                )
                sliderRow(
                    title: "Gamma",
                    value: $model.profile.gamma,
                    range: ColorProfile.gammaRange,
                    step: 0.05,
                    format: "%.2f",
                    onCommit: { if model.enabled { model.applyCurrent() } }
                )
            }
            .padding(6)
        }
    }

    private var unsupported: some View {
        GroupBox("Guardado en el perfil, no aplicado") {
            VStack(alignment: .leading, spacing: 12) {
                sliderRow(
                    title: "Saturación",
                    value: $model.profile.saturation,
                    range: ColorProfile.saturationRange,
                    step: 1,
                    format: "%.0f",
                    enabled: false
                )
                sliderRow(
                    title: "Matiz",
                    value: $model.profile.hue,
                    range: ColorProfile.hueRange,
                    step: 1,
                    format: "%.0f°",
                    enabled: false
                )
                Text(
                    "La LUT gamma es 1D por canal y no puede mezclar R/G/B. " +
                    "Saturación, matiz, «Juegos vívidos» y corrección de daltonismo " +
                    "requieren una matriz 3×3 o una 3D LUT en el display pipe (Fase 2). " +
                    "El perfil Adrenalin conserva 140 y 0, pero no los aplica."
                )
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            }
            .padding(6)
        }
    }

    private var actions: some View {
        HStack(spacing: 12) {
            Button("Aplicar ahora") {
                model.applyCurrent()
            }
            .keyboardShortcut(.return, modifiers: [])

            Button("Desactivar") {
                model.disable()
            }

            Button("Restablecer color") {
                model.reset()
            }

            Spacer()

            Button("Actualizar estado") {
                model.refreshStatus()
            }
        }
    }

    private var profiles: some View {
        GroupBox("Perfiles") {
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Picker("Perfil", selection: $selectedProfile) {
                        Text("Neutral").tag("Neutral")
                        Text("Adrenalin").tag("Adrenalin")
                        ForEach(model.customProfileNames, id: \.self) { name in
                            Text(name).tag(name)
                        }
                    }
                    .frame(maxWidth: 280)
                    Button("Cargar y aplicar") {
                        model.loadProfile(named: selectedProfile)
                    }
                }

                HStack {
                    TextField("Nombre del perfil personalizado", text: $newProfileName)
                    Button("Guardar") {
                        model.saveProfile(named: newProfileName)
                        newProfileName = ""
                    }
                }
            }
            .padding(6)
        }
    }

    private var footer: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(
                "Cobertura: salida física del panel después del compositor. " +
                "Afecta Finder, Safari, vídeo y Metal; las capturas de pantalla no incluyen la LUT."
            )
            Text(
                "Sin kext, sin MMIO, sin cambios de EFI ni de SIP. " +
                "El brillo es digital y no sustituye al backlight del panel."
            )
        }
        .font(.caption)
        .foregroundStyle(.secondary)
        .fixedSize(horizontal: false, vertical: true)
    }

    private func sliderRow(
        title: String,
        value: Binding<Double>,
        range: ClosedRange<Double>,
        step: Double,
        format: String,
        enabled: Bool = true,
        onCommit: (() -> Void)? = nil
    ) -> some View {
        VStack(alignment: .leading, spacing: 5) {
            HStack {
                Text(title)
                Spacer()
                Text(String(format: format, value.wrappedValue))
                    .monospacedDigit()
                    .foregroundStyle(enabled ? .primary : .secondary)
            }
            Slider(value: value, in: range, step: step, onEditingChanged: { editing in
                if !editing {
                    onCommit?()
                }
            })
            .disabled(!enabled)
            .opacity(enabled ? 1 : 0.55)
        }
    }
}
