// Native controls for the shared view in tools/desktop/src/ui.rs.
// Only small screen snapshots and input events cross the in-process C boundary.
import SwiftUI
import UniformTypeIdentifiers

private typealias ViewState<Value> = SwiftUI.State<Value>

private struct Screen: Decodable {
    struct Tab: Decodable {
        let title, symbol: String
        let busy: Bool
    }
    struct Review: Decodable {
        let title, message, cancel, confirm: String
    }
    let tabs: [Tab]
    let selected: Int
    let heading, summary, status, log, quitWarning, toolsMenu: String
    let failed: Bool
    let result: String?
    let rows: [Row]
    let buttons: [Command]
    let review: Review?
    var busy: Bool { tabs[selected].busy }
    var running: Bool { tabs.contains(where: { $0.busy }) }
}

private struct Command: Decodable {
    struct Selection: Decodable {
        let folder, multiple: Bool
        let extensions: [String]
        let title: String
    }
    let action, label: String
    let enabled, primary: Bool
    let picker: Selection?
}

private struct Row: Decodable {
    enum Kind: String, Decodable { case Files, Folder, Field, Choice, Toggle, Note }
    let kind: Kind
    let label: String
    let action, value, detail, suffix: String?
    let options: [String]?
    let selected: Int?
    let segmented, checked, enabled, warning: Bool?
    let buttons: [Command]?
    let button: Command?
}

private struct Event: Encodable {
    let action, value: String
    let paths: [String]
}

private func decode(_ bytes: UnsafePointer<CChar>) throws -> Screen {
    let decoder = JSONDecoder()
    decoder.keyDecodingStrategy = .convertFromSnakeCase
    return try decoder.decode(Screen.self, from: Data(bytes: bytes, count: strlen(bytes)))
}

@_cdecl("z7_validate_screen")
func validateScreen(_ json: UnsafePointer<CChar>) -> Bool {
    (try? decode(json)) != nil
}

@MainActor
private final class Model: NSObject, ObservableObject, NSApplicationDelegate {
    @Published var screen: Screen
    static let preference = "interfaceLanguage"

    static func language(_ choice: String) -> Event {
        let code = choice == "system" ? Bundle.main.preferredLocalizations.first : choice
        return Event(action: "Language", value: code?.hasPrefix("zh") == true ? "1" : "0", paths: [])
    }

    static func send(_ event: Event) -> Screen {
        let json = String(decoding: try! JSONEncoder().encode(event), as: UTF8.self)
        return json.withCString { try! decode(z7_event($0)) }
    }

    override init() {
        screen = Self.send(Self.language(UserDefaults.standard.string(forKey: Self.preference) ?? "system"))
        super.init()
    }

    func dispatch(_ action: String, _ value: String = "", paths: [URL] = []) {
        screen = Self.send(Event(action: action, value: value, paths: paths.map(\.path)))
    }

    func perform(_ command: Command) {
        guard screen.review == nil, command.enabled, !screen.busy || command.action == "Cancel" else { return }
        if let picker = command.picker {
            let panel = NSOpenPanel()
            panel.message = picker.title
            panel.canChooseDirectories = picker.folder
            panel.canChooseFiles = !picker.folder
            panel.canCreateDirectories = picker.folder && command.action != "Copy"
            panel.allowsMultipleSelection = picker.multiple
            if command.action == "Copy" { panel.directoryURL = URL(fileURLWithPath: "/Volumes") }
            if !picker.extensions.isEmpty {
                panel.allowedContentTypes = picker.extensions.compactMap { UTType(filenameExtension: $0) }
            }
            if panel.runModal() == .OK { dispatch(command.action, paths: panel.urls) }
        } else if command.action == "Open", let path = screen.result {
            NSWorkspace.shared.open(URL(fileURLWithPath: path))
        } else {
            dispatch(command.action)
        }
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard screen.running else { return .terminateNow }
        let alert = NSAlert()
        alert.messageText = screen.quitWarning
        alert.runModal()
        return .terminateCancel
    }
}

private struct Z7IITools: App {
    @NSApplicationDelegateAdaptor(Model.self) private var model
    @AppStorage(Model.preference) private var language = "system"

    var body: some Scene {
        Window("Z7II Tools", id: "main") {
            Workspace(model: model)
                .frame(minWidth: 765, minHeight: 520)
                .onChange(of: language) { model.screen = Model.send(Model.language($0)) }
        }
        .defaultSize(width: 840, height: 635)
        .windowResizability(.contentMinSize)
        .commands { ToolCommands(model: model, language: $language) }
    }
}

private struct ToolCommands: Commands {
    @ObservedObject var model: Model
    @Binding var language: String

