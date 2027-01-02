import SwiftUI

struct InspectorView: View {
  @Bindable var model: GrotModel
  @State private var actionHovered = false

  var body: some View {
    ScrollView(.vertical, showsIndicators: true) {
      VStack(alignment: .leading, spacing: 4) {
        // Header row: title, subtitle, action button
        HStack(alignment: .center, spacing: 8) {
          Text(model.inspector.title.isEmpty ? "grot" : model.inspector.title)
            .font(GrotFont.mono(13.5, weight: .semibold))
            .foregroundStyle(GrotColor.textBright)
            .lineLimit(1)
            .truncationMode(.tail)

          if !model.inspector.sub.isEmpty {
            Text(model.inspector.sub)
              .font(GrotFont.mono(11.5))
              .foregroundStyle(GrotColor.textDim)
              .lineLimit(1)
          }

          Spacer(minLength: 4)

          if !model.inspector.actionLabel.isEmpty && model.inspector.actionKind != GROT_ACT_NONE {
            Button(action: {
              model.dispatchAction(kind: model.inspector.actionKind, id: model.inspector.actionId)
            }) {
              Text(model.inspector.actionLabel)
                .font(GrotFont.sans(11.5, weight: .medium))
                .foregroundStyle(actionHovered ? GrotColor.textBright : GrotColor.textMuted)
                .padding(.horizontal, 9)
                .padding(.vertical, 4)
                .background(
                  RoundedRectangle(cornerRadius: 5)
                    .fill(actionHovered ? Color.white.opacity(0.06) : Color.clear)
                )
                .overlay(
                  RoundedRectangle(cornerRadius: 5)
                    .stroke(actionHovered ? GrotColor.borderHover : GrotColor.borderSubtle, lineWidth: 1)
                )
            }
            .buttonStyle(.plain)
            .onHover { actionHovered = $0 }
          }
        }
        .padding(.bottom, 4)

        // Content blocks
        ForEach(model.inspector.blocks) { block in
          switch block {
          case .doc(_, let text):
            Text(text)
              .font(GrotFont.sans(12))
              .foregroundStyle(GrotColor.textMuted)
              .fixedSize(horizontal: false, vertical: true)
              .textSelection(.enabled)
              .padding(.top, 2)

          case .section(_, let title):
            Text(title.uppercased())
              .font(GrotFont.sans(10, weight: .bold))
              .tracking(0.7)
              .foregroundStyle(GrotColor.textDim)
              .padding(.top, 14)
              .padding(.bottom, 4)

          case .pills(_, let items):
            FlowLayout(spacing: 5, lineSpacing: 5) {
              ForEach(items) { pill in
                InspectorPillView(pill: pill) {
                  model.dispatchAction(kind: pill.actKind, id: pill.actId)
                }
              }
            }

          case .item(_, let prefix, let label, let color, let actKind, let actId):
            InspectorSymbolRow(
              prefix: prefix,
              label: label,
              color: GrotColor.semantic(color),
              clickable: actKind != GROT_ACT_NONE
            ) {
              model.dispatchAction(kind: actKind, id: actId)
            }

          case .clause(_, let prefix, let expr, let color):
            let isEnsures = (color == GROT_DOT_GREEN)
            let accent = isEnsures ? GrotColor.dotGreen : GrotColor.dotAmber
            Text("\(prefix) \(expr)")
              .font(GrotFont.mono(11))
              .foregroundStyle(accent)
              .fixedSize(horizontal: false, vertical: true)
              .frame(maxWidth: .infinity, alignment: .leading)
              .padding(.horizontal, 8)
              .padding(.vertical, 5)
              .background(
                RoundedRectangle(cornerRadius: 6)
                  .fill(accent.opacity(0.09))
              )
              .overlay(
                RoundedRectangle(cornerRadius: 6)
                  .stroke(accent.opacity(isEnsures ? 0.18 : 0.16), lineWidth: 1)
              )
              .textSelection(.enabled)
              .padding(.bottom, 2)
          }
        }
      }
      .padding(.horizontal, 18)
      .padding(.top, 18)
      .padding(.bottom, 28)
      .frame(maxWidth: .infinity, alignment: .leading)
    }
    .background(GrotColor.pane)
  }
}

private struct InspectorPillView: View {
  let pill: InspectorPill
  let action: () -> Void
  @State private var isHovered = false

