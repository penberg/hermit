import AppKit
import SwiftUI

// MARK: - Highlighted Read-Only NSTextView + Synchronized Line Number Gutter

private final class GrotCodeTextView: NSTextView {
  var highlightedLine: Int = 0 {
    didSet { needsDisplay = true }
  }

  private let highlightFill = NSColor(srgbRed: 0.486, green: 0.529, blue: 0.969, alpha: 0.16)

  override func drawBackground(in rect: NSRect) {
    super.drawBackground(in: rect)
    guard highlightedLine > 0,
          let layoutManager,
          let storage = textStorage,
          storage.length > 0 else { return }

    let ns = storage.string as NSString
    var line = 1
    var pos = 0
    let total = ns.length
    while line < highlightedLine && pos < total {
      let lr = ns.lineRange(for: NSRange(location: pos, length: 0))
      pos = NSMaxRange(lr)
      line += 1
    }
    guard line == highlightedLine else { return }
    let charIndex = min(pos, max(total - 1, 0))
    let glyphIndex = layoutManager.glyphIndexForCharacter(at: charIndex)
    var lineRect = layoutManager.lineFragmentRect(forGlyphAt: glyphIndex, effectiveRange: nil)
    lineRect.origin.x = 0
    lineRect.origin.y += textContainerOrigin.y
    lineRect.size.width = bounds.width

    if lineRect.intersects(rect) {
      highlightFill.setFill()
      lineRect.fill()
    }
  }
}

private final class LineNumberGutterView: NSView {
  weak var textView: NSTextView?
  var highlightedLine: Int = 0 {
    didSet { needsDisplay = true }
  }

  private let numFont = GrotFont.nsMono(10.5, weight: .regular)
  private let dimColor = NSColor(srgbRed: 0.30, green: 0.33, blue: 0.40, alpha: 1.0)
  private let activeColor = NSColor(srgbRed: 0.88, green: 0.90, blue: 0.96, alpha: 1.0)
  private let borderColor = NSColor(srgbRed: 1.0, green: 1.0, blue: 1.0, alpha: 0.055)

  override var isFlipped: Bool { true }

  override func draw(_ dirtyRect: NSRect) {
    GrotColor.gutterNS.setFill()
    dirtyRect.fill()

    // Right hairline border
    borderColor.setFill()
    NSRect(x: bounds.width - 1, y: dirtyRect.minY, width: 1, height: dirtyRect.height).fill()

    guard let textView,
          let layoutManager = textView.layoutManager,
          let textContainer = textView.textContainer,
          let scrollView = textView.enclosingScrollView else { return }

    let visibleRect = scrollView.contentView.bounds
    let insetY = textView.textContainerOrigin.y
    let containerVisible = NSRect(
      x: 0,
      y: max(0, visibleRect.origin.y - insetY),
      width: textContainer.containerSize.width,
      height: visibleRect.height + 40
    )
    let glyphRange = layoutManager.glyphRange(forBoundingRect: containerVisible, in: textContainer)
    let charRange = layoutManager.characterRange(forGlyphRange: glyphRange, actualGlyphRange: nil)

    let ns = textView.string as NSString
    if ns.length == 0 { return }

    // Count 1-based line number at charRange.location
    var lineNum = 1
    var scan = 0
    while scan < charRange.location {
      let lr = ns.lineRange(for: NSRange(location: scan, length: 0))
      scan = NSMaxRange(lr)
      lineNum += 1
    }

    let para = NSMutableParagraphStyle()
    para.alignment = .right

    var pos = charRange.location
    let end = min(NSMaxRange(charRange), ns.length)
    while pos < end {
      let lr = ns.lineRange(for: NSRange(location: pos, length: 0))
      let gi = layoutManager.glyphIndexForCharacter(at: lr.location)
      let fragRect = layoutManager.lineFragmentRect(forGlyphAt: gi, effectiveRange: nil)
      let y = fragRect.origin.y + insetY - visibleRect.origin.y

      if y + fragRect.height >= 0 && y <= bounds.height {
        let color = (lineNum == highlightedLine) ? activeColor : dimColor
        let attrs: [NSAttributedString.Key: Any] = [
          .font: numFont,
          .foregroundColor: color,
          .paragraphStyle: para,
        ]
        let label = "\(lineNum)" as NSString
        let textH = numFont.ascender - numFont.descender
        let drawY = y + (fragRect.height - textH) * 0.5 - 1.0
        label.draw(
          in: NSRect(x: 4, y: drawY, width: bounds.width - 14, height: textH + 4),
          withAttributes: attrs
        )
      }

      pos = NSMaxRange(lr)
      lineNum += 1
    }
  }
}

