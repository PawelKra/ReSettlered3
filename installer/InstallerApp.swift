import AppKit
import CryptoKit
import SwiftUI
import UniformTypeIdentifiers

// MARK: - Models & Environment Detection

enum InstallPhase: Equatable {
    case setup
    case installing
    case complete
    case failed(String)
}

enum InstallStage: String, CaseIterable, Identifiable {
    case extract
    case recomp
    case compile
    case package
    case maps

    var id: String { rawValue }

    var title: String {
        switch self {
        case .extract: return "Extract & verify Settlers III game files"
        case .recomp:  return "Translate S3.EXE x86 code to native C"
        case .compile: return "Compile native Apple Silicon code"
        case .package: return "Package ReSettlered III.app & squircle icon"
        case .maps:    return "Install Settlers United starter map pack"
        }
    }

    static func fromKey(_ key: String) -> InstallStage {
        switch key {
        case "check", "extract": return .extract
        case "recomp":           return .recomp
        case "compile", "link":  return .compile
        case "package":          return .package
        case "maps", "done":     return .maps
        default:                 return .extract
        }
    }

    var order: Int {
        switch self {
        case .extract: return 0
        case .recomp:  return 1
        case .compile: return 2
        case .package: return 3
        case .maps:    return 4
        }
    }
}

enum InstallLocationPreset: String, CaseIterable, Identifiable {
    case systemApplications = "/Applications"
    case userApplications   = "~/Applications"
    case custom             = "Custom"

    var id: String { rawValue }
    var label: String {
        switch self {
        case .systemApplications: return "/Applications"
        case .userApplications:   return "~/Applications"
        case .custom:             return "Custom…"
        }
    }
}

struct SourceValidation {
    var path: String
    var ok: Bool
    var kind: String // "exe" or "folder"
    var summary: String
    var error: String
}

enum SystemInspector {
    static let expectedS3Sha256 = "00a925cfdcfc3349b5d0f3b8a4c312f01b813e363b4464f6f3d6de17804d950b"

