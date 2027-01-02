import AppKit
import SwiftUI

// MARK: - Retina CoreGraphics System Map NSView

final class SystemMapNSView: NSView {
  var scene = MapSceneSnapshot() {
    didSet {
      let dimsChanged = scene.totalW != oldValue.totalW || scene.totalH != oldValue.totalH
      if dimsChanged {
        camValid = false
        hasUserAdjustedCamera = false
      }
      if oldValue.generation != scene.generation {
        needsDisplay = true
      }
    }
  }

  var onSelectModule: ((Int32) -> Void)?
  var onOpenModule: ((Int32) -> Void)?
  var onSelectAll: (() -> Void)?
  var onZoomChanged: ((Int) -> Void)?
  var onCameraChanged: ((SavedMapCamera) -> Void)?

  private var camX: CGFloat = 0
  private var camY: CGFloat = 0
  private var camZoom: CGFloat = 1.0
  private var camValid: Bool = false
  private var hasUserAdjustedCamera: Bool = false
  private var lastReportedZoomPct: Int = -1
  private var lastBoundsSize: NSSize = .zero

  private var hoveredModId: Int32 = -1
  private var isDragging: Bool = false
  private var didDrag: Bool = false
  private var dragStartPoint: NSPoint = .zero
  private var dragStartCamX: CGFloat = 0
  private var dragStartCamY: CGFloat = 0
  private var trackingArea: NSTrackingArea?

  private let laneFont = GrotFont.nsMono(9.5, weight: .bold)
  private let titleFont = GrotFont.nsSans(11.5, weight: .semibold)
  private let subFont = GrotFont.nsMono(9.5, weight: .regular)

  override var isFlipped: Bool { true }
  override var acceptsFirstResponder: Bool { true }

  override func updateTrackingAreas() {
    super.updateTrackingAreas()
    if let existing = trackingArea {
      removeTrackingArea(existing)
    }
    let area = NSTrackingArea(
      rect: bounds,
      options: [.activeInKeyWindow, .mouseMoved, .mouseEnteredAndExited, .inVisibleRect],
      owner: self,
      userInfo: nil
    )
    addTrackingArea(area)
    trackingArea = area
  }

  override func setFrameSize(_ newSize: NSSize) {
    let oldSize = lastBoundsSize
    super.setFrameSize(newSize)
    lastBoundsSize = newSize
    guard newSize.width >= 100 && newSize.height >= 100 else { return }

    if !camValid || !hasUserAdjustedCamera {
      fitCamera()
      needsDisplay = true
    } else if oldSize.width >= 100 && oldSize.height >= 100 {
      // Keep the world point at the viewport center steady during window/split resize.
      let dw = newSize.width - oldSize.width
      let dh = newSize.height - oldSize.height
      camX -= (dw * 0.5) / camZoom
      camY -= (dh * 0.5) / camZoom
      persistCamera()
      needsDisplay = true
    }
  }

  func restoreCamera(_ saved: SavedMapCamera?) {
    guard let saved,
          saved.totalW == scene.totalW,
          saved.totalH == scene.totalH else { return }
    camX = saved.x
    camY = saved.y
    camZoom = saved.zoom
    hasUserAdjustedCamera = saved.userAdjusted
    camValid = true
    notifyZoom()
    needsDisplay = true
  }

  func resetCamera() {
    camValid = false
    hasUserAdjustedCamera = false
    fitCamera()
    needsDisplay = true
  }

  func handleZoomCommand(_ cmd: MapZoomCommand) {
    if !camValid { fitCamera() }
    let center = NSPoint(x: bounds.midX, y: bounds.midY)
    switch cmd {
    case .zoomIn:
      applyZoom(factor: 1.18, anchor: center)
    case .zoomOut:
      applyZoom(factor: 1.0 / 1.18, anchor: center)
    case .resetFit:
      hasUserAdjustedCamera = false
      fitCamera()
      needsDisplay = true
    case .actualSize:
      let wx = camX + center.x / camZoom
      let wy = camY + center.y / camZoom
      camZoom = 1.0
      camX = wx - center.x / camZoom
      camY = wy - center.y / camZoom
      hasUserAdjustedCamera = true
      notifyZoom()
      persistCamera()
      needsDisplay = true
    }
  }

