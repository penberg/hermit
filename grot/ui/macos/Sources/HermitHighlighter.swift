import AppKit
import Foundation

enum HermitHighlighter {
  private static let keywords: Set<String> = [
    "fn", "struct", "enum", "effect", "interface", "spec", "prop", "import", "export",
    "const", "let", "var", "if", "else", "while", "match", "with", "return", "break",
    "continue", "as", "uses", "true", "false", "self", "Self",
  ]

  private static let contractKeywords: Set<String> = [
    "requires", "ensures", "invariant", "old", "assert",
  ]

  private static let primitiveTypes: Set<String> = [
    "i8", "i16", "i32", "i64", "isize", "u8", "u16", "u32", "u64", "usize", "bool",
    "void", "Ref", "Mut", "Slice", "MutSlice", "Linear", "Free", "Eq", "Region", "Static",
  ]

  private static let baseColor = NSColor(srgbRed: 0.902, green: 0.910, blue: 0.925, alpha: 1.0) // #e6e8ec
  private static let kwColor = NSColor(srgbRed: 0.655, green: 0.545, blue: 0.980, alpha: 1.0)   // #a78bfa
  private static let ctColor = NSColor(srgbRed: 0.886, green: 0.667, blue: 0.267, alpha: 1.0)   // #e2aa44
  private static let tyColor = NSColor(srgbRed: 0.490, green: 0.827, blue: 0.988, alpha: 1.0)   // #7dd3fc
  private static let strColor = NSColor(srgbRed: 0.431, green: 0.906, blue: 0.718, alpha: 1.0)  // #6ee7b7
  private static let numColor = NSColor(srgbRed: 0.992, green: 0.729, blue: 0.455, alpha: 1.0)  // #fdba74
  private static let cmtColor = NSColor(srgbRed: 0.337, green: 0.365, blue: 0.420, alpha: 1.0)  // #565d6b
  private static let docColor = NSColor(srgbRed: 0.404, green: 0.910, blue: 0.976, alpha: 1.0)  // #67e8f9
  private static let unsafeColor = NSColor(srgbRed: 0.941, green: 0.376, blue: 0.396, alpha: 1.0) // #f06065

  static let baseFont = GrotFont.nsMono(13.0, weight: .regular)
  static let semiBoldFont = GrotFont.nsMono(13.0, weight: .semibold)
  static let italicFont: NSFont = {
    let desc = baseFont.fontDescriptor.withSymbolicTraits(.italic)
    return NSFont(descriptor: desc, size: 13.0) ?? baseFont
  }()

  static func highlight(_ source: String) -> NSAttributedString {
    let para = NSMutableParagraphStyle()
    para.lineSpacing = 4.0

    let baseAttrs: [NSAttributedString.Key: Any] = [
      .font: baseFont,
      .foregroundColor: baseColor,
      .paragraphStyle: para,
    ]
    let out = NSMutableAttributedString(string: source, attributes: baseAttrs)
    let ns = source as NSString
    let utf16 = Array(source.utf16)
    let len = utf16.count
    var i = 0

    @inline(__always) func isAsciiAlpha(_ c: UInt16) -> Bool {
      (c >= 65 && c <= 90) || (c >= 97 && c <= 122)
    }
    @inline(__always) func isAsciiDigit(_ c: UInt16) -> Bool {
      c >= 48 && c <= 57
    }
    @inline(__always) func isIdentChar(_ c: UInt16) -> Bool {
      isAsciiAlpha(c) || isAsciiDigit(c) || c == 95 // '_'
    }

    while i < len {
      let c = utf16[i]

      // Line / doc comment
      if c == 47 && i + 1 < len && utf16[i + 1] == 47 { // "//"
        let isDoc = i + 2 < len && (utf16[i + 2] == 47 || utf16[i + 2] == 33) // "///" or "//!"
        let start = i
        while i < len && utf16[i] != 10 { // '\n'
          i += 1
        }
        out.addAttributes(
          [.foregroundColor: isDoc ? docColor : cmtColor, .font: italicFont],
          range: NSRange(location: start, length: i - start)
        )
        continue
      }

      // String or char literal
      if c == 34 || c == 39 { // '"' or '\''
        let quote = c
        let start = i
        i += 1
        while i < len && utf16[i] != quote {
          if utf16[i] == 92 && i + 1 < len { // '\\'
            i += 2
            continue
          }
          if utf16[i] == 10 && quote == 39 {
            break
          }
          i += 1
        }
        if i < len && utf16[i] == quote {
          i += 1
        }
        out.addAttribute(.foregroundColor, value: strColor, range: NSRange(location: start, length: i - start))
        continue
      }

      // Numeric literal
      if isAsciiDigit(c) && (i == 0 || !isIdentChar(utf16[i - 1])) {
        let start = i
        while i < len && isIdentChar(utf16[i]) {
          i += 1
        }
        out.addAttribute(.foregroundColor, value: numColor, range: NSRange(location: start, length: i - start))
        continue
      }

      // Identifier / keyword / type
      if isAsciiAlpha(c) || c == 95 {
        let start = i
        while i < len && isIdentChar(utf16[i]) {
          i += 1
        }
        let range = NSRange(location: start, length: i - start)
        let word = ns.substring(with: range)
        if word == "unsafe" {
          out.addAttributes([.foregroundColor: unsafeColor, .font: semiBoldFont], range: range)
        } else if contractKeywords.contains(word) {
          out.addAttributes([.foregroundColor: ctColor, .font: semiBoldFont], range: range)
        } else if keywords.contains(word) {
          out.addAttribute(.foregroundColor, value: kwColor, range: range)
        } else if primitiveTypes.contains(word) || (c >= 65 && c <= 90) {
          out.addAttribute(.foregroundColor, value: tyColor, range: range)
        }
        continue
      }

      i += 1
    }

    return out
  }
}