    static func acceptedHashes(resourcesURL: URL?) -> [String] {
        var list = [expectedS3Sha256, "87b16b62ed7a0fc3ac2f9563043fff34140421378d49a225977c8076d644e570"]
        if let res = resourcesURL {
            let cfg = res.appendingPathComponent("config/s3-gog-1.60.json")
            if let data = try? Data(contentsOf: cfg),
               let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
                if let sha = json["sha256"] as? String, !sha.isEmpty {
                    list.insert(sha.lowercased(), at: 0)
                }
                if let alts = json["sha256_alt"] as? [String] {
                    list.append(contentsOf: alts.map { $0.lowercased() })
                }
            }
        }
        return list
    }

    static func peMatches160(fileURL: URL) -> Bool {
        guard let fh = try? FileHandle(forReadingFrom: fileURL) else { return false }
        defer { try? fh.close() }
        let head = fh.readData(ofLength: 4096)
        guard head.count >= 0x100, head[0] == 0x4d, head[1] == 0x5a else { return false }
        func u32(_ off: Int) -> UInt32 {
            return UInt32(head[off]) | (UInt32(head[off + 1]) << 8) |
                   (UInt32(head[off + 2]) << 16) | (UInt32(head[off + 3]) << 24)
        }
        let peOff = Int(u32(0x3c))
        guard peOff >= 0, peOff + 0x60 <= head.count,
              head[peOff] == 0x50, head[peOff + 1] == 0x45,
              head[peOff + 2] == 0, head[peOff + 3] == 0 else { return false }
        let optOff = peOff + 24
        let entryRVA = u32(optOff + 16)
        let imageBase = u32(optOff + 28)
        let sizeOfImage = u32(optOff + 56)
        return imageBase == 0x00400000 && entryRVA == 0x00221bc6 && sizeOfImage == 0x003ed000
    }

    static func findClang() -> String? {
        let candidates = [
            "/Library/Developer/CommandLineTools/usr/bin/clang",
            "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin/clang",
            "/usr/bin/clang"
        ]
        for path in candidates where FileManager.default.isExecutableFile(atPath: path) {
            if runQuick(path, args: ["--version"]) {
                return path
            }
        }
        return nil
    }

    static func findSDK() -> String? {
        let fm = FileManager.default
        var candidates: [String] = []
        if let out = runOutput("/usr/bin/xcrun", args: ["--show-sdk-path"]) {
            let trimmed = out.trimmingCharacters(in: .whitespacesAndNewlines)
            if !trimmed.isEmpty { candidates.append(trimmed) }
        }
        candidates += [
            "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk",
            "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk"
        ]
        for dir in [
            "/Library/Developer/CommandLineTools/SDKs",
            "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs"
        ] {
            if let items = try? fm.contentsOfDirectory(atPath: dir) {
                for item in items.sorted(by: >) where item.hasPrefix("MacOSX") && item.hasSuffix(".sdk") {
                    candidates.append((dir as NSString).appendingPathComponent(item))
                }
            }
        }
        for c in candidates {
            let inc = (c as NSString).appendingPathComponent("usr/include/stdint.h")
            if fm.fileExists(atPath: inc) {
                return c
            }
        }
        return nil
    }

    static func findPython() -> String? {
        let candidates = [
            "/Library/Developer/CommandLineTools/usr/bin/python3",
            "/usr/bin/python3",
            "/opt/homebrew/bin/python3",
            "/usr/local/bin/python3"
        ]
        for path in candidates where FileManager.default.isExecutableFile(atPath: path) {
            if runQuick(path, args: ["--version"]) {
                return path
            }
        }
        return nil
    }

    static func runQuick(_ exec: String, args: [String]) -> Bool {
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: exec)
        proc.arguments = args
        proc.standardOutput = Pipe()
        proc.standardError = Pipe()
        do {
            try proc.run()
            proc.waitUntilExit()
            return proc.terminationStatus == 0
        } catch {
            return false
        }
    }

    static func runOutput(_ exec: String, args: [String]) -> String? {
        let proc = Process()
        let out = Pipe()
        proc.executableURL = URL(fileURLWithPath: exec)
        proc.arguments = args
        proc.standardOutput = out
        proc.standardError = Pipe()
        do {
            try proc.run()
            proc.waitUntilExit()
            guard proc.terminationStatus == 0 else { return nil }
            let data = out.fileHandleForReading.readDataToEndOfFile()
            return String(data: data, encoding: .utf8)
        } catch {
            return nil
        }
    }

    static func sha256Hex(fileURL: URL) -> String? {
        guard let stream = InputStream(url: fileURL) else { return nil }
        stream.open()
        defer { stream.close() }
        var hasher = SHA256()
        var buf = [UInt8](repeating: 0, count: 1024 * 1024)
        while stream.hasBytesAvailable {
            let n = stream.read(&buf, maxLength: buf.count)
            if n < 0 { return nil }
            if n == 0 { break }
            hasher.update(data: Data(bytes: buf, count: n))
        }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
    }

    static func findCaseInsensitive(dir: URL, name: String) -> URL? {
        let lower = name.lowercased()
        guard let items = try? FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil) else {
            return nil
        }
        return items.first { $0.lastPathComponent.lowercased() == lower }
    }

    static func validateSource(url: URL, resourcesURL: URL?) -> SourceValidation {
        let fm = FileManager.default
        var target = url.standardizedFileURL
        var isDir: ObjCBool = false
        guard fm.fileExists(atPath: target.path, isDirectory: &isDir) else {
            return SourceValidation(path: target.path, ok: false, kind: "missing", summary: "", error: "File or folder does not exist.")
        }

        // If user dropped S3.EXE directly, inspect its parent directory
        if !isDir.boolValue && target.lastPathComponent.lowercased() == "s3.exe" {
            target = target.deletingLastPathComponent()
            isDir = true
        }

        if isDir.boolValue {
            var s3 = findCaseInsensitive(dir: target, name: "S3.EXE")
            if s3 == nil, let appDir = findCaseInsensitive(dir: target, name: "app") {
                s3 = findCaseInsensitive(dir: appDir, name: "S3.EXE")
            }
            guard let s3URL = s3 else {
                return SourceValidation(
                    path: target.path, ok: false, kind: "folder",
                    summary: target.lastPathComponent,
                    error: "No S3.EXE found inside \"\(target.lastPathComponent)\". Pick your extracted Settlers III folder or the GOG setup .exe."
                )
            }
            let accepted = acceptedHashes(resourcesURL: resourcesURL)
            let got = sha256Hex(fileURL: s3URL) ?? ""
            let matchedKnown = accepted.contains(got)
            let matchedPE = !matchedKnown && peMatches160(fileURL: s3URL)
            if !matchedKnown && !matchedPE {
                return SourceValidation(
                    path: target.path, ok: false, kind: "folder",
                    summary: target.lastPathComponent,
                    error: "Found S3.EXE, but it doesn't match Settlers III 1.60 (GOG Ultimate Collection / Gold). Got SHA-256 \(got.prefix(12))…."
                )
            }
            let badge = matchedKnown ? "GOG 1.60" : "1.60 compatible"
            return SourceValidation(
                path: target.path, ok: true, kind: "folder",
                summary: "\(target.lastPathComponent) — S3.EXE verified (\(badge))",
                error: ""
            )
        }

        let nameLower = target.lastPathComponent.lowercased()
        if nameLower.hasSuffix(".exe") {
            let parent = target.deletingLastPathComponent()
            let stem = target.deletingPathExtension().lastPathComponent
            let exactBin = parent.appendingPathComponent("\(stem)-1.bin")
            var binURL: URL? = fm.fileExists(atPath: exactBin.path) ? exactBin : nil
            if binURL == nil, let siblings = try? fm.contentsOfDirectory(at: parent, includingPropertiesForKeys: nil) {
                binURL = siblings.first { $0.lastPathComponent.lowercased().hasSuffix("-1.bin") }
            }
            if nameLower.contains("patch") && binURL == nil {
                return SourceValidation(
                    path: target.path, ok: false, kind: "exe",
                    summary: target.lastPathComponent,
                    error: "That looks like a patch executable rather than the full offline installer. Pick setup_the_settlers_3_-_ultimate_collection_1.60_*.exe."
                )
            }
            guard let bin = binURL else {
                return SourceValidation(
                    path: target.path, ok: false, kind: "exe",
                    summary: target.lastPathComponent,
                    error: "Missing companion *-1.bin archive in \"\(parent.lastPathComponent)\". Download BOTH the .exe and -1.bin files from GOG Offline Backup Game Installers into the same folder."
                )
            }
            let sizeMB = Double((try? fm.attributesOfItem(atPath: bin.path)[.size] as? Int64) ?? 0) / (1024.0 * 1024.0)
            return SourceValidation(
                path: target.path, ok: true, kind: "exe",
                summary: "\(target.lastPathComponent) + \(bin.lastPathComponent) (\(Int(sizeMB.rounded())) MB)",
                error: ""
            )
        }

        return SourceValidation(
            path: target.path, ok: false, kind: "unknown",
            summary: target.lastPathComponent,
            error: "Unsupported file. Choose the GOG offline installer (.exe) or an extracted Settlers III folder containing S3.EXE."
        )
    }
}

