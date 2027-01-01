import Foundation

/// The text of a text box. Stored in PDF as plain text in `/Contents` (using `\n`) and, when
/// formatted, also as XHTML in `/RC` with the default style in `/DS`. Matches `src/mupdf/RichText.cpp`.
nonisolated struct RichText: Equatable, Sendable {
    static let lineHeightFactor: CGFloat = 1.2
    static let listIndentFactor: CGFloat = 1.5
    static let plainBaselineFactor: CGFloat = 0.8
    static let formattedBaselineFactor: CGFloat = 0.9
    static let underlineAttributeKey = NSAttributedString.Key("WaddleUnderline")

    var paragraphs: [TextParagraph]

    init(paragraphs: [TextParagraph]) {
        self.paragraphs = paragraphs.isEmpty ? [TextParagraph()] : paragraphs
    }

    init(plain: String = "") {
        let normalized = plain.replacingOccurrences(of: "\r\n", with: "\n")
            .replacingOccurrences(of: "\r", with: "\n")
        let lines = normalized.components(separatedBy: "\n")
        paragraphs = lines.map { line in
            var p = TextParagraph()
            p.add(TextRun(text: line))
            return p
        }
    }

    /// Reads an annotation's text. Falls back to `contents` if `/RC` is empty, broken, or differs from `/Contents`.
    static func read(contents: String, xhtml: String?, defaultStyle: String?) -> RichText {
        let fallback = RichText(plain: contents)
        guard let xhtml, !xhtml.isEmpty else { return fallback }
        let parser = RichTextXMLParser(defaultStyle: defaultStyle ?? "")
        guard let parsed = parser.parse(xhtml), !parsed.paragraphs.isEmpty else { return fallback }
        if !contents.isEmpty, withoutSpaces(parsed.plain) != withoutSpaces(contents) {
            return fallback
        }
        return parsed
    }

    var isFormatted: Bool {
        paragraphs.contains { p in
            p.list != .none || p.runs.contains { $0.bold || $0.italic || $0.underline }
        }
    }

    /// True when every paragraph has no non-whitespace text (list markers don't count).
    var isBlank: Bool {
        paragraphs.allSatisfy { $0.text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }
    }

    /// True when `format` holds everywhere (ignoring blank paragraphs when non-blank ones exist).
    func has(_ format: TextFormat) -> Bool {
        let isList = format == .bulletedList || format == .numberedList
        let blank = isBlank
        if blank && !isList { return false }
        for p in paragraphs {
            if isList {
                if !blank && p.text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { continue }
                let wanted: ListKind = format == .bulletedList ? .bulleted : .numbered
                if p.list != wanted { return false }
                continue
            }
            for r in p.runs {
                if r.text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { continue }
                let ok = switch format {
                case .bold: r.bold
                case .italic: r.italic
                case .underline: r.underline
                case .bulletedList, .numberedList: false
                }
                if !ok { return false }
            }
        }
        return true
    }

    /// Plain text for `/Contents`, always separated by `\n`, with list markers included.
    var plain: String {
        paragraphs.map { $0.marker().text + $0.text }.joined(separator: "\n")
    }

    /// XHTML for `/RC`, matching `docs/shared-spec.md` and Linux `RichText::xhtml`.
    func xhtml(style: TextBoxStyle) -> String {
        let indent = Self.points(listIndent(style: style))
        var out = "<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\" style=\"\(style.defaultStyleString)\">"
        for p in paragraphs {
            var all = TextParagraph()
            if p.list != .none {
                let m = p.marker()
                all.add(m)
                let markerW = Self.points(Self.width(of: m, style: style))
                out += "<p style=\"margin-left:\(indent);text-indent:-\(markerW)\">"
            } else {
                out += "<p>"
            }
            for r in p.runs { all.add(r) }
            if all.runs.isEmpty {
                out += "&#160;</p>"
                continue
            }
            for r in all.runs {
                let escaped = Self.escapeXML(r.text)
                var css: [String] = []
                if r.bold { css.append("font-weight:bold") }
                if r.italic { css.append("font-style:italic") }
                if r.underline { css.append("text-decoration:underline") }
                if css.isEmpty {
                    out += escaped
                } else {
                    out += "<span style=\"\(css.joined(separator: ";"))\">\(escaped)</span>"
                }
            }
            out += "</p>"
        }
        return out + "</body>"
    }

    static func points(_ v: CGFloat) -> String {
        String(format: "%.2fpt", Double(v))
    }

    private static func escapeXML(_ text: String) -> String {
        var out = ""
        out.reserveCapacity(text.count)
        for ch in text {
            switch ch {
            case "&": out += "&amp;"
            case "<": out += "&lt;"
            case ">": out += "&gt;"
            case "\"": out += "&quot;"
            case "\u{00A0}": out += "&#160;"
            case "\t": out.append(" ")
            default:
                if let scalar = ch.unicodeScalars.first, scalar.value < 0x20 { continue }
                out.append(ch)
            }
        }
        return out
    }

    private static func withoutSpaces(_ s: String) -> String {
        String(s.unicodeScalars.filter { !CharacterSet.whitespacesAndNewlines.contains($0) })
    }
}

