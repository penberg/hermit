import AppKit
import SwiftUI

// MARK: - Native AppKit Text Field with Palette Key Handling (↑/↓/↩/Esc)

private struct PaletteSearchField: NSViewRepresentable {
  @Binding var text: String
  var placeholder: String
  var onMoveUp: () -> Void
  var onMoveDown: () -> Void
  var onSubmit: () -> Void
  var onCancel: () -> Void

  final class Coordinator: NSObject, NSTextFieldDelegate {
    var parent: PaletteSearchField

    init(_ parent: PaletteSearchField) {
      self.parent = parent
    }

    func controlTextDidChange(_ obj: Notification) {
      guard let field = obj.object as? NSTextField else { return }
      parent.text = field.stringValue
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
      if selector == #selector(NSResponder.moveUp(_:)) {
        parent.onMoveUp()
        return true
      }
      if selector == #selector(NSResponder.moveDown(_:)) {
        parent.onMoveDown()
        return true
      }
      if selector == #selector(NSResponder.insertNewline(_:)) {
        parent.onSubmit()
        return true
      }
      if selector == #selector(NSResponder.cancelOperation(_:)) {
        parent.onCancel()
        return true
      }
      return false
    }
  }

  func makeCoordinator() -> Coordinator { Coordinator(self) }

  func makeNSView(context: Context) -> NSTextField {
    let field = NSTextField(string: text)
    field.delegate = context.coordinator
    field.isBordered = false
    field.isBezeled = false
    field.drawsBackground = false
    field.focusRingType = .none
    field.font = GrotFont.nsSans(14, weight: .regular)
    field.textColor = NSColor(srgbRed: 0.969, green: 0.973, blue: 0.973, alpha: 1.0)
    field.placeholderAttributedString = NSAttributedString(
      string: placeholder,
      attributes: [
        .font: GrotFont.nsSans(14, weight: .regular),
        .foregroundColor: NSColor(srgbRed: 0.40, green: 0.43, blue: 0.48, alpha: 1.0),
      ]
    )
    DispatchQueue.main.async {
      field.window?.makeFirstResponder(field)
    }
    return field
  }

  func updateNSView(_ nsView: NSTextField, context: Context) {
    context.coordinator.parent = self
    if nsView.stringValue != text {
      nsView.stringValue = text
    }
  }
}

// MARK: - Command Palette Modal Overlay

struct CommandPaletteView: View {
  @Bindable var model: GrotModel
  @State private var query: String = ""
  @State private var selectedIndex: Int = 0
  @State private var hoveredId: Int?

  private var matches: [PaletteEntry] {
    let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
    if trimmed.isEmpty {
      return Array(model.palette.prefix(40))
    }
    let q = trimmed.lowercased()
    var prefixHits: [PaletteEntry] = []
    var otherHits: [PaletteEntry] = []
    for item in model.palette {
      let nameLower = item.name.lowercased()
      if nameLower.hasPrefix(q) {
        prefixHits.append(item)
      } else if nameLower.contains(q) || item.sub.lowercased().contains(q) {
        otherHits.append(item)
      }
      if prefixHits.count >= 40 { break }
    }
    var out = prefixHits
    if out.count < 40 {
      out.append(contentsOf: otherHits.prefix(40 - out.count))
    }
    return out
  }