// MARK: - ViewModel

@MainActor
final class InstallerViewModel: ObservableObject {
    @Published var phase: InstallPhase = .setup
    @Published var cltReady: Bool = false
    @Published var cltChecking: Bool = true
    @Published var cltInstalling: Bool = false
    @Published var clangPath: String = ""
    @Published var sdkPath: String = ""

    @Published var source: SourceValidation? = nil
    @Published var isDragTargeted: Bool = false

    @Published var locationPreset: InstallLocationPreset = .systemApplications
    @Published var customInstallDir: String = "/Applications"
    @Published var bundleGameData: Bool = true
    @Published var installMaps: Bool = true

    @Published var progress: Double = 0.0
    @Published var activeStage: InstallStage = .extract
    @Published var statusMessage: String = "Preparing installation…"
    @Published var buildLog: String = ""
    @Published var showLog: Bool = false
    @Published var elapsedSeconds: Int = 0
    @Published var installedIcon: NSImage? = nil

    private var buildProcess: Process?
    private var cltPollTimer: Timer?
    private var elapsedTimer: Timer?
    private var installStartDate: Date?

    var resourcesURL: URL? {
        Bundle.main.resourceURL
    }

    var installDirectory: String {
        switch locationPreset {
        case .systemApplications:
            return "/Applications"
        case .userApplications:
            return (NSHomeDirectory() as NSString).appendingPathComponent("Applications")
        case .custom:
            return customInstallDir
        }
    }

    var destinationAppPath: String {
        (installDirectory as NSString).appendingPathComponent("ReSettlered III.app")
    }

    var canInstall: Bool {
        cltReady && (source?.ok == true)
    }

    var displayedStages: [InstallStage] {
        installMaps ? InstallStage.allCases : InstallStage.allCases.filter { $0 != .maps }
    }

    var formattedElapsed: String {
        let mins = elapsedSeconds / 60
        let secs = elapsedSeconds % 60
        return String(format: "%d:%02d", mins, secs)
    }

    init() {
        checkEnvironment()
    }

    func checkEnvironment() {
        cltChecking = true
        DispatchQueue.global(qos: .userInitiated).async {
            let clang = SystemInspector.findClang()
            let sdk = SystemInspector.findSDK()
            let py = SystemInspector.findPython()
            let ready = (clang != nil && sdk != nil && py != nil)
            DispatchQueue.main.async {
                self.clangPath = clang ?? ""
                self.sdkPath = sdk ?? ""
                self.cltReady = ready
                self.cltChecking = false
                if ready {
                    self.cltInstalling = false
                    self.cltPollTimer?.invalidate()
                    self.cltPollTimer = nil
                }
            }
        }
    }

    func triggerCLTInstall() {
        cltInstalling = true
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: "/usr/bin/xcode-select")
        proc.arguments = ["--install"]
        try? proc.run()

