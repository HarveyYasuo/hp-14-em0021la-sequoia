import AppKit
import CoreGraphics
import Foundation
import SwiftUI

extension Notification.Name {
    static let amdDisplayConfigurationChanged = Notification.Name("AMDColorControl.displayConfigurationChanged")
}

/// C callback registered with CoreGraphics. It never dereferences the model:
/// it only posts a notification that AppModel observes on the main queue.
private func amdDisplayReconfigurationCallback(
    _ display: CGDirectDisplayID,
    _ flags: CGDisplayChangeSummaryFlags,
    _ userInfo: UnsafeMutableRawPointer?
) {
    guard !flags.contains(.beginConfigurationFlag) else { return }
    NotificationCenter.default.post(
        name: .amdDisplayConfigurationChanged,
        object: nil,
        userInfo: ["display": Int(display)]
    )
}

@MainActor
final class AppModel: ObservableObject {
    @Published var profile: ColorProfile
    @Published var enabled: Bool
    @Published var statusMessage: String
    @Published var customProfileNames: [String] = []

    private let engine: ColorEngine
    private let store: StateStore
    private var displayObserverToken: NSObjectProtocol?
    private var wakeObserverToken: NSObjectProtocol?

    init() {
        let store = StateStore()
        self.store = store
        self.engine = ColorEngine(store: store)

        let state = store.loadState()
        let initial = state.activeProfile ?? .adrenalin
        self.profile = initial
        self.enabled = state.enabled
        self.statusMessage = state.enabled
            ? "Perfil activo: \(initial.name)"
            : "Ajustes desactivados"

        refreshProfiles()
        registerObservers()

        if state.enabled {
            // The display may have been reconfigured since the last login.
            apply(initial)
        }
    }

    deinit {
        CGDisplayRemoveReconfigurationCallback(amdDisplayReconfigurationCallback, nil)
        if let token = displayObserverToken {
            NotificationCenter.default.removeObserver(token)
        }
        if let token = wakeObserverToken {
            NSWorkspace.shared.notificationCenter.removeObserver(token)
        }
    }

    // MARK: - Actions

    func applyCurrent() {
        apply(profile)
    }

    func apply(_ profile: ColorProfile) {
        do {
            let result = try engine.apply(profile)
            self.profile = result.profile
            self.enabled = true
            self.statusMessage = String(
                format: "Aplicado %@ · LUT %d entradas · centro %.3f/%.3f/%.3f",
                result.profile.name,
                result.tableCount,
                result.afterMid.red,
                result.afterMid.green,
                result.afterMid.blue
            )
        } catch {
            self.enabled = false
            self.statusMessage = "Error: \(error.localizedDescription)"
        }
    }

    func disable() {
        do {
            try engine.disable()
            enabled = false
            statusMessage = "Desactivado: LUT restaurada a la línea base."
        } catch {
            statusMessage = "Error al desactivar: \(error.localizedDescription)"
        }
    }

    func reset() {
        do {
            try engine.reset()
            enabled = false
            profile = .neutral
            statusMessage = "Restablecido: tablas de ColorSync y estado limpio."
        } catch {
            statusMessage = "Error al restablecer: \(error.localizedDescription)"
        }
    }

    func setEnabled(_ value: Bool) {
        if value {
            apply(profile)
        } else {
            disable()
        }
    }

    func loadProfile(named name: String) {
        let key = name.lowercased()
        if key == "neutral" {
            apply(.neutral)
        } else if key == "adrenalin" {
            apply(.adrenalin)
        } else if let saved = store.loadProfiles()[name] {
            apply(saved)
        } else {
            statusMessage = "Perfil no encontrado: \(name)"
        }
    }

    func saveProfile(named rawName: String) {
        let name = rawName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty else {
            statusMessage = "Escribe un nombre para el perfil."
            return
        }
        let key = name.lowercased()
        guard key != "neutral" && key != "adrenalin" else {
            statusMessage = "No se puede sobrescribir un perfil integrado."
            return
        }
        do {
            var saved = profile.clamped()
            saved.name = name
            var profiles = store.loadProfiles()
            profiles[name] = saved
            try store.saveProfiles(profiles)
            refreshProfiles()
            statusMessage = "Perfil guardado: \(name)"
        } catch {
            statusMessage = "Error al guardar: \(error.localizedDescription)"
        }
    }

    func refreshStatus() {
        do {
            let status = try engine.status()
            enabled = status.enabled
            if let active = status.profile {
                profile = active
            }
            statusMessage = status.enabled
                ? "Estado actualizado: perfil \(status.profile?.name ?? "desconocido") activo."
                : "Estado actualizado: ajustes desactivados."
            refreshProfiles()
        } catch {
            statusMessage = "Error al consultar: \(error.localizedDescription)"
        }
    }

    // MARK: - Display changes

    private func registerObservers() {
        CGDisplayRegisterReconfigurationCallback(amdDisplayReconfigurationCallback, nil)

        displayObserverToken = NotificationCenter.default.addObserver(
            forName: .amdDisplayConfigurationChanged,
            object: nil,
            queue: .main
        ) { [weak self] notification in
            guard let self else { return }
            let value = notification.userInfo?["display"] as? Int ?? 0
            Task { @MainActor in
                self.handleDisplayChange(CGDirectDisplayID(value))
            }
        }

        wakeObserverToken = NSWorkspace.shared.notificationCenter.addObserver(
            forName: NSWorkspace.didWakeNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            guard let self else { return }
            Task { @MainActor in
                self.reapplyAfterDelay(reason: "Equipo despertado")
            }
        }
    }

    private func handleDisplayChange(_ display: CGDirectDisplayID) {
        guard display == CGMainDisplayID() else { return }
        guard enabled else { return }
        reapplyAfterDelay(reason: "Pantalla reconfigurada")
    }

    private func reapplyAfterDelay(reason: String) {
        guard enabled else { return }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) { [weak self] in
            guard let self, self.enabled else { return }
            self.apply(self.profile)
            self.statusMessage = "\(reason): perfil reaplicado."
        }
    }

    private func refreshProfiles() {
        customProfileNames = store.loadProfiles().keys.sorted {
            $0.localizedCaseInsensitiveCompare($1) == .orderedAscending
        }
    }
}
