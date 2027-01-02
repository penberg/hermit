import AppKit
import Foundation
import Observation

// MARK: - Immutable Scene Snapshots (produced by Hermit core, consumed on MainActor)

enum CenterMode: Equatable, Sendable {
  case map
  case code
}

struct RailModuleItem: Identifiable, Equatable, Sendable {
  let id: Int32
  let name: String
  let dotColor: Int32
  let active: Bool
}

struct RailGroupItem: Identifiable, Equatable, Sendable {
  let id: Int
  let label: String
  var modules: [RailModuleItem]
}

struct RailSnapshot: Equatable, Sendable {
  var mapAllActive: Bool = true
  var groups: [RailGroupItem] = []

  var isEmpty: Bool {
    groups.allSatisfy { $0.modules.isEmpty }
  }
}

struct MapLane: Equatable, Sendable {
  let x: CGFloat
  let y: CGFloat
  let w: CGFloat
  let h: CGFloat
  let label: String
  let active: Bool
}

struct MapEdge: Equatable, Sendable {
  let x1: CGFloat
  let y1: CGFloat
  let x2: CGFloat
  let y2: CGFloat
  let style: Int32 // 0 dim, 1 up, 2 down
  let sameRow: Bool
}

struct MapNode: Equatable, Sendable {
  let modId: Int32
  let x: CGFloat
  let y: CGFloat
  let w: CGFloat
  let h: CGFloat
  let title: String
  let sub: String
  let dotColor: Int32
  let highlightKind: Int32 // 0 norm, 1 focus, 2 up, 3 down
  let dimmed: Bool
}

struct MapSceneSnapshot: Equatable, Sendable {
  var totalW: CGFloat = 640
  var totalH: CGFloat = 420
  var focusModId: Int32 = -1
  var lanes: [MapLane] = []
  var edges: [MapEdge] = []
  var nodes: [MapNode] = []
  var generation: UInt64 = 0
}

struct CodeSnapshot: Equatable, Sendable {
  var modId: Int32 = -1
  var path: String = ""
  var source: String = ""
  var hlLine: Int32 = 0
  var generation: UInt64 = 0
}

struct InspectorPill: Identifiable, Equatable, Sendable {
  let id: Int
  let label: String
  let actKind: Int32
  let actId: Int32
  let color: Int32
}

enum InspectorBlock: Identifiable, Equatable, Sendable {
  case doc(id: Int, text: String)
  case section(id: Int, title: String)
  case pills(id: Int, items: [InspectorPill])
  case item(id: Int, prefix: String, label: String, color: Int32, actKind: Int32, actId: Int32)
  case clause(id: Int, prefix: String, expr: String, color: Int32)

  var id: Int {
    switch self {
    case .doc(let id, _): return id
    case .section(let id, _): return id
    case .pills(let id, _): return id
    case .item(let id, _, _, _, _, _): return id
    case .clause(let id, _, _, _): return id
    }
  }
}

struct InspectorSnapshot: Equatable, Sendable {
  var title: String = ""
  var sub: String = ""
  var actionKind: Int32 = GROT_ACT_NONE
  var actionId: Int32 = -1
  var actionLabel: String = ""
  var blocks: [InspectorBlock] = []
}

struct PaletteEntry: Identifiable, Equatable, Sendable {
  let id: Int
  let tag: String
  let name: String
  let sub: String
  let actKind: Int32
  let actId: Int32
}

struct FrameUpdate: Sendable {
  var rail: RailSnapshot?
  var centerMode: CenterMode?
  var mapScene: MapSceneSnapshot?
  var codeDoc: CodeSnapshot?
  var inspector: InspectorSnapshot?
}

enum MapZoomCommand: Equatable {
  case zoomIn
  case zoomOut
  case resetFit
  case actualSize
}

struct SavedMapCamera: Equatable {
  var x: CGFloat
  var y: CGFloat
  var zoom: CGFloat
  var userAdjusted: Bool
  var totalW: CGFloat
  var totalH: CGFloat
}

// MARK: - MainActor Observable App Store

@MainActor
@Observable
final class GrotModel {
  static let shared = GrotModel()

  var workspaceTitle: String = ""
  var rail: RailSnapshot = RailSnapshot()
  var centerMode: CenterMode = .map
  var mapScene: MapSceneSnapshot = MapSceneSnapshot()
  var codeDoc: CodeSnapshot = CodeSnapshot()
  var inspector: InspectorSnapshot = InspectorSnapshot()
  var palette: [PaletteEntry] = []