private final class CodeEditorHostView: NSView {
  let gutter = LineNumberGutterView()
  let scrollView = NSScrollView()
  let textView: GrotCodeTextView

  private var lastGeneration: UInt64 = 0
  private var lastModId: Int32 = -1
  private var lastSourceHash: Int = 0

  override init(frame frameRect: NSRect) {
    let textStorage = NSTextStorage()
    let layoutManager = NSLayoutManager()
    textStorage.addLayoutManager(layoutManager)
    let textContainer = NSTextContainer(containerSize: NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude))
    textContainer.widthTracksTextView = false
    layoutManager.addTextContainer(textContainer)
    textView = GrotCodeTextView(frame: .zero, textContainer: textContainer)
    super.init(frame: frameRect)
    setupViews()
  }

  required init?(coder: NSCoder) { fatalError("init(coder:) not supported") }

  private func setupViews() {
    wantsLayer = true
    layer?.backgroundColor = GrotColor.canvasNS.cgColor

    textView.isEditable = false
    textView.isSelectable = true
    textView.drawsBackground = true
    textView.backgroundColor = GrotColor.canvasNS
    textView.textContainerInset = NSSize(width: 14, height: 14)
    textView.isHorizontallyResizable = true
    textView.isVerticallyResizable = true
    textView.minSize = NSSize(width: 0, height: 0)
    textView.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
    textView.autoresizingMask = []
    textView.usesFindBar = true
    textView.isIncrementalSearchingEnabled = true

    scrollView.documentView = textView
    scrollView.hasVerticalScroller = true
    scrollView.hasHorizontalScroller = true
    scrollView.autohidesScrollers = true
    scrollView.drawsBackground = true
    scrollView.backgroundColor = GrotColor.canvasNS
    scrollView.borderType = .noBorder
    scrollView.contentView.postsBoundsChangedNotifications = true

    gutter.textView = textView

    gutter.translatesAutoresizingMaskIntoConstraints = false
    scrollView.translatesAutoresizingMaskIntoConstraints = false
    addSubview(gutter)
    addSubview(scrollView)

    NSLayoutConstraint.activate([
      gutter.leadingAnchor.constraint(equalTo: leadingAnchor),
      gutter.topAnchor.constraint(equalTo: topAnchor),
      gutter.bottomAnchor.constraint(equalTo: bottomAnchor),
      gutter.widthAnchor.constraint(equalToConstant: 54),

      scrollView.leadingAnchor.constraint(equalTo: gutter.trailingAnchor),
      scrollView.trailingAnchor.constraint(equalTo: trailingAnchor),
      scrollView.topAnchor.constraint(equalTo: topAnchor),
      scrollView.bottomAnchor.constraint(equalTo: bottomAnchor),
    ])

    NotificationCenter.default.addObserver(
      self,
      selector: #selector(handleScrollBoundsChanged),
      name: NSView.boundsDidChangeNotification,
      object: scrollView.contentView
    )
  }

  deinit {
    NotificationCenter.default.removeObserver(self)
  }

  @objc private func handleScrollBoundsChanged() {
    gutter.needsDisplay = true
  }

  func update(doc: CodeSnapshot) {
    guard doc.generation != lastGeneration else { return }
    lastGeneration = doc.generation

    let srcHash = doc.source.hashValue
    let contentChanged = doc.modId != lastModId || srcHash != lastSourceHash
    if contentChanged {
      lastModId = doc.modId
      lastSourceHash = srcHash
      let highlighted = HermitHighlighter.highlight(doc.source)
      textView.textStorage?.setAttributedString(highlighted)
      textView.sizeToFit()
    }

    let hl = Int(doc.hlLine)
    textView.highlightedLine = hl
    gutter.highlightedLine = hl
    gutter.needsDisplay = true

    if hl > 0 {
      scrollToLine(hl)
    } else if contentChanged {
      scrollView.contentView.scroll(to: .zero)
      scrollView.reflectScrolledClipView(scrollView.contentView)
      gutter.needsDisplay = true
    }
  }

  private func scrollToLine(_ targetLine: Int) {
    guard let storage = textView.textStorage,
          let layoutManager = textView.layoutManager,
          let textContainer = textView.textContainer,
          storage.length > 0 else { return }

    layoutManager.ensureLayout(for: textContainer)
    let ns = storage.string as NSString
    var line = 1
    var pos = 0
    while line < targetLine && pos < ns.length {
      let lr = ns.lineRange(for: NSRange(location: pos, length: 0))
      pos = NSMaxRange(lr)
      line += 1
    }
    let charIdx = min(pos, max(ns.length - 1, 0))
    let glyphIdx = layoutManager.glyphIndexForCharacter(at: charIdx)
    let lineRect = layoutManager.lineFragmentRect(forGlyphAt: glyphIdx, effectiveRange: nil)
    let visibleH = scrollView.contentView.bounds.height
    let targetY = max(0, lineRect.origin.y + textView.textContainerOrigin.y - visibleH * 0.35)
    scrollView.contentView.scroll(to: NSPoint(x: 0, y: targetY))
    scrollView.reflectScrolledClipView(scrollView.contentView)
    gutter.needsDisplay = true
  }
}

