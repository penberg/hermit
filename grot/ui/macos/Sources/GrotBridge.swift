import AppKit
import Foundation

// MARK: - Single-Threaded Thread-0 AppKit Event Bridge (`grot/ui/ui.h`)

struct QueuedCoreEvent {
  let kind: Int32
  let arg0: Int32
  let arg1: Int32
  let textBytes: [UInt8]
}

@MainActor
final class GrotRuntime {
  static let shared = GrotRuntime()

  private var appDelegate: GrotAppDelegate?
  private var uiInitialized: Bool = false
  private var quitRequested: Bool = false

  private var eventQueue: [QueuedCoreEvent] = []
  private var currentEvent = QueuedCoreEvent(kind: GROT_EV_NONE, arg0: 0, arg1: 0, textBytes: [])

  // Frame batching state (all mutated on Thread 0 / MainActor).
  private var inFrame: Bool = false
  private var stagedFrame = FrameUpdate()
  private var stagedRail = RailSnapshot()
  private var stagedMap = MapSceneSnapshot()
  private var stagedInsp = InspectorSnapshot()
  private var stagedPills: [InspectorPill]?
  private var nextInspBlockId: Int = 0
  private var nextInspPillId: Int = 0
  private var stagedPalette: [PaletteEntry] = []
  private var mapGen: UInt64 = 0
  private var codeGen: UInt64 = 0

  // MARK: - Event Queue & AppKit Wakeup

  private func postWakeupEvent() {
    guard uiInitialized else { return }
    let ev = NSEvent.otherEvent(
      with: .applicationDefined,
      location: .zero,
      modifierFlags: [],
      timestamp: 0,
      windowNumber: 0,
      context: nil,
      subtype: 0,
      data1: 0,
      data2: 0
    )
    if let ev {
      NSApplication.shared.postEvent(ev, atStart: false)
    }
  }

  func pushEvent(kind: Int32, arg0: Int32 = 0, arg1: Int32 = 0, text: String? = nil) {
    let bytes: [UInt8] = text.map { Array($0.utf8) } ?? []
    eventQueue.append(QueuedCoreEvent(kind: kind, arg0: arg0, arg1: arg1, textBytes: bytes))
    postWakeupEvent()
  }

  func requestQuit() {
    guard !quitRequested else { return }
    quitRequested = true
    eventQueue.append(QueuedCoreEvent(kind: GROT_EV_QUIT, arg0: 0, arg1: 0, textBytes: []))
    postWakeupEvent()
  }

  // MARK: - Hermit Core Callbacks (Thread 0 / MainActor)

  fileprivate func onInit(title: String) -> Int32 {
    quitRequested = false
    eventQueue.removeAll()
    let app = NSApplication.shared
    app.setActivationPolicy(.regular)
    let delegate = GrotAppDelegate(initialTitle: title)
    self.appDelegate = delegate
    app.delegate = delegate
    uiInitialized = true
    app.finishLaunching()
    app.activate(ignoringOtherApps: true)
    return 1
  }

  fileprivate func onShutdown() {
    appDelegate?.teardown()
    appDelegate = nil
    uiInitialized = false
  }

  fileprivate func onSetTitle(_ title: String) {
    GrotModel.shared.applyTitle(title)
  }

  fileprivate func onFrameBegin() {
    inFrame = true
    stagedFrame = FrameUpdate()
  }

  fileprivate func onFrameEnd() {
    let frame = stagedFrame
    stagedFrame = FrameUpdate()
    inFrame = false
    GrotModel.shared.applyFrame(frame)
  }

  fileprivate func onPollEvent() -> Int32 {
    let app = NSApplication.shared
    while eventQueue.isEmpty && !quitRequested {
      autoreleasepool {
        if let event = app.nextEvent(
          matching: .any,
          until: .distantFuture,
          inMode: .default,
          dequeue: true
        ) {
          app.sendEvent(event)
          app.updateWindows()
        }
      }
    }
    if !eventQueue.isEmpty {
      currentEvent = eventQueue.removeFirst()
      return currentEvent.kind
    }
    return GROT_EV_QUIT
  }

  fileprivate func eventArg0() -> Int32 { currentEvent.arg0 }
  fileprivate func eventArg1() -> Int32 { currentEvent.arg1 }
  fileprivate func eventTextLen() -> size_t { size_t(currentEvent.textBytes.count) }
  fileprivate func eventTextByte(_ idx: size_t) -> UInt8 {
    let i = Int(idx)
    guard i >= 0 && i < currentEvent.textBytes.count else { return 0 }
    return currentEvent.textBytes[i]
  }