  private func fitCamera() {
    guard bounds.width >= 100 && bounds.height >= 100 else { return }
    let pad: CGFloat = 28
    let aw = max(bounds.width - pad * 2, 100)
    let ah = max(bounds.height - pad * 2, 100)
    let tw = max(scene.totalW, 1)
    let th = max(scene.totalH, 1)
    let zx = aw / tw
    let zy = ah / th
    let z = min(max(min(zx, zy), 0.25), 1.0)
    camZoom = z
    camX = (tw - bounds.width / z) * 0.5
    camY = (th - bounds.height / z) * 0.5
    camValid = true
    notifyZoom()
    persistCamera()
  }

  private func notifyZoom() {
    let pct = Int((camZoom * 100.0).rounded())
    guard pct != lastReportedZoomPct else { return }
    lastReportedZoomPct = pct
    let cb = onZoomChanged
    DispatchQueue.main.async {
      cb?(pct)
    }
  }

  private func persistCamera() {
    guard camValid else { return }
    let snap = SavedMapCamera(
      x: camX, y: camY, zoom: camZoom,
      userAdjusted: hasUserAdjustedCamera,
      totalW: scene.totalW, totalH: scene.totalH
    )
    let cb = onCameraChanged
    DispatchQueue.main.async {
      cb?(snap)
    }
  }

  private func applyZoom(factor: CGFloat, anchor: NSPoint) {
    if !camValid { fitCamera() }
    guard camValid, factor.isFinite, factor > 0 else { return }
    let newZoom = min(max(camZoom * factor, 0.22), 2.50)
    let wx = camX + anchor.x / camZoom
    let wy = camY + anchor.y / camZoom
    camZoom = newZoom
    camX = wx - anchor.x / camZoom
    camY = wy - anchor.y / camZoom
    hasUserAdjustedCamera = true
    notifyZoom()
    persistCamera()
    needsDisplay = true
  }

  private func hitTestNode(at point: NSPoint) -> Int32 {
    guard camValid else { return -1 }
    let wx = camX + point.x / camZoom
    let wy = camY + point.y / camZoom
    for node in scene.nodes.reversed() {
      if wx >= node.x && wx <= node.x + node.w && wy >= node.y && wy <= node.y + node.h {
        return node.modId
      }
    }
    return -1
  }

  // MARK: - Pointer & Trackpad Gestures

  override func mouseMoved(with event: NSEvent) {
    let pt = convert(event.locationInWindow, from: nil)
    let hit = hitTestNode(at: pt)
    if hit != hoveredModId {
      hoveredModId = hit
      updateCursor()
      needsDisplay = true
    }
  }

  override func mouseExited(with event: NSEvent) {
    if hoveredModId != -1 {
      hoveredModId = -1
      needsDisplay = true
    }
    NSCursor.arrow.set()
  }

  override func mouseEntered(with event: NSEvent) {
    updateCursor()
  }

  private func updateCursor() {
    if isDragging && didDrag {
      NSCursor.closedHand.set()
    } else if hoveredModId >= 0 {
      NSCursor.pointingHand.set()
    } else {
      NSCursor.openHand.set()
    }
  }

  override func mouseDown(with event: NSEvent) {
    window?.makeFirstResponder(self)
    let pt = convert(event.locationInWindow, from: nil)
    if event.clickCount == 2 {
      let mid = hitTestNode(at: pt)
      if mid >= 0 {
        onOpenModule?(mid)
      } else {
        hasUserAdjustedCamera = false
        fitCamera()
        needsDisplay = true
      }
      isDragging = false
      didDrag = false
      return
    }
    isDragging = true
    didDrag = false
    dragStartPoint = pt
    dragStartCamX = camX
    dragStartCamY = camY
  }

  override func mouseDragged(with event: NSEvent) {
    guard isDragging else { return }
    let pt = convert(event.locationInWindow, from: nil)
    let dx = pt.x - dragStartPoint.x
    let dy = pt.y - dragStartPoint.y
    if hypot(dx, dy) > 4.0 {
      didDrag = true
    }
    guard didDrag else { return }
    camX = dragStartCamX - dx / camZoom
    camY = dragStartCamY - dy / camZoom
    hasUserAdjustedCamera = true
    persistCamera()
    updateCursor()
    needsDisplay = true
  }

