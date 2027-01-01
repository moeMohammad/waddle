import CoreGraphics
import CoreText
import Foundation

/// Thread-safe CoreText metrics and per-paragraph drawing for `RichText`.
nonisolated extension RichText {
    static func width(of run: TextRun, style: TextBoxStyle) -> CGFloat {
        guard !run.text.isEmpty else { return 0 }
        let attrs: [NSAttributedString.Key: Any] = [
            .font: style.font.ctFont(size: style.size, bold: run.bold, italic: run.italic),
            NSAttributedString.Key(kCTKernAttributeName as String): 0,
        ]
        let line = CTLineCreateWithAttributedString(NSAttributedString(string: run.text, attributes: attrs))
        return CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil))
    }

    /// Hanging indent for all list items in the box, in points.
    func listIndent(style: TextBoxStyle) -> CGFloat {
        var indent = Self.listIndentFactor * style.size
        for p in paragraphs where p.list != .none {
            indent = max(indent, Self.width(of: p.marker(), style: style))
        }
        return indent
    }

    /// Minimum width (longest word, including list indent) and wrapped height at `width`, in points.
    func size(style: TextBoxStyle, width: CGFloat) -> CGSize {
        let indent = listIndent(style: style)
        let lineHeight = style.size * Self.lineHeightFactor
        var longestWord: CGFloat = 0
        var totalLines = 0

        for p in paragraphs {
            let pIndent: CGFloat = p.list != .none ? indent : 0
            var currentWordWidth: CGFloat = 0
            for r in p.runs {
                var chunk = ""
                for ch in r.text {
                    if ch == " " {
                        if !chunk.isEmpty {
                            currentWordWidth += Self.width(of: TextRun(text: chunk, bold: r.bold, italic: r.italic), style: style)
                            longestWord = max(longestWord, currentWordWidth + pIndent)
                            chunk = ""
                        }
                        currentWordWidth = 0
                    } else {
                        chunk.append(ch)
                    }
                }
                if !chunk.isEmpty {
                    currentWordWidth += Self.width(of: TextRun(text: chunk, bold: r.bold, italic: r.italic), style: style)
                    longestWord = max(longestWord, currentWordWidth + pIndent)
                }
            }
            if p.list != .none {
                longestWord = max(longestWord, pIndent)
            }

            let attr = attributedParagraph(p, style: style, color: style.cgColor)
            let length = attr.length
            if length == 0 {
                totalLines += 1
                continue
            }
            let wrapWidth = Double(max(1, width - pIndent))
            let typesetter = CTTypesetterCreateWithAttributedString(attr)
            var index = 0
            while index < length {
                let step = max(1, CTTypesetterSuggestLineBreak(typesetter, index, wrapWidth))
                totalLines += 1
                index += step
            }
        }
        return CGSize(width: longestWord, height: CGFloat(max(1, totalLines)) * lineHeight)
    }

    /// Draws the rich text per-paragraph via CoreText without passing `\n`/`\r` to CoreText,
    /// avoiding PDFKit/MuPDF's stray `!` newline glyph while preserving bold, italic, underline and lists.
    func draw(in rect: CGRect, style: TextBoxStyle, context: CGContext) {
        context.saveGState()
        context.clip(to: rect)
        context.textMatrix = .identity

        let color = style.cgColor
        let lineHeight = style.size * Self.lineHeightFactor
        let baselineShift = (isFormatted ? Self.formattedBaselineFactor : Self.plainBaselineFactor) * style.size
        let indent = listIndent(style: style)
        var y = rect.maxY - baselineShift

        for p in paragraphs {
            let pIndent: CGFloat = p.list != .none ? indent : 0
            if p.list != .none {
                let m = p.marker()
                let mWidth = Self.width(of: m, style: style)
                let mAttr = NSAttributedString(string: m.text, attributes: [
                    .font: style.font.ctFont(size: style.size, bold: m.bold, italic: m.italic),
                    NSAttributedString.Key(kCTForegroundColorAttributeName as String): color,
                    NSAttributedString.Key(kCTKernAttributeName as String): 0,
                ])
                let mLine = CTLineCreateWithAttributedString(mAttr)
                context.textPosition = CGPoint(x: rect.minX + pIndent - mWidth, y: y)
                CTLineDraw(mLine, context)
            }

            let attr = attributedParagraph(p, style: style, color: color)
            let length = attr.length
            if length == 0 {
                y -= lineHeight
                continue
            }
            let wrapWidth = Double(max(1, rect.width - pIndent))
            let typesetter = CTTypesetterCreateWithAttributedString(attr)
            var index = 0
            while index < length {
                let count = max(1, CTTypesetterSuggestLineBreak(typesetter, index, wrapWidth))
                let line = CTTypesetterCreateLine(typesetter, CFRange(location: index, length: count))
                let origin = CGPoint(x: rect.minX + pIndent, y: y)
                context.textPosition = origin
                CTLineDraw(line, context)
                drawUnderlines(for: line, at: origin, style: style, color: color, in: context)
                y -= lineHeight
                index += count
            }
        }
        context.restoreGState()
    }

    private func attributedParagraph(_ p: TextParagraph, style: TextBoxStyle, color: CGColor) -> NSAttributedString {
        let out = NSMutableAttributedString()
        for r in p.runs {
            let clean = r.text.replacingOccurrences(of: "\r", with: "").replacingOccurrences(of: "\n", with: "")
            guard !clean.isEmpty else { continue }
            var attrs: [NSAttributedString.Key: Any] = [
                .font: style.font.ctFont(size: style.size, bold: r.bold, italic: r.italic),
                NSAttributedString.Key(kCTForegroundColorAttributeName as String): color,
                NSAttributedString.Key(kCTKernAttributeName as String): 0,
            ]
            if r.underline { attrs[Self.underlineAttributeKey] = true }
            out.append(NSAttributedString(string: clean, attributes: attrs))
        }
        return out
    }

    private func drawUnderlines(for line: CTLine, at origin: CGPoint, style: TextBoxStyle,
                                color: CGColor, in context: CGContext) {
        guard let runs = CTLineGetGlyphRuns(line) as? [CTRun] else { return }
        let thickness = max(0.5, style.size * 0.06)
        let underlineY = origin.y - style.size * 0.12
        context.saveGState()
        context.setStrokeColor(color)
        context.setLineWidth(thickness)
        for run in runs {
            let attrs = CTRunGetAttributes(run) as NSDictionary
            guard attrs[Self.underlineAttributeKey] as? Bool == true else { continue }
            let range = CTRunGetStringRange(run)
            let startX = origin.x + CTLineGetOffsetForStringIndex(line, range.location, nil)
            let runWidth = CGFloat(CTRunGetTypographicBounds(run, CFRange(location: 0, length: 0), nil, nil, nil))
            guard runWidth > 0 else { continue }
            context.move(to: CGPoint(x: startX, y: underlineY))
            context.addLine(to: CGPoint(x: startX + runWidth, y: underlineY))
            context.strokePath()
        }
        context.restoreGState()
    }
}