  // Rail
  fileprivate func onRailBegin(mapAllActive: Bool) {
    stagedRail = RailSnapshot(mapAllActive: mapAllActive, groups: [])
  }

  fileprivate func onRailGroup(label: String) {
    stagedRail.groups.append(RailGroupItem(id: stagedRail.groups.count, label: label, modules: []))
  }

  fileprivate func onRailMod(modId: Int32, name: String, dotColor: Int32, active: Bool) {
    if stagedRail.groups.isEmpty {
      stagedRail.groups.append(RailGroupItem(id: 0, label: "root", modules: []))
    }
    stagedRail.groups[stagedRail.groups.count - 1].modules.append(
      RailModuleItem(id: modId, name: name, dotColor: dotColor, active: active)
    )
  }

  fileprivate func onRailEnd() {
    let rail = stagedRail
    if inFrame {
      stagedFrame.rail = rail
    } else {
      GrotModel.shared.applyFrame(FrameUpdate(rail: rail))
    }
  }

  // Map
  fileprivate func onMapBegin(totalW: Int32, totalH: Int32, focusModId: Int32) {
    mapGen &+= 1
    stagedMap = MapSceneSnapshot(
      totalW: CGFloat(max(totalW, 1)),
      totalH: CGFloat(max(totalH, 1)),
      focusModId: focusModId,
      lanes: [],
      edges: [],
      nodes: [],
      generation: mapGen
    )
  }

  fileprivate func onMapLane(x: Int32, y: Int32, w: Int32, h: Int32, label: String, active: Bool) {
    stagedMap.lanes.append(
      MapLane(x: CGFloat(x), y: CGFloat(y), w: CGFloat(w), h: CGFloat(h), label: label, active: active)
    )
  }

  fileprivate func onMapEdge(x1: Int32, y1: Int32, x2: Int32, y2: Int32, style: Int32, sameRow: Bool) {
    stagedMap.edges.append(
      MapEdge(
        x1: CGFloat(x1), y1: CGFloat(y1),
        x2: CGFloat(x2), y2: CGFloat(y2),
        style: style, sameRow: sameRow
      )
    )
  }

  fileprivate func onMapNode(
    modId: Int32, x: Int32, y: Int32, w: Int32, h: Int32,
    title: String, sub: String, dotColor: Int32, highlightKind: Int32, dimmed: Bool
  ) {
    stagedMap.nodes.append(
      MapNode(
        modId: modId,
        x: CGFloat(x), y: CGFloat(y), w: CGFloat(w), h: CGFloat(h),
        title: title, sub: sub,
        dotColor: dotColor, highlightKind: highlightKind, dimmed: dimmed
      )
    )
  }

  fileprivate func onMapEnd() {
    let map = stagedMap
    if inFrame {
      stagedFrame.centerMode = .map
      stagedFrame.mapScene = map
    } else {
      GrotModel.shared.applyFrame(FrameUpdate(centerMode: .map, mapScene: map))
    }
  }

  // Code Viewer
  fileprivate func onCodeShow(modId: Int32, path: String, source: String, hlLine: Int32) {
    codeGen &+= 1
    let doc = CodeSnapshot(modId: modId, path: path, source: source, hlLine: hlLine, generation: codeGen)
    if inFrame {
      stagedFrame.centerMode = .code
      stagedFrame.codeDoc = doc
    } else {
      GrotModel.shared.applyFrame(FrameUpdate(centerMode: .code, codeDoc: doc))
    }
  }

  // Inspector
  fileprivate func onInspBegin(
    title: String, sub: String,
    actionKind: Int32, actionId: Int32, actionLabel: String
  ) {
    nextInspBlockId = 0
    nextInspPillId = 0
    stagedPills = nil
    stagedInsp = InspectorSnapshot(
      title: title, sub: sub,
      actionKind: actionKind, actionId: actionId, actionLabel: actionLabel,
      blocks: []
    )
  }

  fileprivate func onInspDoc(_ text: String) {
    let id = nextInspBlockId; nextInspBlockId += 1
    stagedInsp.blocks.append(.doc(id: id, text: text))
  }

  fileprivate func onInspSection(_ title: String) {
    let id = nextInspBlockId; nextInspBlockId += 1
    stagedInsp.blocks.append(.section(id: id, title: title))
  }

  fileprivate func onInspPillsBegin() {
    stagedPills = []
  }