  private var isClickable: Bool { pill.actKind != GROT_ACT_NONE }
  private var isUpstream: Bool { pill.color == GROT_DOT_BLUE }

  var body: some View {
    if isClickable {
      Button(action: action) {
        Text(pill.label)
          .font(GrotFont.mono(11))
          .foregroundStyle(
            isHovered
              ? Color.white
              : (isUpstream ? GrotColor.indigoBright : Color(red: 0.737, green: 0.761, blue: 0.808))
          )
          .padding(.horizontal, 7)
          .padding(.vertical, 2.5)
          .background(
            RoundedRectangle(cornerRadius: 5)
              .fill(
                isUpstream
                  ? (isHovered ? GrotColor.indigoPillBgHover : GrotColor.indigoPillBg)
                  : (isHovered ? GrotColor.pillBgHover : GrotColor.pillBg)
              )
          )
          .overlay(
            RoundedRectangle(cornerRadius: 5)
              .stroke(
                isUpstream
                  ? GrotColor.indigo.opacity(isHovered ? 0.42 : 0.25)
                  : Color.white.opacity(isHovered ? 0.18 : 0.075),
                lineWidth: 1
              )
          )
      }
      .buttonStyle(.plain)
      .onHover { isHovered = $0 }
    } else if pill.label == "—" {
      Text(pill.label)
        .font(GrotFont.mono(11))
        .foregroundStyle(GrotColor.textDim)
    } else {
      Text(pill.label)
        .font(GrotFont.mono(11))
        .foregroundStyle(Color(red: 0.737, green: 0.761, blue: 0.808))
        .padding(.horizontal, 7)
        .padding(.vertical, 2.5)
        .background(RoundedRectangle(cornerRadius: 5).fill(GrotColor.pillBg))
        .overlay(
          RoundedRectangle(cornerRadius: 5)
            .stroke(Color.white.opacity(0.075), lineWidth: 1)
        )
    }
  }
}

private struct InspectorSymbolRow: View {
  let prefix: String
  let label: String
  let color: Color
  let clickable: Bool
  let action: () -> Void
  @State private var isHovered = false

  var body: some View {
    Button(action: { if clickable { action() } }) {
      HStack(spacing: 8) {
        Text(prefix)
          .font(GrotFont.mono(11.5, weight: .medium))
          .foregroundStyle(color)
          .frame(width: 12, alignment: .center)
        Text(label)
          .font(GrotFont.mono(11.5))
          .foregroundStyle(isHovered && clickable ? Color.white : GrotColor.textSecondary)
          .lineLimit(1)
          .truncationMode(.tail)
        Spacer(minLength: 0)
      }
      .padding(.horizontal, 6)
      .padding(.vertical, 4)
      .background(
        RoundedRectangle(cornerRadius: 5)
          .fill(isHovered && clickable ? Color.white.opacity(0.05) : Color.clear)
      )
      .contentShape(Rectangle())
    }
    .buttonStyle(.plain)
    .onHover { isHovered = $0 }
  }
}

// MARK: - Wrapping Pill Flow Layout

struct FlowLayout: Layout {
  var spacing: CGFloat = 5
  var lineSpacing: CGFloat = 5

  func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
    let maxW = proposal.width ?? .infinity
    var x: CGFloat = 0
    var y: CGFloat = 0
    var rowH: CGFloat = 0
    var usedW: CGFloat = 0

    for subview in subviews {
      let sz = subview.sizeThatFits(.unspecified)
      if x > 0 && x + sz.width > maxW {
        x = 0
        y += rowH + lineSpacing
        rowH = 0
      }
      x += sz.width + spacing
      usedW = max(usedW, x - spacing)
      rowH = max(rowH, sz.height)
    }
    return CGSize(width: min(usedW, maxW), height: y + rowH)
  }

  func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
    var x = bounds.minX
    var y = bounds.minY
    var rowH: CGFloat = 0

    for subview in subviews {
      let sz = subview.sizeThatFits(.unspecified)
      if x > bounds.minX && x + sz.width > bounds.maxX {
        x = bounds.minX
        y += rowH + lineSpacing
        rowH = 0
      }
      subview.place(at: CGPoint(x: x, y: y), proposal: ProposedViewSize(sz))
      x += sz.width + spacing
      rowH = max(rowH, sz.height)
    }
  }
}