    var body: some Commands {
        CommandMenu(model.screen.toolsMenu) {
            if let review = model.screen.review {
                Button(review.cancel) { model.dispatch("Confirm", "0") }
                    .keyboardShortcut(.defaultAction)
            } else {
                ForEach(model.screen.tabs.indices, id: \.self) { index in
                    Button(model.screen.tabs[index].title) { model.dispatch("Tab", String(index)) }
                        .keyboardShortcut(KeyEquivalent(Character(String(index + 1))))
                }
            }
        }
        CommandMenu("Language / 语言") {
            if model.screen.review == nil {
                Picker("Language / 语言", selection: $language) {
                    Text("System / 跟随系统").tag("system")
                    Text("English").tag("en")
                    Text("简体中文").tag("zh-Hans")
                }
                .pickerStyle(.inline)
            }
        }
    }
}

private struct Workspace: View {
    @ObservedObject var model: Model
    @ViewState private var targeted = false
    @ViewState private var hover: Int? = nil
    private var screen: Screen { model.screen }

    var body: some View {
        VStack(spacing: 0) {
            tabs
            Divider()
            ScrollView {
                // Leave room for the file name on long forms at the default size.
                VStack(alignment: .leading, spacing: screen.rows.count >= 7 ? 10 : 17) {
                    VStack(alignment: .leading, spacing: 6) {
                        Text(screen.heading).font(.system(size: 23, weight: .semibold))
                        Text(screen.summary).foregroundStyle(.secondary).lineSpacing(2)
                    }
                    ForEach(screen.rows.indices, id: \.self) { i in
                        row(screen.rows[i])
                    }
                }
                .fixedSize(horizontal: false, vertical: true)
                .padding(.horizontal, 26).padding(.vertical, 22)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .id(screen.selected)
            .disabled(screen.busy)
            .dropDestination(for: URL.self) { urls, _ in
                guard !screen.busy, screen.rows.contains(where: { $0.kind == .Files }) else { return false }
                model.dispatch("Input", paths: urls)
                return true
            } isTargeted: { targeted = $0 }
            Divider()
            if !screen.log.isEmpty { activity }
            HStack(spacing: 10) {
                if screen.busy { ProgressView().controlSize(.small) }
                if screen.failed { Image(systemName: "exclamationmark.circle").foregroundColor(.red) }
                Text(screen.status).foregroundStyle(.secondary).lineLimit(2).help(screen.status)
                Spacer()
                commands(screen.buttons)
            }
            .controlSize(.large)
            .padding(.horizontal, 22).padding(.vertical, 15).background(.bar)
        }
        // Render the review in this window. Opening a second modal panel as the
        // file picker closes can leave the alert blank until the next redraw.
        .disabled(screen.review != nil)
        .accessibilityHidden(screen.review != nil)
        .overlay {
            if let review = screen.review {
                Color.black.opacity(0.2).ignoresSafeArea()
                cardReview(review)
            }
        }
        .task(id: screen.running) {
            while screen.running && !Task.isCancelled {
                do { try await Task.sleep(nanoseconds: 100_000_000) } catch { return }
                if let json = z7_event(nil) { model.screen = try! decode(json) }
            }
        }
    }

    private func cardReview(_ review: Screen.Review) -> some View {
        VStack(alignment: .leading, spacing: 16) {
            Label(review.title, systemImage: "sdcard")
                .font(.title3.weight(.semibold))
                .accessibilityAddTraits(.isHeader)
            Text(review.message)
                .fixedSize(horizontal: false, vertical: true)
                .lineSpacing(2)
            Divider()
            HStack(spacing: 10) {
                Spacer()
                Button(review.confirm) { model.dispatch("Confirm", "1") }
                Button(review.cancel) { model.dispatch("Confirm", "0") }
                    .buttonStyle(.borderedProminent)
                    .keyboardShortcut(.cancelAction)
            }
            .controlSize(.large)
        }
        .padding(24)
        .frame(width: 440)
        .background(.background, in: RoundedRectangle(cornerRadius: 18, style: .continuous))
        .shadow(color: .black.opacity(0.18), radius: 24, y: 8)
    }

    private var tabs: some View {
        HStack(spacing: 4) {
            ForEach(screen.tabs.indices, id: \.self) { index in
                let tab = screen.tabs[index]
                let active = index == screen.selected
                Button { model.dispatch("Tab", String(index)) } label: {
                    HStack(spacing: 7) {
                        if tab.busy { ProgressView().controlSize(.small) }
                        else { Image(systemName: tab.symbol).font(.system(size: 15, weight: .medium)) }
                        Text(tab.title).fontWeight(active ? .semibold : .medium)
                            .lineLimit(1).minimumScaleFactor(0.85)
                    }
                    .foregroundColor(active ? .accentColor : .primary)
                    .frame(maxWidth: .infinity, minHeight: 36)
                    .background(RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .fill(active ? Color.accentColor.opacity(0.15) : .primary.opacity(hover == index ? 0.06 : 0)))
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .onHover { hover = $0 ? index : nil }
                .accessibilityLabel(tab.title)
                .accessibilityAddTraits(active ? .isSelected : [])
                .help("\(tab.title)  ⌘\(index + 1)")
            }
        }.padding(.horizontal, 16).padding(.vertical, 9).background(.bar)
    }

    @ViewBuilder
    private func commands(_ buttons: [Command]) -> some View {
        ForEach(buttons.indices, id: \.self) { i in
            let command = buttons[i]
            let button = Button(command.label) { model.perform(command) }.disabled(!command.enabled)
            if command.primary {
                button.buttonStyle(.borderedProminent).keyboardShortcut(.defaultAction)
            } else if command.action == "Input", command.picker?.folder == false {
                button.keyboardShortcut("o")
            } else if command.action == "Clear" {
                button.buttonStyle(.link)
            } else { button }
        }
    }

    @ViewBuilder
    private func row(_ item: Row) -> some View {
        switch item.kind {
        case .Files:
            let empty = item.detail?.isEmpty != false
            HStack(spacing: 14) {
                Image(systemName: empty ? "tray.and.arrow.down" : "doc.fill")
                    .font(.system(size: 24, weight: .medium)).foregroundColor(.accentColor)
                    .frame(width: 42, height: 44)
                VStack(alignment: .leading, spacing: 4) {
                    Text(item.label).font(.headline)
                    if !empty { Text(item.detail!).font(.callout).foregroundStyle(.secondary) }
                }.lineLimit(1).truncationMode(.middle).help(item.detail ?? "")
                Spacer()
                commands(item.buttons ?? [])
            }
            .controlSize(.large)
            .padding(18)
            .background {
                let shape = RoundedRectangle(cornerRadius: 14, style: .continuous)
                shape.fill(Color.accentColor.opacity(targeted ? 0.14 : 0.045))
                shape.stroke(Color.accentColor.opacity(targeted ? 0.9 : 0.45),
                             style: StrokeStyle(lineWidth: targeted ? 2 : 1, dash: empty ? [6,4] : []))
            }
        case .Folder:
            VStack(alignment: .leading, spacing: 9) {
                Text(item.label).font(.headline)
                GroupBox {
                    HStack {
                        Image(systemName: "folder").foregroundColor(.secondary)
                        Text(item.value ?? "").lineLimit(1).truncationMode(.middle).help(item.value ?? "")
                        Spacer()
                        if let button = item.button { commands([button]) }
                    }.padding(9)
                }
            }
        case .Field:
            HStack {
                Text(item.label).accessibilityHidden(true)
                TextField("", text: Binding(get: { item.value ?? "" },
                    set: { model.dispatch(item.action!, $0) }))
                    .accessibilityLabel(item.label)
                Text(item.suffix ?? "").foregroundStyle(.secondary)
            }
        case .Choice:
            let options = item.options ?? []
            let picker = Picker(item.label, selection: Binding(get: { item.selected ?? 0 },
                set: { model.dispatch(item.action!, String($0)) })) {
                ForEach(options.indices, id: \.self) { i in Text(options[i]).tag(i) }
            }
            if item.segmented == true { picker.labelsHidden().pickerStyle(.segmented).controlSize(.large) }
            else { picker }
        case .Toggle:
            Toggle(item.label, isOn: Binding(get: { item.checked == true },
                set: { model.dispatch(item.action!, $0 ? "1" : "0") })).disabled(item.enabled == false)
        case .Note:
            if item.warning == true {
                Label(item.label, systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
            } else {
                Text(item.label).foregroundStyle(.secondary).textSelection(.enabled)
            }
        }
    }

    private var activity: some View {
        ScrollViewReader { reader in
            ScrollView {
                Text(screen.log).font(.system(.callout, design: .monospaced)).textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                Color.clear.frame(height: 1).id("end")
            }
            .padding(12)
            .frame(height: screen.log.contains("\n") ? 96 : 58)
            .background(Color(nsColor: .textBackgroundColor))
            .onAppear { reader.scrollTo("end", anchor: .bottom) }
            .onChange(of: screen.log) { _ in reader.scrollTo("end", anchor: .bottom) }
        }
    }
}

@MainActor @_cdecl("z7_launch")
func launch() { Z7IITools.main() }

// Called for the initial review and again on the worker just before writing.
@_cdecl("z7_location")
func location(_ path: UnsafePointer<CChar>) -> Int32 {
    let url = URL(fileURLWithFileSystemRepresentation: path, isDirectory: true, relativeTo: nil)
    guard let v = try? url.resourceValues(forKeys: [.volumeURLKey, .volumeIsLocalKey,
        .volumeIsEjectableKey, .volumeIsRemovableKey, .volumeIsInternalKey, .volumeIsReadOnlyKey]),
        let root = v.volume?.resolvingSymlinksInPath() else { return -1 }
    guard root.path == url.path else { return 0 }
    guard v.volumeIsLocal == true, v.volumeIsReadOnly == false,
          v.volumeIsEjectable == true || v.volumeIsRemovable == true || v.volumeIsInternal == false else { return 2 }
    var fs = statfs()
    guard statfs(path, &fs) == 0 else { return -1 }
    let format = withUnsafeBytes(of: &fs.f_fstypename) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
    return ["exfat", "msdos"].contains(format.lowercased()) ? 1 : 2
}
