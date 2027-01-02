import AppKit
import SwiftUI
import UniformTypeIdentifiers

struct WorkbenchView: View {
  @Bindable var model: GrotModel
  @State private var cmdHovered = false
  @State private var dropTargeted = false

  var body: some View {
    ZStack {
      VStack(spacing: 0) {
        // Unified obsidian titlebar aligned with native macOS traffic lights
        titleBar

        // Quiet 3-column split workbench (or calm empty state)
        if model.hasWorkspace {
          WorkbenchSplitView(
            model: model,
            isSidebarVisible: model.isSidebarVisible,
            isInspectorVisible: model.isInspectorVisible
          )
          .frame(maxWidth: .infinity, maxHeight: .infinity)
        } else {
          emptyStateView
        }
      }
      .background(GrotColor.canvas)

      // Floating ⌘K Command Palette modal
      if model.isPaletteOpen {
        CommandPaletteView(model: model)
          .transition(.opacity.animation(.easeOut(duration: 0.1)))
      }

      // Subtle drag-and-drop highlight ring
      if dropTargeted {
        RoundedRectangle(cornerRadius: 10)
          .stroke(GrotColor.indigo, lineWidth: 2)
          .padding(6)
          .allowsHitTesting(false)
      }
    }
    .preferredColorScheme(.dark)
    .onDrop(of: [.fileURL], isTargeted: $dropTargeted) { providers in
      handleDrop(providers: providers)
    }
  }

  // MARK: - Title Bar

  private var titleBar: some View {
    ZStack {
      // Draggable window background
      WindowDragArea()

      HStack(spacing: 6) {
        // Space for native macOS traffic light buttons
        Spacer().frame(width: 72)

        TitlebarIconButton(
          systemName: "sidebar.left",
          active: model.isSidebarVisible,
          help: "Toggle Module Rail (⌥⌘S)"
        ) {
          model.isSidebarVisible.toggle()
        }

        Spacer(minLength: 12)

        // Centered quiet Command Center pill
        Button(action: {
          if model.hasWorkspace {
            model.openPalette()
          } else {
            model.presentOpenFolderPanel()
          }
        }) {
          HStack(spacing: 8) {
            if model.isLoadingWorkspace {
              ProgressView()
                .controlSize(.mini)
                .scaleEffect(0.75)
            } else {
              Text("⌕")
                .font(GrotFont.sans(13))
                .foregroundStyle(GrotColor.textDim)
            }

            Text(model.displayWorkspaceName)
              .font(GrotFont.sans(12, weight: .medium))
              .foregroundStyle(cmdHovered ? GrotColor.textBright : GrotColor.textSecondary)
              .lineLimit(1)
              .truncationMode(.tail)

            Text(model.hasWorkspace ? "⌘K" : "⌘O")
              .font(GrotFont.mono(10))
              .foregroundStyle(GrotColor.textDim)
              .padding(.horizontal, 5)
              .padding(.vertical, 1)
              .overlay(
                RoundedRectangle(cornerRadius: 4)
                  .stroke(GrotColor.borderSubtle, lineWidth: 1)
              )
          }
          .padding(.horizontal, 12)
          .frame(minWidth: 280, minHeight: 24)
          .background(
            RoundedRectangle(cornerRadius: 6)
              .fill(cmdHovered ? GrotColor.cmdBgHover : GrotColor.cmdBg)
          )
          .overlay(
            RoundedRectangle(cornerRadius: 6)
              .stroke(cmdHovered ? Color.white.opacity(0.14) : Color.white.opacity(0.075), lineWidth: 1)
          )
        }
        .buttonStyle(.plain)
        .onHover { cmdHovered = $0 }
        .help(model.hasWorkspace ? "Jump to module, type, or function (⌘K)" : "Open Hermit Folder (⌘O)")

        Spacer(minLength: 12)

        if model.hasWorkspace {
          TitlebarIconButton(
            systemName: "arrow.clockwise",
            active: false,
            help: "Reload Workspace (⌘R)"
          ) {
            model.reloadWorkspace()
          }
        }

        TitlebarIconButton(
          systemName: "sidebar.right",
          active: model.isInspectorVisible,
          help: "Toggle Inspector (⌥⌘I)"
        ) {
          model.isInspectorVisible.toggle()
        }
      }
      .padding(.horizontal, 10)
    }
    .frame(height: 38)
    .background(GrotColor.titlebar)
    .overlay(alignment: .bottom) {
      Rectangle().fill(GrotColor.hairline).frame(height: 1)
    }
  }