  override func mouseUp(with event: NSEvent) {
    let wasDrag = didDrag
    isDragging = false
    didDrag = false
    let pt = convert(event.locationInWindow, from: nil)
    hoveredModId = hitTestNode(at: pt)
    updateCursor()

    if !wasDrag && event.clickCount == 1 {
      if hoveredModId >= 0 {
        onSelectModule?(hoveredModId)
      } else if scene.focusModId >= 0 {
        onSelectAll?()
      }
    }
  }

  override func scrollWheel(with event: NSEvent) {
    if !camValid { fitCamera() }
    guard camValid else { return }
    let pt = convert(event.locationInWindow, from: nil)
    let zoomModifier = event.modifierFlags.contains(.command) || event.modifierFlags.contains(.option)

    if event.hasPreciseScrollingDeltas && !zoomModifier {
      // Native macOS trackpad two-finger pan
      camX -= event.scrollingDeltaX / camZoom
      camY -= event.scrollingDeltaY / camZoom
      hasUserAdjustedCamera = true
      persistCamera()
      needsDisplay = true
    } else if event.hasPreciseScrollingDeltas {
      // Modifier + trackpad scroll zoom (ignore post-release momentum)
      guard event.momentumPhase.isEmpty else { return }
      let raw = event.isDirectionInvertedFromDevice ? -event.scrollingDeltaY : event.scrollingDeltaY
      let step = max(-0.15, min(0.15, raw * 0.004))
      applyZoom(factor: exp(step), anchor: pt)
    } else {
      // Discrete mouse wheel zoom (use normalized line deltaY, ~8% per notch)
      let raw = event.isDirectionInvertedFromDevice ? -event.deltaY : event.deltaY
      guard raw != 0 else { return }
      let clamped = max(-2.5, min(2.5, raw))
      applyZoom(factor: pow(1.08, clamped), anchor: pt)
    }
  }

  override func magnify(with event: NSEvent) {
    let pt = convert(event.locationInWindow, from: nil)
    let delta = max(-0.35, min(0.35, event.magnification))
    applyZoom(factor: exp(delta), anchor: pt)
  }

  // MARK: - CoreGraphics Drawing

