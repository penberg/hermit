import AppKit
import SwiftUI

@MainActor
final class GrotAppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
  private var mainWindow: NSWindow?
  private var keyMonitor: Any?
  private let initialTitle: String

  init(initialTitle: String) {
    self.initialTitle = initialTitle
    super.init()
  }

  func applicationDidFinishLaunching(_ notification: Notification) {
    GrotModel.shared.workspaceTitle = initialTitle
    buildMainMenu()
    createMainWindow()
    installKeyMonitor()
    NSApp.activate(ignoringOtherApps: true)
  }

  func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
    GrotRuntime.shared.requestQuit()
    return .terminateCancel
  }

  func windowWillClose(_ notification: Notification) {
    GrotRuntime.shared.requestQuit()
  }

  func teardown() {
    if let monitor = keyMonitor {
      NSEvent.removeMonitor(monitor)
      keyMonitor = nil
    }
    if let window = mainWindow {
      window.delegate = nil
      window.close()
      mainWindow = nil
    }
  }

  func application(_ application: NSApplication, open urls: [URL]) {
    if let first = urls.first {
      GrotModel.shared.openFolder(path: first.path)
      mainWindow?.makeKeyAndOrderFront(nil)
      NSApp.activate(ignoringOtherApps: true)
    }
  }

  // MARK: - Window Creation

  private func createMainWindow() {
    let rect = NSRect(x: 0, y: 0, width: 1440, height: 880)
    let style: NSWindow.StyleMask = [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]
    let window = NSWindow(contentRect: rect, styleMask: style, backing: .buffered, defer: false)
    window.title = GrotModel.shared.windowTitle
    window.titleVisibility = .hidden
    window.titlebarAppearsTransparent = true
    window.isMovableByWindowBackground = false
    window.appearance = NSAppearance(named: .darkAqua)
    window.backgroundColor = GrotColor.canvasNS
    window.minSize = NSSize(width: 860, height: 560)
    window.delegate = self

    let hosting = NSHostingController(rootView: WorkbenchView(model: GrotModel.shared))
    window.contentViewController = hosting
    window.center()
    window.setFrameAutosaveName("GrotMainWindow")
    window.makeKeyAndOrderFront(nil)

    // Align native traffic lights vertically inside the 38pt custom titlebar
    repositionTrafficLights(in: window)
    mainWindow = window
  }

  func windowDidResize(_ notification: Notification) {
    if let window = notification.object as? NSWindow {
      repositionTrafficLights(in: window)
    }
  }

  private func repositionTrafficLights(in window: NSWindow) {
    let buttons: [NSWindow.ButtonType] = [.closeButton, .miniaturizeButton, .zoomButton]
    for type in buttons {
      guard let btn = window.standardWindowButton(type), let superview = btn.superview else { continue }
      var frame = btn.frame
      let targetY = superview.bounds.height - 25.0
      if abs(frame.origin.y - targetY) > 0.5 {
        frame.origin.y = targetY
        btn.setFrameOrigin(frame.origin)
      }
    }
  }

  // MARK: - Local Key Monitor (Esc & `/` shortcuts)

  private func installKeyMonitor() {
    keyMonitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
      let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)

      // Escape: dismiss palette, return to map, or clear spotlight
      if event.keyCode == 53 && flags.isEmpty {
        if GrotModel.shared.handleEscape() {
          return nil
        }
        return event
      }

      // `/` opens Command Palette when not typing into a text field / find bar
      if event.charactersIgnoringModifiers == "/" && flags.isEmpty {
        let firstResp = NSApp.keyWindow?.firstResponder
        let inEditableText: Bool
        if let tv = firstResp as? NSTextView {
          inEditableText = tv.isEditable
        } else {
          inEditableText = firstResp is NSTextField
        }
        if !inEditableText && !GrotModel.shared.isPaletteOpen && GrotModel.shared.hasWorkspace {
          GrotModel.shared.openPalette()
          return nil
        }
      }

      return event
    }
  }

  // MARK: - Native macOS Menu Bar

  private func buildMainMenu() {
    let mainMenu = NSMenu()

    // App menu ("grot")
    let appMenuItem = NSMenuItem()
    let appMenu = NSMenu(title: "grot")
    appMenu.addItem(withTitle: "About grot", action: #selector(NSApplication.orderFrontStandardAboutPanel(_:)), keyEquivalent: "")
    appMenu.addItem(.separator())
    appMenu.addItem(withTitle: "Hide grot", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h")
    let hideOthers = appMenu.addItem(withTitle: "Hide Others", action: #selector(NSApplication.hideOtherApplications(_:)), keyEquivalent: "h")
    hideOthers.keyEquivalentModifierMask = [.command, .option]
    appMenu.addItem(withTitle: "Show All", action: #selector(NSApplication.unhideAllApplications(_:)), keyEquivalent: "")
    appMenu.addItem(.separator())
    appMenu.addItem(withTitle: "Quit grot", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
    appMenuItem.submenu = appMenu
    mainMenu.addItem(appMenuItem)

    // File menu
    let fileMenuItem = NSMenuItem()
    let fileMenu = NSMenu(title: "File")
    let openItem = fileMenu.addItem(withTitle: "Open Folder…", action: #selector(menuOpenFolder), keyEquivalent: "o")
    openItem.target = self
    let reloadItem = fileMenu.addItem(withTitle: "Reload Workspace", action: #selector(menuReloadWorkspace), keyEquivalent: "r")
    reloadItem.target = self
    fileMenu.addItem(.separator())
    fileMenu.addItem(withTitle: "Close Window", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
    fileMenuItem.submenu = fileMenu
    mainMenu.addItem(fileMenuItem)

    // Edit menu (enables ⌘C, ⌘A, ⌘F in NSTextView & palette)
    let editMenuItem = NSMenuItem()
    let editMenu = NSMenu(title: "Edit")
    editMenu.addItem(withTitle: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
    editMenu.addItem(withTitle: "Paste", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
    editMenu.addItem(withTitle: "Cut", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
    editMenu.addItem(withTitle: "Select All", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
    editMenu.addItem(.separator())
    let findItem = editMenu.addItem(withTitle: "Find…", action: #selector(NSTextView.performFindPanelAction(_:)), keyEquivalent: "f")
    findItem.tag = Int(NSTextFinder.Action.showFindInterface.rawValue)
    let findNext = editMenu.addItem(withTitle: "Find Next", action: #selector(NSTextView.performFindPanelAction(_:)), keyEquivalent: "g")
    findNext.tag = Int(NSTextFinder.Action.nextMatch.rawValue)
    let findPrev = editMenu.addItem(withTitle: "Find Previous", action: #selector(NSTextView.performFindPanelAction(_:)), keyEquivalent: "G")
    findPrev.tag = Int(NSTextFinder.Action.previousMatch.rawValue)
    editMenuItem.submenu = editMenu
    mainMenu.addItem(editMenuItem)

    // View menu
    let viewMenuItem = NSMenuItem()
    let viewMenu = NSMenu(title: "View")
    let palItem = viewMenu.addItem(withTitle: "Command Palette…", action: #selector(menuCommandPalette), keyEquivalent: "k")
    palItem.target = self
    let mapItem = viewMenu.addItem(withTitle: "System Map", action: #selector(menuSystemMap), keyEquivalent: "")
    mapItem.target = self
    viewMenu.addItem(.separator())

    let zoomIn = viewMenu.addItem(withTitle: "Zoom In", action: #selector(menuZoomIn), keyEquivalent: "=")
    zoomIn.target = self
    let zoomOut = viewMenu.addItem(withTitle: "Zoom Out", action: #selector(menuZoomOut), keyEquivalent: "-")
    zoomOut.target = self
    let actualSize = viewMenu.addItem(withTitle: "Actual Size", action: #selector(menuActualSize), keyEquivalent: "0")
    actualSize.target = self
    let fitMap = viewMenu.addItem(withTitle: "Fit System Map", action: #selector(menuFitMap), keyEquivalent: "0")
    fitMap.keyEquivalentModifierMask = [.command, .shift]
    fitMap.target = self
    viewMenu.addItem(.separator())

    let toggleSide = viewMenu.addItem(withTitle: "Toggle Module Rail", action: #selector(menuToggleSidebar), keyEquivalent: "s")
    toggleSide.keyEquivalentModifierMask = [.command, .option]
    toggleSide.target = self
    let toggleInsp = viewMenu.addItem(withTitle: "Toggle Inspector", action: #selector(menuToggleInspector), keyEquivalent: "i")
    toggleInsp.keyEquivalentModifierMask = [.command, .option]
    toggleInsp.target = self

    viewMenuItem.submenu = viewMenu
    mainMenu.addItem(viewMenuItem)

    // Window menu
    let winMenuItem = NSMenuItem()
    let winMenu = NSMenu(title: "Window")
    winMenu.addItem(withTitle: "Minimize", action: #selector(NSWindow.performMiniaturize(_:)), keyEquivalent: "m")
    winMenu.addItem(withTitle: "Zoom", action: #selector(NSWindow.performZoom(_:)), keyEquivalent: "")
    winMenu.addItem(.separator())
    winMenu.addItem(withTitle: "Bring All to Front", action: #selector(NSApplication.arrangeInFront(_:)), keyEquivalent: "")
    winMenuItem.submenu = winMenu
    mainMenu.addItem(winMenuItem)

    NSApp.mainMenu = mainMenu
    NSApp.windowsMenu = winMenu
  }

  // MARK: - Menu Actions

  @objc private func menuOpenFolder() {
    GrotModel.shared.presentOpenFolderPanel()
  }

  @objc private func menuReloadWorkspace() {
    GrotModel.shared.reloadWorkspace()
  }

  @objc private func menuCommandPalette() {
    GrotModel.shared.openPalette()
  }

  @objc private func menuSystemMap() {
    GrotModel.shared.backToMap()
  }

  @objc private func menuZoomIn() {
    GrotModel.shared.sendZoomCommand(.zoomIn)
  }

  @objc private func menuZoomOut() {
    GrotModel.shared.sendZoomCommand(.zoomOut)
  }

  @objc private func menuActualSize() {
    GrotModel.shared.sendZoomCommand(.actualSize)
  }

  @objc private func menuFitMap() {
    GrotModel.shared.sendZoomCommand(.resetFit)
  }

  @objc private func menuToggleSidebar() {
    GrotModel.shared.isSidebarVisible.toggle()
  }

  @objc private func menuToggleInspector() {
    GrotModel.shared.isInspectorVisible.toggle()
  }
}