  var body: some View {
    ZStack(alignment: .top) {
      // Dimmed backdrop (click outside dismisses)
      Color.black.opacity(0.45)
        .ignoresSafeArea()
        .onTapGesture { model.closePalette() }

      // Floating obsidian palette panel
      VStack(spacing: 0) {
        HStack(spacing: 10) {
          Text("⌕")
            .font(GrotFont.sans(15))
            .foregroundStyle(GrotColor.textDim)

          PaletteSearchField(
            text: $query,
            placeholder: "Jump to module, type, or function…",
            onMoveUp: {
              if selectedIndex > 0 { selectedIndex -= 1 }
            },
            onMoveDown: {
              if selectedIndex + 1 < matches.count { selectedIndex += 1 }
            },
            onSubmit: {
              selectCurrent()
            },
            onCancel: {
              model.closePalette()
            }
          )
          .frame(height: 22)

          Text("ESC")
            .font(GrotFont.mono(9.5, weight: .medium))
            .foregroundStyle(GrotColor.textDim)
            .padding(.horizontal, 5)
            .padding(.vertical, 2)
            .overlay(
              RoundedRectangle(cornerRadius: 4)
                .stroke(GrotColor.borderSubtle, lineWidth: 1)
            )
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 13)
        .overlay(alignment: .bottom) {
          Rectangle().fill(Color.white.opacity(0.08)).frame(height: 1)
        }

        // Results list
        if matches.isEmpty {
          Text("No matches")
            .font(GrotFont.sans(12.5))
            .foregroundStyle(GrotColor.textDim)
            .frame(maxWidth: .infinity)
            .padding(.vertical, 28)
        } else {
          ScrollViewReader { proxy in
            ScrollView(.vertical, showsIndicators: true) {
              LazyVStack(spacing: 0) {
                ForEach(Array(matches.enumerated()), id: \.element.id) { idx, item in
                  let isSelected = idx == selectedIndex
                  let isHovered = hoveredId == item.id
                  Button(action: {
                    activate(item)
                  }) {
                    HStack(spacing: 10) {
                      Text(item.tag)
                        .font(GrotFont.mono(10, weight: .medium))
                        .foregroundStyle(tagColor(item.tag))
                        .frame(minWidth: 34)
                        .padding(.horizontal, 5)
                        .padding(.vertical, 2)
                        .background(
                          RoundedRectangle(cornerRadius: 4)
                            .fill(Color.white.opacity(0.04))
                        )
                        .overlay(
                          RoundedRectangle(cornerRadius: 4)
                            .stroke(GrotColor.borderSubtle, lineWidth: 1)
                        )

                      Text(item.name)
                        .font(GrotFont.mono(12))
                        .foregroundStyle(isSelected ? Color.white : GrotColor.textPrimary)
                        .lineLimit(1)
                        .truncationMode(.tail)

                      Spacer(minLength: 8)

                      Text(item.sub)
                        .font(GrotFont.mono(11))
                        .foregroundStyle(GrotColor.textDim)
                        .lineLimit(1)
                    }
                    .padding(.horizontal, 14)
                    .padding(.vertical, 8)
                    .background(
                      isSelected
                        ? GrotColor.indigo.opacity(0.18)
                        : (isHovered ? Color.white.opacity(0.05) : Color.clear)
                    )
                    .overlay(alignment: .bottom) {
                      Rectangle().fill(Color.white.opacity(0.045)).frame(height: 1)
                    }
                    .contentShape(Rectangle())
                  }
                  .buttonStyle(.plain)
                  .id(item.id)
                  .onHover { over in
                    hoveredId = over ? item.id : (hoveredId == item.id ? nil : hoveredId)
                  }
                }
              }
            }
            .frame(maxHeight: 330)
            .onChange(of: selectedIndex) { _, newVal in
              if newVal >= 0 && newVal < matches.count {
                proxy.scrollTo(matches[newVal].id, anchor: .center)
              }
            }
          }
        }
      }
      .frame(width: 540)
      .background(GrotColor.palette, in: RoundedRectangle(cornerRadius: 11))
      .overlay(
        RoundedRectangle(cornerRadius: 11)
          .stroke(GrotColor.borderModal, lineWidth: 1)
      )
      .shadow(color: Color.black.opacity(0.70), radius: 32, x: 0, y: 18)
      .padding(.top, 78)
    }
    .onChange(of: query) { _, _ in
      selectedIndex = 0
    }
  }

  private func tagColor(_ tag: String) -> Color {
    switch tag {
    case "MOD":  return GrotColor.indigoBright
    case "TYPE": return GrotColor.dotPurple
    default:     return GrotColor.textMuted
    }
  }

  private func selectCurrent() {
    guard selectedIndex >= 0 && selectedIndex < matches.count else { return }
    activate(matches[selectedIndex])
  }

  private func activate(_ item: PaletteEntry) {
    model.closePalette()
    model.dispatchAction(kind: item.actKind, id: item.actId)
  }
}
