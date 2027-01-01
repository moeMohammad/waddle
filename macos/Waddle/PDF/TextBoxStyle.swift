import AppKit
import CoreText
import Foundation

/// Standard PDF fonts supported across Waddle's platforms (matching MuPDF's `/DA` base-14 names).
nonisolated enum TextBoxFont: String, CaseIterable, Sendable, Equatable {
    case helvetica = "Helv"
    case times = "TiRo"
    case courier = "Cour"

    var displayName: String {
        switch self {
        case .helvetica: "Helvetica"
        case .times: "Times"
        case .courier: "Courier"
        }
    }

    var cssFamily: String { displayName }

    func postScriptName(bold: Bool = false, italic: Bool = false) -> String {
        switch (self, bold, italic) {
        case (.helvetica, false, false): "Helvetica"
        case (.helvetica, true, false): "Helvetica-Bold"
        case (.helvetica, false, true): "Helvetica-Oblique"
        case (.helvetica, true, true): "Helvetica-BoldOblique"
        case (.times, false, false): "Times-Roman"
        case (.times, true, false): "Times-Bold"
        case (.times, false, true): "Times-Italic"
        case (.times, true, true): "Times-BoldItalic"
        case (.courier, false, false): "Courier"
        case (.courier, true, false): "Courier-Bold"
        case (.courier, false, true): "Courier-Oblique"
        case (.courier, true, true): "Courier-BoldOblique"
        }
    }

    init(pdfOrCSSName name: String) {
        let cleaned = name.trimmingCharacters(in: CharacterSet(charactersIn: "/ \"'")).lowercased()
        if cleaned.hasPrefix("tiro") || cleaned.contains("times") {
            self = .times
        } else if cleaned.hasPrefix("cour") {
            self = .courier
        } else {
            self = .helvetica
        }
    }

    func ctFont(size: CGFloat, bold: Bool = false, italic: Bool = false) -> CTFont {
        CTFontCreateWithName(postScriptName(bold: bold, italic: italic) as CFString, max(1, size), nil)
    }

    @MainActor
    func nsFont(size: CGFloat, bold: Bool = false, italic: Bool = false) -> NSFont {
        NSFont(name: postScriptName(bold: bold, italic: italic), size: max(1, size))
            ?? NSFont.systemFont(ofSize: max(1, size))
    }
}