  override func draw(_ dirtyRect: NSRect) {
    guard let ctx = NSGraphicsContext.current?.cgContext else { return }
    if !camValid { fitCamera() }

    ctx.setAllowsAntialiasing(true)
    ctx.setShouldAntialias(true)
    ctx.setAllowsFontSmoothing(true)
    ctx.setShouldSmoothFonts(true)

    // 1. Obsidian canvas background
    ctx.setFillColor(GrotColor.canvasNS.cgColor)
    ctx.fill(bounds)

    guard camValid else { return }

    // 2. Subtle dot grid (smoothly fades out at low zoom)
    let step = 24.0 * camZoom
    if step >= 8.0 {
      let fade = min(1.0, (step - 8.0) / 8.0)
      var ox = (-camX * camZoom).truncatingRemainder(dividingBy: step)
      var oy = (-camY * camZoom).truncatingRemainder(dividingBy: step)
      if ox < 0 { ox += step }
      if oy < 0 { oy += step }
      ctx.setFillColor(CGColor(srgbRed: 1, green: 1, blue: 1, alpha: 0.042 * fade))
      var gx = ox
      while gx < bounds.width {
        var gy = oy
        while gy < bounds.height {
          ctx.fillEllipse(in: CGRect(x: gx - 0.85, y: gy - 0.85, width: 1.7, height: 1.7))
          gy += step
        }
        gx += step
      }
    }

    ctx.saveGState()
    ctx.scaleBy(x: camZoom, y: camZoom)
    ctx.translateBy(x: -camX, y: -camY)

    // 3. Minimal uppercase directory layer labels
    for lane in scene.lanes {
      guard !lane.label.isEmpty else { continue }
      let alpha: CGFloat = lane.active ? 1.0 : 0.20
      let color = NSColor(srgbRed: 0.34, green: 0.37, blue: 0.44, alpha: alpha)
      drawTruncatedText(
        lane.label.uppercased(),
        in: CGRect(x: lane.x + 12, y: lane.y + 4, width: max(lane.w - 24, 10), height: 16),
        font: laneFont,
        color: color,
        kern: 0.6
      )
    }

    // 4. Cubic Bezier dependency edges
    for edge in scene.edges {
      let lw: CGFloat
      let strokeColor: CGColor
      if edge.style == 1 {
        strokeColor = CGColor(srgbRed: 0.54, green: 0.58, blue: 1.00, alpha: 0.90)
        lw = 1.65
      } else if edge.style == 2 {
        strokeColor = CGColor(srgbRed: 0.83, green: 0.86, blue: 0.90, alpha: 0.80)
        lw = 1.65
      } else {
        let dimAlpha: CGFloat = scene.focusModId >= 0 ? 0.055 : 0.28
        strokeColor = CGColor(srgbRed: 0.38, green: 0.42, blue: 0.49, alpha: dimAlpha)
        lw = 1.0
      }

      ctx.setStrokeColor(strokeColor)
      ctx.setFillColor(strokeColor)
      ctx.setLineWidth(lw)
      ctx.beginPath()
      ctx.move(to: CGPoint(x: edge.x1, y: edge.y1))

      let cx2: CGFloat
      let cy2: CGFloat
      if edge.sameRow {
        let mx = 0.5 * (edge.x1 + edge.x2)
        let my = edge.y1 + 26.0
        ctx.addCurve(
          to: CGPoint(x: edge.x2, y: edge.y2),
          control1: CGPoint(x: mx, y: my),
          control2: CGPoint(x: mx, y: my)
        )
        cx2 = mx
        cy2 = my
      } else {
        let my = 0.5 * (edge.y1 + edge.y2)
        ctx.addCurve(
          to: CGPoint(x: edge.x2, y: edge.y2),
          control1: CGPoint(x: edge.x1, y: my),
          control2: CGPoint(x: edge.x2, y: my)
        )
        cx2 = edge.x2
        cy2 = my
      }
      ctx.strokePath()
      drawArrowHead(ctx: ctx, tipX: edge.x2, tipY: edge.y2, fromX: cx2, fromY: cy2, size: edge.style > 0 ? 6.0 : 4.5)
    }

    // 5. Module cards
    for node in scene.nodes {
      let isHov = node.modId == hoveredModId
      let alpha: CGFloat = node.dimmed ? (isHov ? 0.55 : 0.14) : 1.0
      let rect = CGRect(x: node.x, y: node.y, width: node.w, height: node.h)

      // Spotlight glow halo for focused module
      if node.highlightKind == 1 {
        let haloRect = rect.insetBy(dx: -3.0, dy: -3.0)
        let haloPath = CGPath(roundedRect: haloRect, cornerWidth: 10.5, cornerHeight: 10.5, transform: nil)
        ctx.addPath(haloPath)
        ctx.setFillColor(CGColor(srgbRed: 0.49, green: 0.53, blue: 0.97, alpha: 0.16))
        ctx.fillPath()
      }

      // Soft card drop shadow
      if !node.dimmed {
        let shadowRect = rect.offsetBy(dx: 0, dy: 2.0)
        let shadowPath = CGPath(roundedRect: shadowRect, cornerWidth: 8.0, cornerHeight: 8.0, transform: nil)
        ctx.addPath(shadowPath)
        ctx.setFillColor(CGColor(srgbRed: 0, green: 0, blue: 0, alpha: 0.40))
        ctx.fillPath()
      }

      // Card fill
      let cardPath = CGPath(roundedRect: rect, cornerWidth: 8.0, cornerHeight: 8.0, transform: nil)
      let fillColor: CGColor
      if node.highlightKind == 1 {
        fillColor = CGColor(srgbRed: 0.098, green: 0.110, blue: 0.165, alpha: alpha)
      } else if node.highlightKind == 2 {
        fillColor = CGColor(srgbRed: 0.075, green: 0.084, blue: 0.130, alpha: alpha)
      } else if node.highlightKind == 3 {
        fillColor = CGColor(srgbRed: 0.078, green: 0.088, blue: 0.110, alpha: alpha)
      } else {
        let v: CGFloat = isHov ? 0.092 : 0.066
        fillColor = CGColor(srgbRed: v, green: v + 0.005, blue: v + 0.018, alpha: alpha)
      }
      ctx.addPath(cardPath)
      ctx.setFillColor(fillColor)
      ctx.fillPath()

      // Card border
      let borderWidth: CGFloat = node.highlightKind == 1 ? 1.5 : (isHov ? 1.2 : 1.0)
      let borderColor: CGColor
      if node.highlightKind == 1 {
        borderColor = CGColor(srgbRed: 0.58, green: 0.62, blue: 1.00, alpha: alpha)
      } else if node.highlightKind == 2 {
        borderColor = CGColor(srgbRed: 0.54, green: 0.58, blue: 1.00, alpha: alpha * 0.62)
      } else if node.highlightKind == 3 {
        borderColor = CGColor(srgbRed: 0.80, green: 0.84, blue: 0.90, alpha: alpha * 0.48)
      } else {
        borderColor = CGColor(srgbRed: 1.0, green: 1.0, blue: 1.0, alpha: (isHov ? 0.19 : 0.085) * alpha)
      }
      ctx.addPath(cardPath)
      ctx.setStrokeColor(borderColor)
      ctx.setLineWidth(borderWidth)
      ctx.strokePath()

      // Status dot
      ctx.setFillColor(GrotColor.semanticCG(node.dotColor, alpha: alpha))
      ctx.fillEllipse(in: CGRect(x: node.x + 11.2, y: node.y + 15.2, width: 5.6, height: 5.6))

      // Title
      let titleColor = NSColor(srgbRed: 0.94, green: 0.95, blue: 0.97, alpha: alpha)
      drawTruncatedText(
        node.title,
        in: CGRect(x: node.x + 24, y: node.y + 9.5, width: node.w - 32, height: 17),
        font: titleFont,
        color: titleColor,
        kern: 0
      )

      // Subtitle
      let subColor: NSColor
      if node.highlightKind == 1 {
        subColor = NSColor(srgbRed: 0.62, green: 0.66, blue: 1.00, alpha: alpha)
      } else if node.highlightKind == 2 {
        subColor = NSColor(srgbRed: 0.54, green: 0.58, blue: 1.00, alpha: alpha)
      } else {
        subColor = NSColor(srgbRed: 0.36, green: 0.39, blue: 0.46, alpha: alpha)
      }
      drawTruncatedText(
        node.sub,
        in: CGRect(x: node.x + 24, y: node.y + 29.0, width: node.w - 32, height: 14),
        font: subFont,
        color: subColor,
        kern: 0
      )
    }

    ctx.restoreGState()
  }