  var isPaletteOpen: Bool = false
  var isSidebarVisible: Bool = true
  var isInspectorVisible: Bool = true
  var isLoadingWorkspace: Bool = false

  var zoomPercent: Int = 100
  var zoomCommand: MapZoomCommand?
  var zoomCommandNonce: UInt64 = 0
  var cameraResetNonce: UInt64 = 0
  var savedMapCamera: SavedMapCamera?

  var hasWorkspace: Bool {
    !rail.isEmpty || !mapScene.nodes.isEmpty
  }

  var displayWorkspaceName: String {
    workspaceTitle.isEmpty ? "Open Folder" : workspaceTitle
  }

  var windowTitle: String {
    workspaceTitle.isEmpty ? "grot" : "\(workspaceTitle) — grot"
  }

  func applyTitle(_ title: String) {
    workspaceTitle = title
    savedMapCamera = nil
    cameraResetNonce &+= 1
    if let window = NSApp.windows.first(where: { $0.canBecomeMain }) {
      window.title = windowTitle
    }
  }

  func applyFrame(_ update: FrameUpdate) {
    if let rail = update.rail {
      self.rail = rail
    }
    if let mode = update.centerMode {
      self.centerMode = mode
    }
    if let map = update.mapScene {
      self.mapScene = map
    }
    if let code = update.codeDoc {
      self.codeDoc = code
    }
    if let insp = update.inspector {
      self.inspector = insp
    }
    isLoadingWorkspace = false
  }

  func applyPalette(_ entries: [PaletteEntry]) {
    palette = entries
  }

  // MARK: - User Actions -> Hermit Core Events

  func selectAll() {
    GrotRuntime.shared.pushEvent(kind: GROT_EV_SELECT_ALL)
  }

  func selectModule(_ modId: Int32) {
    GrotRuntime.shared.pushEvent(kind: GROT_EV_SELECT_MOD, arg0: modId)
  }

  func openFile(modId: Int32, line: Int32 = 0) {
    GrotRuntime.shared.pushEvent(kind: GROT_EV_OPEN_FILE, arg0: modId, arg1: line)
  }

  func openType(_ typeId: Int32) {
    GrotRuntime.shared.pushEvent(kind: GROT_EV_OPEN_TYPE, arg0: typeId)
  }

  func openFunction(_ fnId: Int32) {
    GrotRuntime.shared.pushEvent(kind: GROT_EV_OPEN_FN, arg0: fnId)
  }

  func backToMap() {
    GrotRuntime.shared.pushEvent(kind: GROT_EV_BACK_TO_MAP)
  }

  func reloadWorkspace() {
    guard hasWorkspace else { return }
    isLoadingWorkspace = true
    GrotRuntime.shared.pushEvent(kind: GROT_EV_RELOAD_WS)
  }

  func openFolder(path: String) {
    guard !path.isEmpty else { return }
    isLoadingWorkspace = true
    isPaletteOpen = false
    GrotRuntime.shared.pushEvent(kind: GROT_EV_OPEN_FOLDER, text: path)
  }

  func dispatchAction(kind: Int32, id: Int32) {
    switch kind {
    case GROT_ACT_MOD:  selectModule(id)
    case GROT_ACT_TYPE: openType(id)
    case GROT_ACT_FN:   openFunction(id)
    case GROT_ACT_FILE: openFile(modId: id, line: 0)
    default: break
    }
  }

  func presentOpenFolderPanel() {
    let panel = NSOpenPanel()
    panel.title = "Open Hermit Folder"
    panel.prompt = "Open"
    panel.canChooseDirectories = true
    panel.canChooseFiles = true
    panel.allowsMultipleSelection = false
    panel.showsHiddenFiles = false
    if let window = NSApp.keyWindow ?? NSApp.mainWindow {
      panel.beginSheetModal(for: window) { [weak self] response in
        guard response == .OK, let url = panel.url else { return }
        Task { @MainActor in
          self?.openFolder(path: url.path)
        }
      }
    } else if panel.runModal() == .OK, let url = panel.url {
      openFolder(path: url.path)
    }
  }

  func openPalette() {
    guard hasWorkspace else { return }
    isPaletteOpen = true
  }

  func closePalette() {
    isPaletteOpen = false
  }

  func handleEscape() -> Bool {
    if isPaletteOpen {
      isPaletteOpen = false
      return true
    }
    if centerMode == .code {
      backToMap()
      return true
    }
    if mapScene.focusModId >= 0 {
      selectAll()
      return true
    }
    return false
  }

  func sendZoomCommand(_ cmd: MapZoomCommand) {
    zoomCommand = cmd
    zoomCommandNonce &+= 1
  }
}