        cltPollTimer?.invalidate()
        cltPollTimer = Timer.scheduledTimer(withTimeInterval: 3.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                self?.checkEnvironment()
            }
        }
    }

    func pickGOGInstaller() {
        let panel = NSOpenPanel()
        panel.title = "Select GOG Settlers III Offline Installer (.exe)"
        panel.message = "Choose setup_the_settlers_3_-_ultimate_collection_1.60_*.exe (with its matching -1.bin in the same folder)."
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        if let exeType = UTType(filenameExtension: "exe") {
            panel.allowedContentTypes = [exeType]
        }
        if panel.runModal() == .OK, let url = panel.url {
            selectSource(url: url)
        }
    }

    func pickGameFolder() {
        let panel = NSOpenPanel()
        panel.title = "Select Settlers III Game Folder"
        panel.message = "Choose an extracted Settlers III: Ultimate Collection folder containing S3.EXE."
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.allowsMultipleSelection = false
        if panel.runModal() == .OK, let url = panel.url {
            selectSource(url: url)
        }
    }

    func pickCustomInstallDirectory() {
        let panel = NSOpenPanel()
        panel.title = "Choose Install Location"
        panel.message = "ReSettlered III.app will be installed inside the selected folder."
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.canCreateDirectories = true
        panel.allowsMultipleSelection = false
        if panel.runModal() == .OK, let url = panel.url {
            customInstallDir = url.path
            locationPreset = .custom
        } else if locationPreset == .custom && customInstallDir.isEmpty {
            locationPreset = .systemApplications
        }
    }

    func selectSource(url: URL) {
        let res = resourcesURL
        DispatchQueue.global(qos: .userInitiated).async {
            let result = SystemInspector.validateSource(url: url, resourcesURL: res)
            DispatchQueue.main.async {
                self.source = result
            }
        }
    }

    func startInstall() {
        guard let src = source, src.ok else { return }
        guard let res = resourcesURL else {
            phase = .failed("Installer resources directory could not be located inside the app bundle.")
            return
        }
        guard let python = SystemInspector.findPython() else {
            phase = .failed("Python 3 was not found. Please install Xcode Command Line Tools and retry.")
            return
        }

        let script = res.appendingPathComponent("tools/build_game.py").path
        guard FileManager.default.fileExists(atPath: script) else {
            phase = .failed("Installer build engine missing at \(script).")
            return
        }

        phase = .installing
        progress = 0.01
        activeStage = .extract
        statusMessage = "Starting installation…"
        buildLog = ""
        showLog = false
        elapsedSeconds = 0
        installedIcon = nil
        installStartDate = Date()

        elapsedTimer?.invalidate()
        elapsedTimer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self = self, let start = self.installStartDate else { return }
                self.elapsedSeconds = Int(Date().timeIntervalSince(start))
            }
        }

        var args = [
            "-u",
            script,
            "--resources", res.path,
            "--source", src.path,
            "--dest", destinationAppPath
        ]
        if bundleGameData {
            args.append("--bundle-game-data")
        }
        if installMaps {
            args.append("--install-maps")
        }

        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: python)
        proc.arguments = args
        let pipe = Pipe()
        proc.standardOutput = pipe
        proc.standardError = pipe
        buildProcess = proc

        final class LineAccumulator: @unchecked Sendable {
            private let lock = NSLock()
            private var buffer = ""

            func append(_ chunk: String) -> [String] {
                lock.lock()
                defer { lock.unlock() }
                buffer += chunk
                var lines: [String] = []
                while let nl = buffer.firstIndex(of: "\n") {
                    let line = String(buffer[..<nl]).trimmingCharacters(in: CharacterSet(charactersIn: "\r"))
                    buffer = String(buffer[buffer.index(after: nl)...])
                    lines.append(line)
                }
                return lines
            }

            func drain() -> [String] {
                lock.lock()
                defer { lock.unlock() }
                guard !buffer.isEmpty else { return [] }
                let rem = buffer.split(separator: "\n", omittingEmptySubsequences: false).map {
                    String($0).trimmingCharacters(in: CharacterSet(charactersIn: "\r"))
                }
                buffer = ""
                return rem
            }
        }

        let accumulator = LineAccumulator()
        pipe.fileHandleForReading.readabilityHandler = { [weak self] fh in
            let data = fh.availableData
            if data.isEmpty {
                fh.readabilityHandler = nil
                return
            }
            if let chunk = String(data: data, encoding: .utf8) {
                let lines = accumulator.append(chunk)
                if !lines.isEmpty {
                    Task { @MainActor [weak self] in
                        for line in lines {
                            self?.processBuildOutputLine(line)
                        }
                    }
                }
            }
        }

        proc.terminationHandler = { [weak self] p in
            pipe.fileHandleForReading.readabilityHandler = nil
            let rem = pipe.fileHandleForReading.readDataToEndOfFile()
            var tailLines = accumulator.drain()
            if let tail = String(data: rem, encoding: .utf8), !tail.isEmpty {
                tailLines += tail.split(separator: "\n", omittingEmptySubsequences: false).map {
                    String($0).trimmingCharacters(in: CharacterSet(charactersIn: "\r"))
                }
            }
            let finalLines = tailLines
            let exitCode = p.terminationStatus
            let reason = p.terminationReason
            Task { @MainActor in
                guard let self = self else { return }
                for line in finalLines {
                    self.processBuildOutputLine(line)
                }
                self.elapsedTimer?.invalidate()
                self.elapsedTimer = nil
                self.buildProcess = nil

                if exitCode == 0 {
                    self.progress = 1.0
                    let icnsPath = (self.destinationAppPath as NSString).appendingPathComponent("Contents/Resources/AppIcon.icns")
                    self.installedIcon = NSImage(contentsOfFile: icnsPath) ?? NSWorkspace.shared.icon(forFile: self.destinationAppPath)
                    self.phase = .complete
                } else if exitCode == 130 || reason == .uncaughtSignal {
                    self.phase = .setup
                } else {
                    let lastErr = self.extractErrorSummary()
                    self.showLog = true
                    self.phase = .failed(lastErr)
                }
            }
        }

        do {
            try proc.run()
        } catch {
            elapsedTimer?.invalidate()
            elapsedTimer = nil
            buildProcess = nil
            showLog = true
            phase = .failed("Failed to launch installer engine: \(error.localizedDescription)")
        }
    }

    private func processBuildOutputLine(_ line: String) {
        if line.hasPrefix("@@PROGRESS ") {
            let body = String(line.dropFirst("@@PROGRESS ".count))
            let parts = body.split(separator: "|", maxSplits: 2, omittingEmptySubsequences: false)
            if parts.count == 3 {
                if let val = Double(parts[0]) {
                    progress = max(progress, min(1.0, val))
                }
                activeStage = InstallStage.fromKey(String(parts[1]))
                statusMessage = String(parts[2])
                return
            }
        }
        if !line.isEmpty {
            buildLog += line + "\n"
            if buildLog.count > 120_000 {
                buildLog = String(buildLog.suffix(100_000))
            }
        }
    }

    private func extractErrorSummary() -> String {
        let lines = buildLog.split(separator: "\n").map(String.init)
        if let errLine = lines.last(where: { $0.hasPrefix("ERROR:") }) {
            return String(errLine.dropFirst("ERROR:".count)).trimmingCharacters(in: .whitespaces)
        }
        return lines.last ?? "Installation failed. Expand the build log for details."
    }

    func cancelInstall() {
        buildProcess?.terminate()
    }

    func copyLogToClipboard() {
        let pb = NSPasteboard.general
        pb.clearContents()
        pb.setString(buildLog, forType: .string)
    }

    func launchInstalledApp() {
        let appURL = URL(fileURLWithPath: destinationAppPath)
        let cfg = NSWorkspace.OpenConfiguration()
        cfg.activates = true
        NSWorkspace.shared.openApplication(at: appURL, configuration: cfg) { _, _ in
            DispatchQueue.main.async {
                NSApp.terminate(nil)
            }
        }
    }

    func revealInFinder() {
        NSWorkspace.shared.activateFileViewerSelecting([URL(fileURLWithPath: destinationAppPath)])
    }
}