// MARK: - XHTML /RC parser

private nonisolated final class RichTextXMLParser: NSObject, XMLParserDelegate {
    private struct Inherited {
        var run = TextRun(text: "")
        var hanging = false
    }

    private static let markerRegex = try! NSRegularExpression(pattern: "^(?:\\u2022|(\\d{1,9})\\.) ")

    private var paragraphs: [TextParagraph] = []
    private var stack: [Inherited]
    private var open = false
    private var hanging = false
    private var failed = false

    init(defaultStyle: String) {
        var root = Inherited()
        Self.applyCSS(defaultStyle, to: &root)
        stack = [root]
    }

    func parse(_ xhtml: String) -> RichText? {
        let source = xhtml.replacingOccurrences(of: "&nbsp;", with: "&#160;")
        guard let data = source.data(using: .utf8) else { return nil }
        let parser = XMLParser(data: data)
        parser.delegate = self
        guard parser.parse(), !failed else { return nil }
        endBlock()
        return paragraphs.isEmpty ? nil : RichText(paragraphs: paragraphs)
    }

    private func beginBlock(_ inherited: Inherited) {
        paragraphs.append(TextParagraph())
        open = true
        hanging = inherited.hanging
    }

    private func endBlock() {
        guard open, !paragraphs.isEmpty else { return }
        open = false
        var p = paragraphs[paragraphs.count - 1]
        if p.text == "\u{00A0}" { p.runs.removeAll() }
        if hanging { Self.findMarker(&p) }
        paragraphs[paragraphs.count - 1] = p
    }

    private static func isBlock(_ name: String) -> Bool {
        name == "p" || name == "div" || name == "li"
    }

    func parser(_ parser: XMLParser, didStartElement elementName: String, namespaceURI: String?,
                qualifiedName qName: String?, attributes attributeDict: [String: String]) {
        let name = elementName.lowercased()
        var inherited = stack.last ?? Inherited()
        if name == "b" || name == "strong" { inherited.run.bold = true }
        if name == "i" || name == "em" { inherited.run.italic = true }
        if name == "u" { inherited.run.underline = true }
        if let style = attributeDict["style"] { Self.applyCSS(style, to: &inherited) }
        stack.append(inherited)
        if Self.isBlock(name) || name == "br" {
            endBlock()
            beginBlock(inherited)
        }
    }

    func parser(_ parser: XMLParser, didEndElement elementName: String, namespaceURI: String?,
                qualifiedName qName: String?) {
        if Self.isBlock(elementName.lowercased()) { endBlock() }
        if stack.count > 1 { stack.removeLast() }
    }

    func parser(_ parser: XMLParser, foundCharacters string: String) {
        if !open && string.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { return }
        if !open { beginBlock(stack.last ?? Inherited()) }
        var run = (stack.last ?? Inherited()).run
        run.text = string.replacingOccurrences(of: "\n", with: " ")
            .replacingOccurrences(of: "\r", with: " ")
            .replacingOccurrences(of: "\t", with: " ")
        paragraphs[paragraphs.count - 1].add(run)
    }

    func parser(_ parser: XMLParser, parseErrorOccurred parseError: Error) {
        failed = true
    }

    private static func applyCSS(_ css: String, to inherited: inout Inherited) {
        for part in css.split(separator: ";") {
            guard let colon = part.firstIndex(of: ":") else { continue }
            let name = part[..<colon].trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            let value = part[part.index(after: colon)...].trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            if name == "font-weight" || name == "font" {
                inherited.run.bold = value.range(of: #"\b(bold|bolder|[6-9]00)\b"#, options: .regularExpression) != nil
            }
            if name == "font-style" || name == "font" {
                inherited.run.italic = value.range(of: #"\b(italic|oblique)\b"#, options: .regularExpression) != nil
            }
            if name == "text-decoration" {
                inherited.run.underline = value.contains("underline") || value == "word"
            }
            if name == "text-indent" {
                inherited.hanging = value.hasPrefix("-")
            }
        }
    }

    private static func findMarker(_ p: inout TextParagraph) {
        let full = p.text
        let ns = full as NSString
        guard let match = markerRegex.firstMatch(in: full, range: NSRange(location: 0, length: ns.length)),
              let range = Range(match.range, in: full) else { return }
        let matchedLen = full.distance(from: range.lowerBound, to: range.upperBound)
        let numRange = match.range(at: 1)
        if numRange.location != NSNotFound, let num = Int(ns.substring(with: numRange)) {
            p.list = .numbered
            p.number = num
        } else {
            p.list = .bulleted
            p.number = 0
        }
        var left = matchedLen
        while left > 0, !p.runs.isEmpty {
            let take = min(left, p.runs[0].text.count)
            p.runs[0].text.removeFirst(take)
            if p.runs[0].text.isEmpty { p.runs.removeFirst() }
            left -= take
        }
    }
}
