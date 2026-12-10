// SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
//
// GV-USB2 for macOS: installs the camera extension, sets the camera's input
// and picture controls, previews it. Applications capture from the "GV-USB2"
// camera directly; this app need not be running.
import SwiftUI

@main
struct GVUSB2App: App {
    var body: some Scene {
        WindowGroup("GV-USB2") {
            ContentView()
                .frame(minWidth: 560, minHeight: 640)
        }
        .windowResizability(.contentMinSize)
    }
}

struct ContentView: View {
    @StateObject private var ext = ExtensionManager()
    @StateObject private var camera = CameraSettings()
    @StateObject private var preview = CameraPreview()

    var body: some View {
        Form {
            Section("Camera extension") {
                LabeledContent("State", value: ext.state)
                if !ext.inApplications {
                    Text("Move GV-USB2.app to /Applications first: macOS installs camera extensions only from there.")
                        .foregroundStyle(.orange)
                }
                HStack {
                    Button("Install / Update") { ext.install() }
                        .disabled(ext.busy || !ext.inApplications)
                    Button("Uninstall") { ext.uninstall() }
                        .disabled(ext.busy)
                }
                if !ext.message.isEmpty {
                    Text(ext.message).font(.callout).textSelection(.enabled)
                }
            }

            Section("Camera") {
                Text(camera.status).font(.callout).textSelection(.enabled)
                Picker("Input", selection: Binding(get: { camera.input }, set: { camera.setInput($0) })) {
                    ForEach(GVInput.allCases, id: \.self) { Text($0.label).tag($0) }
                }
                .pickerStyle(.segmented)
                .disabled(!camera.found)
                ForEach(GVProperty.controls, id: \.self) { p in
                    let value = camera.values[p] ?? p.defaultValue
                    LabeledContent(p.label) {
                        HStack {
                            Slider(value: Binding(get: { Double(value) },
                                                  set: { camera.setValue(Int($0.rounded()), for: p) }),
                                   in: Double(p.range.lowerBound)...Double(p.range.upperBound), step: 1)
                            Text("\(value)").monospacedDigit().frame(width: 36, alignment: .trailing)
                        }
                    }
                    .disabled(!camera.found)
                }
                Button("Calibrated defaults") { camera.resetControls() }
                    .disabled(!camera.found)
            }

            Section("Preview") {
                HStack {
                    Button(preview.running ? "Stop preview" : "Start preview") {
                        preview.running ? preview.stop() : preview.start()
                    }
                    if !preview.formats.isEmpty {
                        Picker("Format", selection: Binding(get: { preview.formatIndex },
                                                             set: { preview.chooseFormat($0) })) {
                            ForEach(preview.formats.indices, id: \.self) { Text(preview.formats[$0]).tag($0) }
                        }
                    }
                }
                if !preview.note.isEmpty {
                    Text(preview.note).foregroundStyle(.orange)
                }
                if preview.running {
                    PreviewLayerView(session: preview.session)
                        .aspectRatio(4.0 / 3.0, contentMode: .fit)
                }
            }
        }
        .formStyle(.grouped)
        .onAppear {
            ext.refresh()
            camera.start()
        }
    }
}