// MARK: - Views

struct InstallerRootView: View {
    @ObservedObject var vm: InstallerViewModel

    var body: some View {
        VStack(spacing: 0) {
            HeaderView()
            Divider()

            Group {
                switch vm.phase {
                case .setup:
                    SetupView(vm: vm)
                case .installing:
                    InstallingView(vm: vm)
                case .complete:
                    CompleteView(vm: vm)
                case .failed(let message):
                    FailedView(vm: vm, message: message)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(width: 650)
        .frame(minHeight: 540)
    }
}

struct HeaderView: View {
    var appIcon: NSImage {
        if let url = Bundle.main.resourceURL?.appendingPathComponent("AppIcon.icns"),
           let img = NSImage(contentsOf: url) {
            return img
        }
        return NSApp.applicationIconImage
    }

    var body: some View {
        HStack(spacing: 16) {
            Image(nsImage: appIcon)
                .resizable()
                .interpolation(.high)
                .frame(width: 60, height: 60)

            VStack(alignment: .leading, spacing: 3) {
                HStack(spacing: 8) {
                    Text("Install ReSettlered III")
                        .font(.system(size: 20, weight: .bold))
                    Text("Apple Silicon")
                        .font(.system(size: 11, weight: .semibold))
                        .padding(.horizontal, 8)
                        .padding(.vertical, 2)
                        .background(Color.accentColor.opacity(0.14))
                        .foregroundColor(.accentColor)
                        .clipShape(Capsule())
                }
                Text("Native macOS edition of The Settlers III: Ultimate Collection (GOG 1.60)")
                    .font(.system(size: 12.5))
                    .foregroundColor(.secondary)
            }
            Spacer()
        }
        .padding(.horizontal, 24)
        .padding(.vertical, 16)
        .background(Color(nsColor: .windowBackgroundColor))
    }
}

struct SetupView: View {
    @ObservedObject var vm: InstallerViewModel

    var body: some View {
        VStack(spacing: 0) {
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    // 1. System Check Banner
                    cltBanner

                    // 2. Source Drop Zone / Picker
                    VStack(alignment: .leading, spacing: 8) {
                        Text("1. Select Your Copy of The Settlers III")
                            .font(.headline)

                        sourceCard
                    }

                    // 3. Install Options
                    VStack(alignment: .leading, spacing: 8) {
                        Text("2. Install Options")
                            .font(.headline)

                        VStack(alignment: .leading, spacing: 12) {
                            HStack {
                                Text("Install Location")
                                    .font(.system(size: 13, weight: .medium))
                                Spacer()
                                Picker("", selection: $vm.locationPreset) {
                                    ForEach(InstallLocationPreset.allCases) { preset in
                                        Text(preset.label).tag(preset)
                                    }
                                }
                                .pickerStyle(.segmented)
                                .frame(width: 280)
                                .onChange(of: vm.locationPreset) { _, newValue in
                                    if newValue == .custom {
                                        vm.pickCustomInstallDirectory()
                                    }
                                }
                            }

                            Text(vm.destinationAppPath)
                                .font(.system(size: 11.5, design: .monospaced))
                                .foregroundColor(.secondary)
                                .lineLimit(1)
                                .truncationMode(.middle)

                            Divider()

                            Toggle(isOn: $vm.bundleGameData) {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text("Bundle game data inside ReSettlered III.app")
                                        .font(.system(size: 13, weight: .medium))
                                    Text("Creates a single self-contained app (~800 MB). Uncheck to store assets in Application Support.")
                                        .font(.system(size: 11.5))
                                        .foregroundColor(.secondary)
                                }
                            }
                            .toggleStyle(.checkbox)

                            Toggle(isOn: $vm.installMaps) {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text("Install Settlers United starter map pack (12 maps)")
                                        .font(.system(size: 13, weight: .medium))
                                    Text("Downloads 12 balanced skirmish maps into User Maps (skipped safely if offline).")
                                        .font(.system(size: 11.5))
                                        .foregroundColor(.secondary)
                                }
                            }
                            .toggleStyle(.checkbox)
                        }
                        .padding(14)
                        .background(Color(nsColor: .controlBackgroundColor))
                        .cornerRadius(10)
                        .overlay(
                            RoundedRectangle(cornerRadius: 10)
                                .stroke(Color(nsColor: .separatorColor), lineWidth: 1)
                        )
                    }
                }
                .padding(24)
            }

            Divider()

            HStack {
                Text("No copyrighted files are bundled — recompiles locally from your legal GOG copy.")
                    .font(.system(size: 11))
                    .foregroundColor(.secondary)
                Spacer()
                Button("Install ReSettlered III") {
                    vm.startInstall()
                }
                .buttonStyle(.borderedProminent)
                .controlSize(.large)
                .disabled(!vm.canInstall)
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 14)
            .background(Color(nsColor: .windowBackgroundColor))
        }
    }

    @ViewBuilder
    private var cltBanner: some View {
        if vm.cltChecking {
            HStack(spacing: 8) {
                ProgressView().controlSize(.small)
                Text("Checking Apple developer tools…")
                    .font(.system(size: 12.5))
                    .foregroundColor(.secondary)
                Spacer()
            }
            .padding(10)
            .background(Color(nsColor: .controlBackgroundColor))
            .cornerRadius(8)
        } else if vm.cltReady {
            HStack(spacing: 8) {
                Image(systemName: "checkmark.circle.fill")
                    .foregroundColor(.green)
                Text("System ready — Apple C compiler detected (no Homebrew required).")
                    .font(.system(size: 12.5))
                Spacer()
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 9)
            .background(Color.green.opacity(0.08))
            .cornerRadius(8)
            .overlay(
                RoundedRectangle(cornerRadius: 8)
                    .stroke(Color.green.opacity(0.25), lineWidth: 1)
            )
        } else {
            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 8) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .foregroundColor(.orange)
                    Text("Apple Command Line Tools Required (One-Time Setup)")
                        .font(.system(size: 13, weight: .semibold))
                    Spacer()
                }
                Text("ReSettlered III compiles your copy of S3.EXE locally into native Apple Silicon code using Apple's C compiler. Click below to install Apple's Command Line Tools — no Homebrew needed.")
                    .font(.system(size: 12))
                    .foregroundColor(.secondary)
                HStack(spacing: 10) {
                    Button(vm.cltInstalling ? "Waiting for Apple Installer…" : "Install Command Line Tools") {
                        vm.triggerCLTInstall()
                    }
                    .buttonStyle(.borderedProminent)
                    .disabled(vm.cltInstalling)

                    Button("Re-check") {
                        vm.checkEnvironment()
                    }
                    .buttonStyle(.bordered)
                }
            }
            .padding(12)
            .background(Color.orange.opacity(0.10))
            .cornerRadius(10)
            .overlay(
                RoundedRectangle(cornerRadius: 10)
                    .stroke(Color.orange.opacity(0.35), lineWidth: 1)
            )
        }
    }

    @ViewBuilder
    private var sourceCard: some View {
        VStack(spacing: 12) {
            if let src = vm.source {
                HStack(alignment: .top, spacing: 12) {
                    Image(systemName: src.ok ? "checkmark.seal.fill" : "xmark.octagon.fill")
                        .font(.system(size: 26))
                        .foregroundColor(src.ok ? .green : .red)
                        .padding(.top, 2)

                    VStack(alignment: .leading, spacing: 4) {
                        Text(src.ok ? "Valid Settlers III Source Selected" : "Cannot Use Selected Item")
                            .font(.system(size: 13.5, weight: .semibold))
                        Text(src.ok ? src.summary : src.error)
                            .font(.system(size: 12))
                            .foregroundColor(src.ok ? .secondary : .red)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    Spacer()
                }
                HStack(spacing: 10) {
                    Button("Choose GOG Installer (.exe)…") {
                        vm.pickGOGInstaller()
                    }
                    Button("Choose Game Folder…") {
                        vm.pickGameFolder()
                    }
                    Spacer()
                }
            } else {
                Image(systemName: "tray.and.arrow.down")
                    .font(.system(size: 28))
                    .foregroundColor(vm.isDragTargeted ? .accentColor : .secondary)

                Text("Drop your GOG offline installer (.exe) or game folder here")
                    .font(.system(size: 13.5, weight: .medium))

                HStack(spacing: 10) {
                    Button("Choose GOG Installer (.exe)…") {
                        vm.pickGOGInstaller()
                    }
                    .buttonStyle(.borderedProminent)

                    Button("Choose Existing Game Folder…") {
                        vm.pickGameFolder()
                    }
                    .buttonStyle(.bordered)
                }

                Text("From GOG.com → Offline Backup Game Installers, download both the .exe and -1.bin files into the same folder.")
                    .font(.system(size: 11.5))
                    .foregroundColor(.secondary)
                    .multilineTextAlignment(.center)
            }
        }
        .frame(maxWidth: .infinity)
        .padding(16)
        .background(
            vm.isDragTargeted
                ? Color.accentColor.opacity(0.08)
                : Color(nsColor: .controlBackgroundColor)
        )
        .cornerRadius(10)
        .overlay(
            RoundedRectangle(cornerRadius: 10)
                .strokeBorder(
                    vm.isDragTargeted
                        ? Color.accentColor
                        : (vm.source?.ok == true ? Color.green.opacity(0.45) : (vm.source != nil ? Color.red.opacity(0.45) : Color(nsColor: .separatorColor))),
                    style: StrokeStyle(lineWidth: vm.isDragTargeted ? 2 : 1, dash: vm.source == nil ? [6, 4] : [])
                )
        )
        .onDrop(of: [UTType.fileURL], isTargeted: $vm.isDragTargeted) { providers in
            guard let first = providers.first else { return false }
            _ = first.loadObject(ofClass: URL.self) { url, _ in
                if let url = url {
                    Task { @MainActor in
                        vm.selectSource(url: url)
                    }
                }
            }
            return true
        }
    }
}

