import AppKit
import SwiftUI

enum GrotColor {
  // Surfaces (quiet obsidian shell matching grot's visual language)
  static let canvasNS = NSColor(srgbRed: 0.031, green: 0.035, blue: 0.043, alpha: 1.0) // #08090b
  static let titlebarNS = NSColor(srgbRed: 0.043, green: 0.047, blue: 0.059, alpha: 1.0) // #0b0c0f
  static let paneNS = NSColor(srgbRed: 0.051, green: 0.055, blue: 0.071, alpha: 1.0) // #0d0e12
  static let gutterNS = NSColor(srgbRed: 0.039, green: 0.043, blue: 0.055, alpha: 1.0) // #0a0b0e
  static let paletteNS = NSColor(srgbRed: 0.067, green: 0.075, blue: 0.098, alpha: 1.0) // #111319
  static let pillBgNS = NSColor(srgbRed: 0.078, green: 0.086, blue: 0.114, alpha: 1.0) // #14161d

  static let canvas = Color(nsColor: canvasNS)
  static let titlebar = Color(nsColor: titlebarNS)
  static let pane = Color(nsColor: paneNS)
  static let gutter = Color(nsColor: gutterNS)
  static let palette = Color(nsColor: paletteNS)
  static let pillBg = Color(nsColor: pillBgNS)
  static let pillBgHover = Color(red: 0.110, green: 0.125, blue: 0.165) // #1c202a
  static let cmdBg = Color(red: 0.075, green: 0.082, blue: 0.106) // #13151b
  static let cmdBgHover = Color(red: 0.094, green: 0.106, blue: 0.137) // #181b23

  // Borders & hairlines
  static let hairline = Color.white.opacity(0.065)
  static let borderSubtle = Color.white.opacity(0.08)
  static let borderHover = Color.white.opacity(0.16)
  static let borderModal = Color.white.opacity(0.13)

  // Text
  static let textPrimary = Color(red: 0.925, green: 0.933, blue: 0.949) // #eceef2
  static let textBright = Color(red: 0.945, green: 0.953, blue: 0.965) // #f1f3f6
  static let textSecondary = Color(red: 0.620, green: 0.643, blue: 0.690) // #9ea4b0
  static let textMuted = Color(red: 0.541, green: 0.565, blue: 0.620) // #8a909e
  static let textDim = Color(red: 0.322, green: 0.345, blue: 0.400) // #525866

  // Accent (indigo)
  static let indigo = Color(red: 0.486, green: 0.529, blue: 0.969) // #7c87f7
  static let indigoBright = Color(red: 0.604, green: 0.639, blue: 1.000) // #9aa3ff
  static let indigoSoft = Color(red: 0.486, green: 0.529, blue: 0.969).opacity(0.14)
  static let indigoPillBg = Color(red: 0.486, green: 0.529, blue: 0.969).opacity(0.09)
  static let indigoPillBgHover = Color(red: 0.486, green: 0.529, blue: 0.969).opacity(0.20)
  static let indigoPillBorder = Color(red: 0.486, green: 0.529, blue: 0.969).opacity(0.26)

  // Semantic dot & badge colors
  static let dotDim = Color(red: 0.322, green: 0.345, blue: 0.400) // #525866
  static let dotGreen = Color(red: 0.220, green: 0.698, blue: 0.475) // #38b279
  static let dotRed = Color(red: 0.898, green: 0.325, blue: 0.345) // #e55358
  static let dotAmber = Color(red: 0.886, green: 0.667, blue: 0.267) // #e2aa44
  static let dotPurple = Color(red: 0.655, green: 0.545, blue: 0.980) // #a78bfa
  static let dotBlue = Color(red: 0.486, green: 0.529, blue: 0.969) // #7c87f7

  static func semantic(_ code: Int32) -> Color {
    switch code {
    case GROT_DOT_GREEN:  return dotGreen
    case GROT_DOT_RED:    return dotRed
    case GROT_DOT_AMBER:  return dotAmber
    case GROT_DOT_PURPLE: return dotPurple
    case GROT_DOT_BLUE:   return dotBlue
    default:              return dotDim
    }
  }

  static func semanticCG(_ code: Int32, alpha: CGFloat) -> CGColor {
    switch code {
    case GROT_DOT_GREEN:  return CGColor(srgbRed: 0.22, green: 0.70, blue: 0.47, alpha: alpha)
    case GROT_DOT_RED:    return CGColor(srgbRed: 0.90, green: 0.33, blue: 0.35, alpha: alpha)
    case GROT_DOT_AMBER:  return CGColor(srgbRed: 0.89, green: 0.67, blue: 0.27, alpha: alpha)
    case GROT_DOT_PURPLE: return CGColor(srgbRed: 0.65, green: 0.55, blue: 0.98, alpha: alpha)
    case GROT_DOT_BLUE:   return CGColor(srgbRed: 0.49, green: 0.53, blue: 0.97, alpha: alpha)
    default:              return CGColor(srgbRed: 0.32, green: 0.35, blue: 0.40, alpha: alpha)
    }
  }
}

enum GrotFont {
  static func mono(_ size: CGFloat, weight: Font.Weight = .regular) -> Font {
    .system(size: size, weight: weight, design: .monospaced)
  }

  static func sans(_ size: CGFloat, weight: Font.Weight = .regular) -> Font {
    .system(size: size, weight: weight, design: .default)
  }

  static func nsMono(_ size: CGFloat, weight: NSFont.Weight = .regular) -> NSFont {
    NSFont.monospacedSystemFont(ofSize: size, weight: weight)
  }

  static func nsSans(_ size: CGFloat, weight: NSFont.Weight = .regular) -> NSFont {
    NSFont.systemFont(ofSize: size, weight: weight)
  }
}
