import SwiftUI

/// Above a page's settings when the payload did not answer some or any of its reads, instead of
/// spinners that never end (iPad test 2026-12-21, through Herelink's forwarding).
struct PayloadSettingsNotice: View {
    @Environment(AppModel.self) private var model
    let readAgain: () -> Void

    var body: some View {
        if model.settingsSilent {
            Section {
                Text("The payload does not answer when its settings are read, so their current values are unknown. Changing one may still work. Through a forwarded link the answers may not arrive: a Payload IP connection shows them.")
                    .foregroundStyle(Theme.textSecondary)
                Button("Read again", action: readAgain)
            }
        }
    }
}

/// One group of payload settings: those that apply now, without the ones this payload lacks.
struct PayloadSettingSection: View {
    @Environment(AppModel.self) private var model
    let section: CameraSettingSection

    var body: some View {
        let shown = section.settings.filter { model.shows($0) }
        if !shown.isEmpty {
            Section {
                ForEach(shown) { PayloadSettingRow(setting: $0) }
            } header: {
                Text(section.title)
            } footer: {
                if let footer = section.footer {
                    Text(footer)
                }
            }
        }
    }
}

/// A setting as a switch, a menu or a slider. Until the payload answers, it shows a dash.
private struct PayloadSettingRow: View {
    @Environment(AppModel.self) private var model
    let setting: CameraSetting

    var body: some View {
        let value = model.cameraValues[setting.id]
        VStack(alignment: .leading, spacing: 3) {
            switch setting.kind {
            case .toggle where value == nil && model.unansweredSettings.contains(setting.id):
                // Unknown: a switch would show Off and could only send On.
                picker(value)
            case let .toggle(on, off):
                Toggle(isOn: Binding(get: { value == on },
                                     set: { model.set(setting, to: $0 ? on : off) })) {
                    title(known: value != nil)
                }
            case .choice:
                picker(value)
            case let .range(limits, step, unit):
                PayloadSettingSlider(setting: setting, limits: limits, step: step, unit: unit,
                                     value: value) {
                    title(known: value != nil)
                }
            }
            if let note = setting.note {
                Text(note)
                    .font(AppFont.body(12))
                    .foregroundStyle(Theme.textTertiary)
            }
        }
    }

    private func picker(_ value: UInt32?) -> some View {
        Picker(selection: Binding(get: { value },
                                  set: { if let new = $0 { model.set(setting, to: new) } })) {
            if value == nil {
                Text("—").tag(UInt32?.none)
            } else if let value, !setting.options.contains(where: { $0.value == value }) {
                Text(setting.label(for: value)).tag(Optional(value)) // one we have no name for
            }
            ForEach(setting.options, id: \.self) { option in
                Text(option.label).tag(Optional(option.value))
            }
        } label: {
            title(known: value != nil)
        }
    }

    private func title(known: Bool) -> some View {
        HStack(spacing: 6) {
            Text(setting.title)
            if !known {
                if model.unansweredSettings.contains(setting.id) {
                    Text("No answer")
                        .font(AppFont.body(12))
                        .foregroundStyle(Theme.textTertiary)
                } else {
                    ProgressView()
                        .controlSize(.mini)
                        .accessibilityLabel("Reading from the payload")
                }
            }
        }
    }
}

/// Follows the finger on screen and writes to the payload once, when let go.
private struct PayloadSettingSlider<Title: View>: View {
    @Environment(AppModel.self) private var model
    let setting: CameraSetting
    let limits: ClosedRange<UInt32>
    let step: UInt32
    let unit: String
    let value: UInt32?
    @ViewBuilder let title: Title
    @State private var draft: Double?
    @State private var sliding = false

    var body: some View {
        let shown = draft ?? value.map(Double.init)
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                title
                Spacer()
                Text(shown.map { "\(Int($0.rounded()))" + (unit.isEmpty ? "" : " \(unit)") } ?? "—")
                    .font(AppFont.figures(14, weight: 600))
                    .foregroundStyle(Theme.textSecondary)
            }
            Slider(value: Binding(get: { min(max(shown ?? lower, lower), upper) }, set: { draft = $0 }),
                   in: lower...upper, step: Double(step)) {
                Text(setting.title)
            } onEditingChanged: { editing in
                sliding = editing
                guard !editing, let draft else { return }
                model.set(setting, to: UInt32(draft.rounded()))
            }
        }
        .onChange(of: value) {
            if !sliding { draft = nil }
        }
        .task(id: [sliding ? 1 : 0, draft]) {
            // Once let go, a refused or unanswered change goes back to what the payload holds.
            guard !sliding, draft != nil, (try? await Task.sleep(for: .seconds(4))) != nil else { return }
            draft = nil
        }
    }

    private var lower: Double { Double(limits.lowerBound) }
    private var upper: Double { Double(limits.upperBound) }
}

/// The payload's own "slower as the zoom grows", from its web page. While on, the app's zoom
/// compensation stands aside (AppModel.joystickZoom), so the two never add up.
struct AutoSpeedSection: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let known = model.gimbal.autoSpeed != nil
        Section {
            Toggle(isOn: Binding(get: { model.autoSpeedAsked ?? model.gimbal.autoSpeed ?? false },
                                 set: { model.setAutoSpeed($0) })) {
                HStack(spacing: 6) {
                    Text("Auto Speed")
                    if model.autoSpeedAsked != nil {
                        ProgressView().controlSize(.mini)
                    } else if !known {
                        Text("Not read")
                            .font(AppFont.body(12))
                            .foregroundStyle(Theme.textTertiary)
                    }
                }
            }
            .disabled(!known || model.autoSpeedAsked != nil)
        } header: {
            Text("Auto Speed (payload web settings)")
        } footer: {
            Text(known
                ? "The payload slows the gimbal down as you zoom in, for every app and stick that moves it. While it is on, this app's Zoom compensation is off, so the two do not add up."
                : "Read from the payload's web page every 30 s: it needs the payload IP in the connection profile.")
        }
    }
}