struct InstallingView: View {
    @ObservedObject var vm: InstallerViewModel

    var body: some View {
        VStack(spacing: 0) {
            VStack(alignment: .leading, spacing: 16) {
                VStack(alignment: .leading, spacing: 6) {
                    HStack {
                        Text(vm.statusMessage)
                            .font(.system(size: 14, weight: .semibold))
                            .lineLimit(1)
                            .truncationMode(.tail)
                        Spacer()
                        Text("\(Int((vm.progress * 100).rounded()))% · \(vm.formattedElapsed)")
                            .font(.system(size: 12, design: .monospaced))
                            .foregroundColor(.secondary)
                    }
                    ProgressView(value: vm.progress, total: 1.0)
                        .progressViewStyle(.linear)
                }

                VStack(alignment: .leading, spacing: 10) {
                    ForEach(vm.displayedStages) { stage in
                        HStack(spacing: 10) {
                            stageIcon(stage)
                                .frame(width: 18, height: 18)
                            Text(stage.title)
                                .font(.system(size: 13, weight: stage == vm.activeStage ? .semibold : .regular))
                                .foregroundColor(stage.order > vm.activeStage.order ? .secondary : .primary)
                            Spacer()
                        }
                    }
                }
                .padding(14)
                .background(Color(nsColor: .controlBackgroundColor))
                .cornerRadius(10)
                .overlay(
                    RoundedRectangle(cornerRadius: 10)
                        .stroke(Color(nsColor: .separatorColor), lineWidth: 1)
                )

                DisclosureGroup("Build Log", isExpanded: $vm.showLog) {
                    BuildLogView(text: vm.buildLog, onCopy: vm.copyLogToClipboard)
                        .frame(height: 150)
                        .padding(.top, 6)
                }
                .font(.system(size: 12.5, weight: .medium))

                Spacer(minLength: 0)
            }
            .padding(24)

            Divider()

            HStack {
                Text("Compiling native Apple Silicon code from your Settlers III installation…")
                    .font(.system(size: 11.5))
                    .foregroundColor(.secondary)
                Spacer()
                Button("Cancel") {
                    vm.cancelInstall()
                }
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 14)
        }
    }