  fileprivate func onInspPill(label: String, actKind: Int32, actId: Int32, color: Int32) {
    guard stagedPills != nil else { return }
    let id = nextInspPillId; nextInspPillId += 1
    stagedPills?.append(InspectorPill(id: id, label: label, actKind: actKind, actId: actId, color: color))
  }

  fileprivate func onInspPillsEnd() {
    guard let pills = stagedPills else { return }
    let id = nextInspBlockId; nextInspBlockId += 1
    stagedInsp.blocks.append(.pills(id: id, items: pills))
    stagedPills = nil
  }

  fileprivate func onInspItem(
    prefix: String, label: String, color: Int32, actKind: Int32, actId: Int32
  ) {
    let id = nextInspBlockId; nextInspBlockId += 1
    stagedInsp.blocks.append(
      .item(id: id, prefix: prefix, label: label, color: color, actKind: actKind, actId: actId)
    )
  }

  fileprivate func onInspClause(prefix: String, expr: String, color: Int32) {
    let id = nextInspBlockId; nextInspBlockId += 1
    stagedInsp.blocks.append(.clause(id: id, prefix: prefix, expr: expr, color: color))
  }

  fileprivate func onInspEnd() {
    let insp = stagedInsp
    if inFrame {
      stagedFrame.inspector = insp
    } else {
      GrotModel.shared.applyFrame(FrameUpdate(inspector: insp))
    }
  }

  // Command Palette
  fileprivate func onPaletteBegin() {
    stagedPalette = []
  }

  fileprivate func onPaletteItem(
    tag: String, name: String, sub: String, actKind: Int32, actId: Int32
  ) {
    let id = stagedPalette.count
    stagedPalette.append(PaletteEntry(id: id, tag: tag, name: name, sub: sub, actKind: actKind, actId: actId))
  }

  fileprivate func onPaletteEnd() {
    GrotModel.shared.applyPalette(stagedPalette)
  }
}

// MARK: - Helper to decode UTF-8 slices from Hermit

private func sliceString(_ ptr: UnsafeMutableRawPointer?, _ len: size_t) -> String {
  guard let ptr, len > 0 else { return "" }
  let bytes = UnsafeBufferPointer(start: ptr.assumingMemoryBound(to: UInt8.self), count: Int(len))
  return String(decoding: bytes, as: UTF8.self)
}

// MARK: - C ABI Exports (`grot/ui/ui.h`)

@_cdecl("grot_ui_init")
func swift_grot_ui_init(_ titlePtr: UnsafeMutableRawPointer?, _ titleLen: size_t) -> Int32 {
  let title = sliceString(titlePtr, titleLen)
  return MainActor.assumeIsolated { GrotRuntime.shared.onInit(title: title) }
}

@_cdecl("grot_ui_shutdown")
func swift_grot_ui_shutdown() {
  MainActor.assumeIsolated { GrotRuntime.shared.onShutdown() }
}

@_cdecl("grot_ui_set_title")
func swift_grot_ui_set_title(_ titlePtr: UnsafeMutableRawPointer?, _ titleLen: size_t) {
  let title = sliceString(titlePtr, titleLen)
  MainActor.assumeIsolated { GrotRuntime.shared.onSetTitle(title) }
}

@_cdecl("grot_ui_frame_begin")
func swift_grot_ui_frame_begin() {
  MainActor.assumeIsolated { GrotRuntime.shared.onFrameBegin() }
}

@_cdecl("grot_ui_frame_end")
func swift_grot_ui_frame_end() {
  MainActor.assumeIsolated { GrotRuntime.shared.onFrameEnd() }
}

@_cdecl("grot_ui_poll_event")
func swift_grot_ui_poll_event() -> Int32 {
  MainActor.assumeIsolated { GrotRuntime.shared.onPollEvent() }
}

@_cdecl("grot_ui_event_arg0")
func swift_grot_ui_event_arg0() -> Int32 {
  MainActor.assumeIsolated { GrotRuntime.shared.eventArg0() }
}

@_cdecl("grot_ui_event_arg1")
func swift_grot_ui_event_arg1() -> Int32 {
  MainActor.assumeIsolated { GrotRuntime.shared.eventArg1() }
}

@_cdecl("grot_ui_event_text_len")
func swift_grot_ui_event_text_len() -> size_t {
  MainActor.assumeIsolated { GrotRuntime.shared.eventTextLen() }
}

@_cdecl("grot_ui_event_text_byte")
func swift_grot_ui_event_text_byte(_ idx: size_t) -> UInt8 {
  MainActor.assumeIsolated { GrotRuntime.shared.eventTextByte(idx) }
}