private struct CodeEditorRepresentable: NSViewRepresentable {
  let doc: CodeSnapshot

  func makeNSView(context: Context) -> CodeEditorHostView {
    let view = CodeEditorHostView(frame: .zero)
    view.update(doc: doc)
    return view
  }

  func updateNSView(_ nsView: CodeEditorHostView, context: Context) {
    nsView.update(doc: doc)
  }
}

// MARK: - SwiftUI Code Stage View

struct CodeViewerView: View {
  @Bindable var model: GrotModel
  @State private var backHovered = false

  private var lineCount: Int {
    guard !model.codeDoc.source.isEmpty else { return 0 }
    return model.codeDoc.source.reduce(1) { $1 == "\n" ? $0 + 1 : $0 }
  }

  var body: some View {
    VStack(spacing: 0) {
      // Quiet top code bar
      HStack(spacing: 10) {
        Button(action: { model.backToMap() }) {
          HStack(spacing: 4) {
            Text("←")
            Text("Map")
          }
          .font(GrotFont.sans(11.5, weight: .medium))
          .foregroundStyle(backHovered ? GrotColor.textBright : GrotColor.textMuted)
          .padding(.horizontal, 9)
          .padding(.vertical, 4)
          .background(
            RoundedRectangle(cornerRadius: 5)
              .fill(backHovered ? Color.white.opacity(0.06) : Color.clear)
          )
        }
        .buttonStyle(.plain)
        .onHover { backHovered = $0 }
        .help("Return to System Map (Esc)")

        Text(model.codeDoc.path)
          .font(GrotFont.mono(11.5, weight: .medium))
          .foregroundStyle(GrotColor.textPrimary)
          .lineLimit(1)
          .truncationMode(.middle)

        Spacer()

        if lineCount > 0 {
          Text("\(lineCount) lines")
            .font(GrotFont.mono(10.5))
            .foregroundStyle(GrotColor.textDim)
        }
      }
      .padding(.horizontal, 14)
      .frame(height: 36)
      .background(GrotColor.pane)
      .overlay(alignment: .bottom) {
        Rectangle().fill(GrotColor.hairline).frame(height: 1)
      }

      // Synchronized gutter + read-only syntax-highlighted NSTextView
      CodeEditorRepresentable(doc: model.codeDoc)
    }
    .background(GrotColor.canvas)
  }
}