  private func drawArrowHead(
    ctx: CGContext,
    tipX: CGFloat, tipY: CGFloat,
    fromX: CGFloat, fromY: CGFloat,
    size: CGFloat
  ) {
    let ang = atan2(tipY - fromY, tipX - fromX)
    let a1 = ang + .pi - 0.38
    let a2 = ang + .pi + 0.38
    ctx.beginPath()
    ctx.move(to: CGPoint(x: tipX, y: tipY))
    ctx.addLine(to: CGPoint(x: tipX + size * cos(a1), y: tipY + size * sin(a1)))
    ctx.addLine(to: CGPoint(x: tipX + size * cos(a2), y: tipY + size * sin(a2)))
    ctx.closePath()
    ctx.fillPath()
  }

  private func drawTruncatedText(
    _ text: String,
    in rect: CGRect,
    font: NSFont,
    color: NSColor,
    kern: CGFloat
  ) {
    guard !text.isEmpty else { return }
    let para = NSMutableParagraphStyle()
    para.lineBreakMode = .byTruncatingTail
    var attrs: [NSAttributedString.Key: Any] = [
      .font: font,
      .foregroundColor: color,
      .paragraphStyle: para,
    ]
    if kern != 0 {
      attrs[.kern] = kern
    }
    (text as NSString).draw(with: rect, options: [.usesLineFragmentOrigin, .truncatesLastVisibleLine], attributes: attrs)
  }
}

// MARK: - SwiftUI Bridge + Quiet Floating Zoom HUD