@_cdecl("grot_ui_rail_begin")
func swift_grot_ui_rail_begin(_ mapAllActive: Int32) {
  MainActor.assumeIsolated { GrotRuntime.shared.onRailBegin(mapAllActive: mapAllActive != 0) }
}

@_cdecl("grot_ui_rail_group")
func swift_grot_ui_rail_group(_ labelPtr: UnsafeMutableRawPointer?, _ labelLen: size_t) {
  let label = sliceString(labelPtr, labelLen)
  MainActor.assumeIsolated { GrotRuntime.shared.onRailGroup(label: label) }
}

@_cdecl("grot_ui_rail_mod")
func swift_grot_ui_rail_mod(
  _ modId: Int32,
  _ namePtr: UnsafeMutableRawPointer?, _ nameLen: size_t,
  _ dotColor: Int32, _ active: Int32
) {
  let name = sliceString(namePtr, nameLen)
  MainActor.assumeIsolated {
    GrotRuntime.shared.onRailMod(
      modId: modId,
      name: name,
      dotColor: dotColor,
      active: active != 0
    )
  }
}

@_cdecl("grot_ui_rail_end")
func swift_grot_ui_rail_end() {
  MainActor.assumeIsolated { GrotRuntime.shared.onRailEnd() }
}

@_cdecl("grot_ui_map_begin")
func swift_grot_ui_map_begin(_ totalW: Int32, _ totalH: Int32, _ focusModId: Int32) {
  MainActor.assumeIsolated {
    GrotRuntime.shared.onMapBegin(totalW: totalW, totalH: totalH, focusModId: focusModId)
  }
}

@_cdecl("grot_ui_map_lane")
func swift_grot_ui_map_lane(
  _ x: Int32, _ y: Int32, _ w: Int32, _ h: Int32,
  _ labelPtr: UnsafeMutableRawPointer?, _ labelLen: size_t,
  _ active: Int32
) {
  let label = sliceString(labelPtr, labelLen)
  MainActor.assumeIsolated {
    GrotRuntime.shared.onMapLane(x: x, y: y, w: w, h: h, label: label, active: active != 0)
  }
}

@_cdecl("grot_ui_map_edge")
func swift_grot_ui_map_edge(
  _ x1: Int32, _ y1: Int32, _ x2: Int32, _ y2: Int32,
  _ style: Int32, _ sameRow: Int32
) {
  MainActor.assumeIsolated {
    GrotRuntime.shared.onMapEdge(x1: x1, y1: y1, x2: x2, y2: y2, style: style, sameRow: sameRow != 0)
  }
}

@_cdecl("grot_ui_map_node")
func swift_grot_ui_map_node(
  _ modId: Int32, _ x: Int32, _ y: Int32, _ w: Int32, _ h: Int32,
  _ titlePtr: UnsafeMutableRawPointer?, _ titleLen: size_t,
  _ subPtr: UnsafeMutableRawPointer?, _ subLen: size_t,
  _ dotColor: Int32, _ highlightKind: Int32, _ dimmed: Int32
) {
  let title = sliceString(titlePtr, titleLen)
  let sub = sliceString(subPtr, subLen)
  MainActor.assumeIsolated {
    GrotRuntime.shared.onMapNode(
      modId: modId, x: x, y: y, w: w, h: h,
      title: title, sub: sub,
      dotColor: dotColor, highlightKind: highlightKind, dimmed: dimmed != 0
    )
  }
}

@_cdecl("grot_ui_map_end")
func swift_grot_ui_map_end() {
  MainActor.assumeIsolated { GrotRuntime.shared.onMapEnd() }
}

@_cdecl("grot_ui_code_show")
func swift_grot_ui_code_show(
  _ modId: Int32,
  _ pathPtr: UnsafeMutableRawPointer?, _ pathLen: size_t,
  _ sourcePtr: UnsafeMutableRawPointer?, _ sourceLen: size_t,
  _ hlLine: Int32
) {
  let path = sliceString(pathPtr, pathLen)
  let source = sliceString(sourcePtr, sourceLen)
  MainActor.assumeIsolated {
    GrotRuntime.shared.onCodeShow(modId: modId, path: path, source: source, hlLine: hlLine)
  }
}

