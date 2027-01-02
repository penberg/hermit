import SwiftUI

struct RailView: View {
  @Bindable var model: GrotModel

  var body: some View {
    ScrollView(.vertical, showsIndicators: true) {
      VStack(alignment: .leading, spacing: 1) {
        // System Map root row
        RailRowButton(
          isActive: model.rail.mapAllActive,
          action: { model.selectAll() }
        ) {
          Text("◈")
            .font(GrotFont.sans(11))
            .foregroundStyle(model.rail.mapAllActive ? GrotColor.indigo : GrotColor.textDim)
            .frame(width: 10)
          Text("System Map")
            .font(GrotFont.sans(12.5, weight: model.rail.mapAllActive ? .medium : .regular))
            .lineLimit(1)
          Spacer(minLength: 0)
        }

        // Directory-grouped modules
        ForEach(model.rail.groups) { group in
          Text(group.label.uppercased())
            .font(GrotFont.sans(10, weight: .bold))
            .tracking(0.7)
            .foregroundStyle(GrotColor.textDim)
            .padding(.top, 14)
            .padding(.bottom, 4)
            .padding(.horizontal, 10)

          ForEach(group.modules) { mod in
            RailRowButton(
              isActive: mod.active,
              action: { model.selectModule(mod.id) }
            ) {
              Circle()
                .fill(GrotColor.semantic(mod.dotColor))
                .frame(width: 6, height: 6)
                .padding(.horizontal, 2)
              Text(mod.name)
                .font(GrotFont.sans(12.5, weight: mod.active ? .medium : .regular))
                .lineLimit(1)
                .truncationMode(.tail)
              Spacer(minLength: 0)
            }
          }
        }
      }
      .padding(.top, 10)
      .padding(.bottom, 20)
      .padding(.horizontal, 4)
    }
    .background(GrotColor.pane)
  }
}

private struct RailRowButton<Content: View>: View {
  let isActive: Bool
  let action: () -> Void
  @ViewBuilder let content: () -> Content
  @State private var isHovered = false

  var body: some View {
    Button(action: action) {
      HStack(spacing: 8) {
        content()
      }
      .foregroundStyle(
        isActive ? Color.white : (isHovered ? GrotColor.textBright : GrotColor.textMuted)
      )
      .padding(.horizontal, 8)
      .padding(.vertical, 5)
      .frame(maxWidth: .infinity, alignment: .leading)
      .background(
        RoundedRectangle(cornerRadius: 6)
          .fill(
            isActive
              ? GrotColor.indigoSoft
              : (isHovered ? Color.white.opacity(0.05) : Color.clear)
          )
      )
      .contentShape(Rectangle())
    }
    .buttonStyle(.plain)
    .onHover { isHovered = $0 }
  }
}