private struct SystemMapCanvasRepresentable: NSViewRepresentable {
  let scene: MapSceneSnapshot
  let savedCamera: SavedMapCamera?
  let zoomCommand: MapZoomCommand?
  let zoomCommandNonce: UInt64
  let cameraResetNonce: UInt64
  let onSelectModule: (Int32) -> Void
  let onOpenModule: (Int32) -> Void
  let onSelectAll: () -> Void
  let onZoomChanged: (Int) -> Void
  let onCameraChanged: (SavedMapCamera) -> Void

  final class Coordinator {
    var lastZoomNonce: UInt64 = 0
    var lastResetNonce: UInt64 = 0
  }

  func makeCoordinator() -> Coordinator { Coordinator() }

  func makeNSView(context: Context) -> SystemMapNSView {
    let view = SystemMapNSView(frame: .zero)
    view.scene = scene
    view.onSelectModule = onSelectModule
    view.onOpenModule = onOpenModule
    view.onSelectAll = onSelectAll
    view.onZoomChanged = onZoomChanged
    view.onCameraChanged = onCameraChanged
    view.restoreCamera(savedCamera)
    context.coordinator.lastZoomNonce = zoomCommandNonce
    context.coordinator.lastResetNonce = cameraResetNonce
    return view
  }

  func updateNSView(_ nsView: SystemMapNSView, context: Context) {
    nsView.scene = scene
    nsView.onSelectModule = onSelectModule
    nsView.onOpenModule = onOpenModule
    nsView.onSelectAll = onSelectAll
    nsView.onZoomChanged = onZoomChanged
    nsView.onCameraChanged = onCameraChanged

    if context.coordinator.lastResetNonce != cameraResetNonce {
      context.coordinator.lastResetNonce = cameraResetNonce
      nsView.resetCamera()
    }
    if context.coordinator.lastZoomNonce != zoomCommandNonce {
      context.coordinator.lastZoomNonce = zoomCommandNonce
      if let cmd = zoomCommand {
        nsView.handleZoomCommand(cmd)
      }
    }
  }
}

struct SystemMapView: View {
  @Bindable var model: GrotModel

  var body: some View {
    ZStack(alignment: .bottomTrailing) {
      SystemMapCanvasRepresentable(
        scene: model.mapScene,
        savedCamera: model.savedMapCamera,
        zoomCommand: model.zoomCommand,
        zoomCommandNonce: model.zoomCommandNonce,
        cameraResetNonce: model.cameraResetNonce,
        onSelectModule: { model.selectModule($0) },
        onOpenModule: { model.openFile(modId: $0, line: 0) },
        onSelectAll: { model.selectAll() },
        onZoomChanged: { pct in
          if model.zoomPercent != pct {
            model.zoomPercent = pct
          }
        },
        onCameraChanged: { cam in
          model.savedMapCamera = cam
        }
      )

      // Subtle floating zoom & fit HUD
      HStack(spacing: 2) {
        hudButton("−", help: "Zoom Out (⌘-)") {
          model.sendZoomCommand(.zoomOut)
        }
        Button(action: { model.sendZoomCommand(.resetFit) }) {
          Text("\(model.zoomPercent)%")
            .font(GrotFont.mono(10.5, weight: .medium))
            .foregroundStyle(GrotColor.textSecondary)
            .frame(minWidth: 40)
            .padding(.vertical, 4)
        }
        .buttonStyle(.plain)
        .help("Fit System Map to Window (⇧⌘0)")

        hudButton("+", help: "Zoom In (⌘+)") {
          model.sendZoomCommand(.zoomIn)
        }
      }
      .padding(.horizontal, 6)
      .padding(.vertical, 3)
      .background(GrotColor.pane.opacity(0.92), in: RoundedRectangle(cornerRadius: 7))
      .overlay(
        RoundedRectangle(cornerRadius: 7)
          .stroke(GrotColor.borderSubtle, lineWidth: 1)
      )
      .padding(14)
    }
  }

  private func hudButton(_ label: String, help: String, action: @escaping () -> Void) -> some View {
    Button(action: action) {
      Text(label)
        .font(GrotFont.mono(12, weight: .medium))
        .foregroundStyle(GrotColor.textMuted)
        .frame(width: 22, height: 22)
        .contentShape(Rectangle())
    }
    .buttonStyle(.plain)
    .help(help)
  }
}