@_cdecl("grot_ui_insp_begin")
func swift_grot_ui_insp_begin(
  _ titlePtr: UnsafeMutableRawPointer?, _ titleLen: size_t,
  _ subPtr: UnsafeMutableRawPointer?, _ subLen: size_t,
  _ actionKind: Int32, _ actionId: Int32,
  _ actionLblPtr: UnsafeMutableRawPointer?, _ actionLblLen: size_t
) {
  let title = sliceString(titlePtr, titleLen)
  let sub = sliceString(subPtr, subLen)
  let actionLabel = sliceString(actionLblPtr, actionLblLen)
  MainActor.assumeIsolated {
    GrotRuntime.shared.onInspBegin(
      title: title, sub: sub,
      actionKind: actionKind, actionId: actionId, actionLabel: actionLabel
    )
  }
}

@_cdecl("grot_ui_insp_doc")
func swift_grot_ui_insp_doc(_ textPtr: UnsafeMutableRawPointer?, _ textLen: size_t) {
  let text = sliceString(textPtr, textLen)
  MainActor.assumeIsolated { GrotRuntime.shared.onInspDoc(text) }
}

@_cdecl("grot_ui_insp_section")
func swift_grot_ui_insp_section(_ titlePtr: UnsafeMutableRawPointer?, _ titleLen: size_t) {
  let title = sliceString(titlePtr, titleLen)
  MainActor.assumeIsolated { GrotRuntime.shared.onInspSection(title) }
}

@_cdecl("grot_ui_insp_pills_begin")
func swift_grot_ui_insp_pills_begin() {
  MainActor.assumeIsolated { GrotRuntime.shared.onInspPillsBegin() }
}

@_cdecl("grot_ui_insp_pill")
func swift_grot_ui_insp_pill(
  _ labelPtr: UnsafeMutableRawPointer?, _ labelLen: size_t,
  _ actKind: Int32, _ actId: Int32, _ color: Int32
) {
  let label = sliceString(labelPtr, labelLen)
  MainActor.assumeIsolated {
    GrotRuntime.shared.onInspPill(label: label, actKind: actKind, actId: actId, color: color)
  }
}

@_cdecl("grot_ui_insp_pills_end")
func swift_grot_ui_insp_pills_end() {
  MainActor.assumeIsolated { GrotRuntime.shared.onInspPillsEnd() }
}

@_cdecl("grot_ui_insp_item")
func swift_grot_ui_insp_item(
  _ prefixPtr: UnsafeMutableRawPointer?, _ prefixLen: size_t,
  _ labelPtr: UnsafeMutableRawPointer?, _ labelLen: size_t,
  _ color: Int32, _ actKind: Int32, _ actId: Int32
) {
  let prefix = sliceString(prefixPtr, prefixLen)
  let label = sliceString(labelPtr, labelLen)
  MainActor.assumeIsolated {
    GrotRuntime.shared.onInspItem(
      prefix: prefix, label: label, color: color, actKind: actKind, actId: actId
    )
  }
}

@_cdecl("grot_ui_insp_clause")
func swift_grot_ui_insp_clause(
  _ prefixPtr: UnsafeMutableRawPointer?, _ prefixLen: size_t,
  _ exprPtr: UnsafeMutableRawPointer?, _ exprLen: size_t,
  _ color: Int32
) {
  let prefix = sliceString(prefixPtr, prefixLen)
  let expr = sliceString(exprPtr, exprLen)
  MainActor.assumeIsolated {
    GrotRuntime.shared.onInspClause(prefix: prefix, expr: expr, color: color)
  }
}

@_cdecl("grot_ui_insp_end")
func swift_grot_ui_insp_end() {
  MainActor.assumeIsolated { GrotRuntime.shared.onInspEnd() }
}

@_cdecl("grot_ui_palette_begin")
func swift_grot_ui_palette_begin() {
  MainActor.assumeIsolated { GrotRuntime.shared.onPaletteBegin() }
}

@_cdecl("grot_ui_palette_item")
func swift_grot_ui_palette_item(
  _ tagPtr: UnsafeMutableRawPointer?, _ tagLen: size_t,
  _ namePtr: UnsafeMutableRawPointer?, _ nameLen: size_t,
  _ subPtr: UnsafeMutableRawPointer?, _ subLen: size_t,
  _ actKind: Int32, _ actId: Int32
) {
  let tag = sliceString(tagPtr, tagLen)
  let name = sliceString(namePtr, nameLen)
  let sub = sliceString(subPtr, subLen)
  MainActor.assumeIsolated {
    GrotRuntime.shared.onPaletteItem(
      tag: tag, name: name, sub: sub, actKind: actKind, actId: actId
    )
  }
}

@_cdecl("grot_ui_palette_end")
func swift_grot_ui_palette_end() {
  MainActor.assumeIsolated { GrotRuntime.shared.onPaletteEnd() }
}