  // MARK: - Empty State (Finder Launch with no folder)

  private var emptyStateView: some View {
    VStack(spacing: 16) {
      ZStack {
        RoundedRectangle(cornerRadius: 12)
          .fill(
            LinearGradient(
              colors: [GrotColor.indigo, Color(red: 0.314, green: 0.357, blue: 0.788)],
              startPoint: .topLeading,
              endPoint: .bottomTrailing
            )
          )
          .frame(width: 44, height: 44)
          .shadow(color: GrotColor.indigo.opacity(0.30), radius: 14, y: 4)
        Text("G")
          .font(GrotFont.sans(22, weight: .heavy))
          .foregroundStyle(Color.white)
      }

      VStack(spacing: 5) {
        Text("grot")
          .font(GrotFont.sans(18, weight: .semibold))
          .foregroundStyle(GrotColor.textBright)
        Text("Drop a Hermit folder here, or open one to explore its System Map.")
          .font(GrotFont.sans(13))
          .foregroundStyle(GrotColor.textMuted)
      }

      Button(action: { model.presentOpenFolderPanel() }) {
        HStack(spacing: 8) {
          Text("Open Hermit Folder…")
            .font(GrotFont.sans(12.5, weight: .medium))
          Text("⌘O")
            .font(GrotFont.mono(10.5))
            .foregroundStyle(GrotColor.indigoBright.opacity(0.8))
        }
        .foregroundStyle(Color(red: 0.769, green: 0.796, blue: 1.0))
        .padding(.horizontal, 14)
        .padding(.vertical, 7)
        .background(
          RoundedRectangle(cornerRadius: 7)
            .fill(GrotColor.indigo.opacity(0.18))
        )
        .overlay(
          RoundedRectangle(cornerRadius: 7)
            .stroke(GrotColor.indigo.opacity(0.36), lineWidth: 1)
        )
      }
      .buttonStyle(.plain)
      .padding(.top, 4)
    }
    .frame(maxWidth: .infinity, maxHeight: .infinity)
    .background(GrotColor.canvas)
  }

  // MARK: - Drag & Drop

  private func handleDrop(providers: [NSItemProvider]) -> Bool {
    guard let provider = providers.first(where: { $0.hasItemConformingToTypeIdentifier(UTType.fileURL.identifier) }) else {
      return false
    }
    provider.loadItem(forTypeIdentifier: UTType.fileURL.identifier, options: nil) { item, _ in
      var droppedURL: URL?
      if let data = item as? Data {
        droppedURL = URL(dataRepresentation: data, relativeTo: nil)
      } else if let url = item as? URL {
        droppedURL = url
      }
      guard let url = droppedURL else { return }
      DispatchQueue.main.async {
        GrotModel.shared.openFolder(path: url.path)
      }
    }
    return true
  }
}

// MARK: - Titlebar Helpers

private struct TitlebarIconButton: View {
  let systemName: String
  let active: Bool
  let help: String
  let action: () -> Void
  @State private var isHovered = false

  var body: some View {
    Button(action: action) {
      Image(systemName: systemName)
        .font(.system(size: 12.5, weight: .medium))
        .foregroundStyle(
          isHovered ? GrotColor.textBright : (active ? GrotColor.textSecondary : GrotColor.textDim)
        )
        .frame(width: 26, height: 24)
        .background(
          RoundedRectangle(cornerRadius: 5)
            .fill(isHovered ? Color.white.opacity(0.08) : Color.clear)
        )
        .contentShape(Rectangle())
    }
    .buttonStyle(.plain)
    .onHover { isHovered = $0 }
    .help(help)
  }
}