    @ViewBuilder
    private func stageIcon(_ stage: InstallStage) -> some View {
        if stage.order < vm.activeStage.order {
            Image(systemName: "checkmark.circle.fill")
                .foregroundColor(.green)
        } else if stage == vm.activeStage {
            ProgressView()
                .controlSize(.small)
        } else {
            Image(systemName: "circle")
                .foregroundColor(.secondary.opacity(0.45))
        }
    }
}

struct CompleteView: View {
    @ObservedObject var vm: InstallerViewModel

    var body: some View {
        VStack(spacing: 0) {
            VStack(spacing: 16) {
                Spacer(minLength: 8)

                ZStack(alignment: .bottomTrailing) {
                    if let icon = vm.installedIcon {
                        Image(nsImage: icon)
                            .resizable()
                            .interpolation(.high)
                            .frame(width: 96, height: 96)
                    } else {
                        Image(systemName: "app.badge.checkmark.fill")
                            .font(.system(size: 64))
                            .foregroundColor(.green)
                    }
                    Image(systemName: "checkmark.circle.fill")
                        .font(.system(size: 28))
                        .foregroundColor(.green)
                        .background(Circle().fill(Color(nsColor: .windowBackgroundColor)).padding(2))
                        .offset(x: 4, y: 4)
                }

                Text("ReSettlered III is Ready!")
                    .font(.system(size: 22, weight: .bold))

                Text("Installed in \(vm.formattedElapsed) to:\n\(vm.destinationAppPath)")
                    .font(.system(size: 12.5))
                    .foregroundColor(.secondary)
                    .multilineTextAlignment(.center)

                VStack(alignment: .leading, spacing: 6) {
                    Label("Press ⌘, anytime (including in-game) to open the 5-tab Options menu.", systemImage: "slider.horizontal.3")
                    Label("Use two-finger trackpad scroll or WASD to pan, pinch to zoom, and double-click a unit to select all nearby units of the same type.", systemImage: "hand.draw")
                    Label("Saves, settings.ini, and logs are stored in ~/Library/Application Support/ReSettlered3.", systemImage: "folder")
                }
                .font(.system(size: 12))
                .foregroundColor(.secondary)
                .padding(14)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(Color(nsColor: .controlBackgroundColor))
                .cornerRadius(10)

                Spacer(minLength: 8)
            }
            .padding(24)

            Divider()

            HStack(spacing: 10) {
                Button("Show in Finder") {
                    vm.revealInFinder()
                }
                Spacer()
                Button("Quit") {
                    NSApp.terminate(nil)
                }
                Button("Launch ReSettlered III") {
                    vm.launchInstalledApp()
                }
                .buttonStyle(.borderedProminent)
                .controlSize(.large)
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 14)
        }
    }
}