/// Whole-box style of a FreeText annotation: font family, point size and sRGB colour.
nonisolated struct TextBoxStyle: Equatable, Sendable {
    var font: TextBoxFont = .helvetica
    var size: CGFloat = 12
    var red: CGFloat = 0
    var green: CGFloat = 0
    var blue: CGFloat = 0

    init(font: TextBoxFont = .helvetica, size: CGFloat = 12, red: CGFloat = 0, green: CGFloat = 0, blue: CGFloat = 0) {
        self.font = font
        self.size = size
        self.red = min(max(red, 0), 1)
        self.green = min(max(green, 0), 1)
        self.blue = min(max(blue, 0), 1)
    }

    init(font: TextBoxFont = .helvetica, size: CGFloat = 12, color: NSColor) {
        let c = color.usingColorSpace(.sRGB) ?? color
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 1
        if c.colorSpace == .sRGB || c.colorSpace == .deviceRGB || c.colorSpace == .genericRGB {
            c.getRed(&r, green: &g, blue: &b, alpha: &a)
        } else {
            var comps = [CGFloat](repeating: 0, count: max(1, c.numberOfComponents))
            c.getComponents(&comps)
            r = comps[0]
            g = comps.count > 2 ? comps[1] : comps[0]
            b = comps.count > 2 ? comps[2] : comps[0]
        }
        self.init(font: font, size: size, red: r, green: g, blue: b)
    }

    var nsColor: NSColor { NSColor(srgbRed: red, green: green, blue: blue, alpha: 1) }
    var cgColor: CGColor { CGColor(srgbRed: red, green: green, blue: blue, alpha: 1) }

    /// Lowercase `#rrggbb` matching Qt's `QColor::name()` in Linux `/DS` and `/RC`.
    var cssHexColor: String {
        String(format: "#%02x%02x%02x",
               Int((red * 255).rounded()), Int((green * 255).rounded()), Int((blue * 255).rounded()))
    }

    /// `/DS` default style string (and `<body>` style attribute in `/RC`).
    var defaultStyleString: String {
        "font-family:\(font.cssFamily);font-size:\(RichText.points(size));color:\(cssHexColor)"
    }

    /// `/DA` default appearance string. Colour comes first so PDFKit never writes `/DA` as a PDF name.
    var defaultAppearanceString: String {
        String(format: "%.3f %.3f %.3f rg /%@ %g Tf", red, green, blue, font.rawValue, size)
    }

    /// Parses a PDF `/DA` string (e.g. `"/TiRo 14 Tf 1 0 0 rg"` or `"0 g /Helv 12 Tf"`).
    static func parseDefaultAppearance(_ da: String) -> (font: TextBoxFont?, size: CGFloat?, color: (CGFloat, CGFloat, CGFloat)?) {
        let tokens = da.split(whereSeparator: \.isWhitespace).map(String.init)
        var font: TextBoxFont?
        var size: CGFloat?
        var color: (CGFloat, CGFloat, CGFloat)?
        for (i, tok) in tokens.enumerated() {
            if tok == "Tf", i >= 2 {
                if let s = Double(tokens[i - 1]), s > 0 { size = CGFloat(s) }
                if tokens[i - 2].hasPrefix("/") { font = TextBoxFont(pdfOrCSSName: tokens[i - 2]) }
            } else if (tok == "rg" || tok == "RG"), i >= 3,
                      let r = Double(tokens[i - 3]), let g = Double(tokens[i - 2]), let b = Double(tokens[i - 1]) {
                color = (CGFloat(r), CGFloat(g), CGFloat(b))
            } else if (tok == "g" || tok == "G"), i >= 1, let gray = Double(tokens[i - 1]) {
                color = (CGFloat(gray), CGFloat(gray), CGFloat(gray))
            }
        }
        return (font, size, color)
    }

    /// Parses a PDF `/DS` CSS string (e.g. `"font-family:Times;font-size:14.00pt;color:#ff0000"`).
    static func parseDefaultStyle(_ ds: String) -> (font: TextBoxFont?, size: CGFloat?, color: (CGFloat, CGFloat, CGFloat)?) {
        var font: TextBoxFont?
        var size: CGFloat?
        var color: (CGFloat, CGFloat, CGFloat)?
        for part in ds.split(separator: ";") {
            guard let colon = part.firstIndex(of: ":") else { continue }
            let name = part[..<colon].trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            let val = part[part.index(after: colon)...].trimmingCharacters(in: .whitespacesAndNewlines)
            switch name {
            case "font-family":
                font = TextBoxFont(pdfOrCSSName: val.split(separator: ",").first.map(String.init) ?? val)
            case "font-size":
                let num = val.lowercased().replacingOccurrences(of: "pt", with: "")
                    .trimmingCharacters(in: .whitespaces)
                if let s = Double(num), s > 0 { size = CGFloat(s) }
            case "color":
                if let rgb = parseCSSColor(val) { color = rgb }
            case "font":
                for tok in val.split(whereSeparator: \.isWhitespace) {
                    let s = String(tok)
                    if s.lowercased().hasSuffix("pt"), let v = Double(s.dropLast(2)), v > 0 {
                        size = CGFloat(v)
                    } else if s.lowercased().contains("times") || s.lowercased().contains("courier") || s.lowercased().contains("helvetica") {
                        font = TextBoxFont(pdfOrCSSName: s.split(separator: ",").first.map(String.init) ?? s)
                    }
                }
            default:
                break
            }
        }
        return (font, size, color)
    }

    private static func parseCSSColor(_ val: String) -> (CGFloat, CGFloat, CGFloat)? {
        var s = val.trimmingCharacters(in: .whitespaces)
        if s.hasPrefix("#") {
            s.removeFirst()
            guard s.count == 6, let v = UInt32(s, radix: 16) else { return nil }
            return (CGFloat((v >> 16) & 0xFF) / 255, CGFloat((v >> 8) & 0xFF) / 255, CGFloat(v & 0xFF) / 255)
        }
        return nil
    }
}

nonisolated enum TextFormat: CaseIterable, Sendable, Equatable {
    case bold, italic, underline, bulletedList, numberedList
}

nonisolated enum ListKind: Int, Sendable, Equatable {
    case none = 0
    case bulleted = 1
    case numbered = 2
}

nonisolated struct TextRun: Equatable, Sendable {
    var text: String
    var bold: Bool = false
    var italic: Bool = false
    var underline: Bool = false
}

nonisolated struct TextParagraph: Equatable, Sendable {
    var runs: [TextRun] = []
    var list: ListKind = .none
    var number: Int = 0

    /// Joins `run` with the last run if they have the same formatting.
    mutating func add(_ run: TextRun) {
        guard !run.text.isEmpty else { return }
        if var last = runs.last, last.bold == run.bold, last.italic == run.italic, last.underline == run.underline {
            last.text += run.text
            runs[runs.count - 1] = last
        } else {
            runs.append(run)
        }
    }

    var text: String { runs.map(\.text).joined() }

    /// `"• "` or `"1. "`, as bold and italic as the first run of the paragraph, never underlined.
    func marker() -> TextRun {
        var m = runs.first ?? TextRun(text: "")
        m.underline = false
        switch list {
        case .none: m.text = ""
        case .bulleted: m.text = "\u{2022} "
        case .numbered: m.text = "\(number). "
        }
        return m
    }
}