private struct WindowDragArea: NSViewRepresentable {
  func makeNSView(context: Context) -> NSView {
    let view = DraggableTitlebarNSView()
    return view
  }
  func updateNSView(_ nsView: NSView, context: Context) {}
}

private final class DraggableTitlebarNSView: NSView {
  override var mouseDownCanMoveWindow: Bool { true }
}

// MARK: - Native AppKit 3-Column Split View (exact default pane widths & 1pt hairlines)

private struct CenterStageView: View {
  @Bindable var model: GrotModel

  var body: some View {
    if model.centerMode == .map {
      SystemMapView(model: model)
    } else {
      CodeViewerView(model: model)
    }
  }
}

private final class GrotSplitView: NSSplitView {
  override var dividerColor: NSColor {
    NSColor(srgbRed: 1.0, green: 1.0, blue: 1.0, alpha: 0.065)
  }

  override var dividerThickness: CGFloat { 1.0 }
}

private final class WorkbenchSplitViewController: NSSplitViewController {
  private let model: GrotModel
  private var railItem: NSSplitViewItem!
  private var centerItem: NSSplitViewItem!
  private var inspectorItem: NSSplitViewItem!
  private var appliedInitialWidths = false

  private static let defaultRailWidth: CGFloat = 212
  private static let defaultInspectorWidth: CGFloat = 280

  init(model: GrotModel) {
    self.model = model
    super.init(nibName: nil, bundle: nil)
  }

  required init?(coder: NSCoder) { fatalError("init(coder:) not supported") }

  override func loadView() {
    let sv = GrotSplitView()
    sv.isVertical = true
    sv.dividerStyle = .thin
    sv.delegate = self
    self.splitView = sv
    self.view = sv
  }

  override func viewDidLoad() {
    super.viewDidLoad()

    let railVC = NSHostingController(rootView: RailView(model: model))
    railVC.sizingOptions = []
    railItem = NSSplitViewItem(viewController: railVC)
    railItem.minimumThickness = 170
    railItem.maximumThickness = 320
    railItem.holdingPriority = NSLayoutConstraint.Priority(260)
    railItem.canCollapse = true

    let centerVC = NSHostingController(rootView: CenterStageView(model: model))
    centerVC.sizingOptions = []
    centerItem = NSSplitViewItem(viewController: centerVC)
    centerItem.minimumThickness = 420
    centerItem.holdingPriority = NSLayoutConstraint.Priority(200)
    centerItem.canCollapse = false

    let inspVC = NSHostingController(rootView: InspectorView(model: model))
    inspVC.sizingOptions = []
    inspectorItem = NSSplitViewItem(viewController: inspVC)
    inspectorItem.minimumThickness = 220
    inspectorItem.maximumThickness = 380
    inspectorItem.holdingPriority = NSLayoutConstraint.Priority(260)
    inspectorItem.canCollapse = true

    addSplitViewItem(railItem)
    addSplitViewItem(centerItem)
    addSplitViewItem(inspectorItem)
  }

  override func viewDidLayout() {
    super.viewDidLayout()
    guard !appliedInitialWidths, splitView.bounds.width >= 600 else { return }
    appliedInitialWidths = true
    let totalW = splitView.bounds.width
    splitView.setPosition(Self.defaultRailWidth, ofDividerAt: 0)
    splitView.setPosition(totalW - Self.defaultInspectorWidth, ofDividerAt: 1)
  }

  func syncVisibility(sidebar: Bool, inspector: Bool) {
    if railItem.isCollapsed == sidebar {
      railItem.isCollapsed = !sidebar
    }
    if inspectorItem.isCollapsed == inspector {
      inspectorItem.isCollapsed = !inspector
    }
  }
}

private struct WorkbenchSplitView: NSViewControllerRepresentable {
  let model: GrotModel
  let isSidebarVisible: Bool
  let isInspectorVisible: Bool

  func makeNSViewController(context: Context) -> WorkbenchSplitViewController {
    let vc = WorkbenchSplitViewController(model: model)
    return vc
  }

  func updateNSViewController(_ vc: WorkbenchSplitViewController, context: Context) {
    vc.syncVisibility(sidebar: isSidebarVisible, inspector: isInspectorVisible)
  }
}