struct FailedView: View {
    @ObservedObject var vm: InstallerViewModel
    let message: String

    var body: some View {
        VStack(spacing: 0) {
            VStack(alignment: .leading, spacing: 14) {
                HStack(alignment: .top, spacing: 12) {
                    Image(systemName: "xmark.octagon.fill")
                        .font(.system(size: 32))
                        .foregroundColor(.red)
                    VStack(alignment: .leading, spacing: 4) {
                        Text("Installation Failed")
                            .font(.system(size: 17, weight: .bold))
                        Text(message)
                            .font(.system(size: 12.5))
                            .foregroundColor(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    Spacer()
                }
                .padding(14)
                .background(Color.red.opacity(0.08))
                .cornerRadius(10)
                .overlay(
                    RoundedRectangle(cornerRadius: 10)
                        .stroke(Color.red.opacity(0.3), lineWidth: 1)
                )

                Text("Build Log")
                    .font(.system(size: 12.5, weight: .semibold))
                BuildLogView(text: vm.buildLog, onCopy: vm.copyLogToClipboard)
                    .frame(maxHeight: .infinity)
            }
            .padding(24)

            Divider()

            HStack {
                Button("Copy Log") {
                    vm.copyLogToClipboard()
                }
                Spacer()
                Button("Back to Setup") {
                    vm.phase = .setup
                }
                .buttonStyle(.borderedProminent)
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 14)
        }
    }
}

struct BuildLogView: View {
    let text: String
    let onCopy: () -> Void

    var body: some View {
        ZStack(alignment: .topTrailing) {
            ScrollViewReader { proxy in
                ScrollView {
                    Text(text.isEmpty ? "Waiting for output…" : text)
                        .font(.system(size: 11, design: .monospaced))
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .textSelection(.enabled)
                        .padding(8)
                        .id("logBottom")
                }
                .background(Color(nsColor: .textBackgroundColor))
                .cornerRadius(8)
                .overlay(
                    RoundedRectangle(cornerRadius: 8)
                        .stroke(Color(nsColor: .separatorColor), lineWidth: 1)
                )
                .onChange(of: text) { _, _ in
                    proxy.scrollTo("logBottom", anchor: .bottom)
                }
            }

            if !text.isEmpty {
                Button(action: onCopy) {
                    Image(systemName: "doc.on.doc")
                        .font(.system(size: 11))
                }
                .buttonStyle(.bordered)
                .controlSize(.mini)
                .help("Copy Build Log")
                .padding(6)
            }
        }
    }
}

// MARK: - App Entry Point

final class AppDelegate: NSObject, NSApplicationDelegate {
    var onWillTerminate: (() -> Void)?

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.regular)
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationWillTerminate(_ notification: Notification) {
        onWillTerminate?()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }
}

@main
struct ReSettleredInstallerApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) var appDelegate
    @StateObject private var vm = InstallerViewModel()

    var body: some Scene {
        WindowGroup("Install ReSettlered III") {
            InstallerRootView(vm: vm)
                .onAppear {
                    appDelegate.onWillTerminate = { [weak vm] in
                        vm?.cancelInstall()
                    }
                }
        }
        .windowResizability(.contentSize)
        .commands {
            CommandGroup(replacing: .newItem) {}
        }
    }
}
