import AppKit
import CoreText
import PDFKit

/// A FreeText annotation that draws multi-line text one paragraph at a time with CoreText.
/// PDFKit's default renderer passes newline characters to CoreText, which emits them as a separate
/// subsetted glyph (`/TT2`, code 33) whose font stream MuPDF cannot load, producing a stray `!`
/// at the end of every line.
nonisolated final class FreeTextAnnotation: PDFAnnotation {
    /// Tells `PDFDocument` to instantiate `FreeTextAnnotation` for loaded FreeText annotations so
    /// edited existing text boxes redraw without the newline-glyph bug too.
    final class DocumentDelegate: NSObject, PDFDocumentDelegate, Sendable {
        func `class`(forAnnotationType annotationType: String) -> AnyClass {
            if annotationType.trimmingCharacters(in: CharacterSet(charactersIn: "/")) == "FreeText" {
                return FreeTextAnnotation.self
            }
            return PDFAnnotation.self
        }
    }

    override func draw(with box: PDFDisplayBox, in context: CGContext) {
        if hasAppearanceStream {
            super.draw(with: box, in: context)
            return
        }
        let rect = bounds
        guard rect.width > 0, rect.height > 0 else { return }

        context.saveGState()
        defer { context.restoreGState() }

        let fill = color.usingColorSpace(.sRGB) ?? color
        if fill.alphaComponent > 0 {
            context.setFillColor(fill.cgColor)
            context.fill(rect)
        }

        let textColor = AnnotationFactory.color(of: self)
        let lineWidth = border?.lineWidth ?? 0
        if lineWidth > 0 {
            context.setStrokeColor(textColor.cgColor)
            context.setLineWidth(lineWidth)
            if let dash = border?.dashPattern as? [CGFloat], !dash.isEmpty {
                context.setLineDash(phase: 0, lengths: dash)
            }
            context.stroke(rect.insetBy(dx: lineWidth / 2, dy: lineWidth / 2))
        }

        guard let raw = contents, !raw.isEmpty else { return }
        let inset = max(2, lineWidth)
        let textRect = rect.insetBy(dx: inset, dy: inset)
        guard textRect.width > 0, textRect.height > 0 else { return }

        let ctFont: CTFont = (font as CTFont?)
            ?? CTFontCreateWithName(AnnotationFactory.textFontName as CFString, AnnotationFactory.textFontSize, nil)
        let paragraphStyle = Self.paragraphStyle(for: alignment)
        let attributes: [NSAttributedString.Key: Any] = [
            NSAttributedString.Key(kCTFontAttributeName as String): ctFont,
            NSAttributedString.Key(kCTForegroundColorAttributeName as String): textColor.cgColor,
            NSAttributedString.Key(kCTParagraphStyleAttributeName as String): paragraphStyle,
        ]

        let emptyLineHeight = Self.lineHeight(for: ctFont, attributes: attributes, width: textRect.width)
        let paragraphs = Self.splitParagraphs(raw)

        context.clip(to: textRect)
        context.textMatrix = .identity

        var cursorY = textRect.maxY
        for paragraph in paragraphs {
            guard cursorY > textRect.minY else { break }
            if paragraph.isEmpty {
                cursorY -= emptyLineHeight
                continue
            }
            let attributed = NSAttributedString(string: paragraph, attributes: attributes)
            let framesetter = CTFramesetterCreateWithAttributedString(attributed)
            let suggested = CTFramesetterSuggestFrameSizeWithConstraints(
                framesetter,
                CFRange(location: 0, length: 0),
                nil,
                CGSize(width: textRect.width, height: .greatestFiniteMagnitude),
                nil
            )
            let drawHeight = max(ceil(suggested.height), emptyLineHeight) + 2
            let frameRect = CGRect(
                x: textRect.minX,
                y: cursorY - drawHeight,
                width: textRect.width,
                height: drawHeight
            )
            let path = CGPath(rect: frameRect, transform: nil)
            let frame = CTFramesetterCreateFrame(framesetter, CFRange(location: 0, length: 0), path, nil)
            CTFrameDraw(frame, context)
            cursorY -= max(suggested.height, emptyLineHeight)
        }
    }

    private static func splitParagraphs(_ text: String) -> [String] {
        text
            .replacingOccurrences(of: "\r\n", with: "\n")
            .replacingOccurrences(of: "\r", with: "\n")
            .replacingOccurrences(of: "\u{2028}", with: "\n")
            .replacingOccurrences(of: "\u{2029}", with: "\n")
            .components(separatedBy: "\n")
    }

    private static func paragraphStyle(for alignment: NSTextAlignment) -> CTParagraphStyle {
        var ctAlignment: CTTextAlignment = switch alignment {
        case .left: .left
        case .right: .right
        case .center: .center
        case .justified: .justified
        case .natural: .natural
        @unknown default: .left
        }
        var lineBreak: CTLineBreakMode = .byWordWrapping
        return withUnsafeBytes(of: &ctAlignment) { alignBuf in
            withUnsafeBytes(of: &lineBreak) { breakBuf in
                var settings = [
                    CTParagraphStyleSetting(
                        spec: .alignment,
                        valueSize: MemoryLayout<CTTextAlignment>.size,
                        value: alignBuf.baseAddress!
                    ),
                    CTParagraphStyleSetting(
                        spec: .lineBreakMode,
                        valueSize: MemoryLayout<CTLineBreakMode>.size,
                        value: breakBuf.baseAddress!
                    ),
                ]
                return CTParagraphStyleCreate(&settings, settings.count)
            }
        }
    }

    private static func lineHeight(
        for font: CTFont,
        attributes: [NSAttributedString.Key: Any],
        width: CGFloat
    ) -> CGFloat {
        let sample = NSAttributedString(string: " ", attributes: attributes)
        let framesetter = CTFramesetterCreateWithAttributedString(sample)
        let suggested = CTFramesetterSuggestFrameSizeWithConstraints(
            framesetter,
            CFRange(location: 0, length: 0),
            nil,
            CGSize(width: max(width, 20), height: .greatestFiniteMagnitude),
            nil
        )
        let fallback = CTFontGetAscent(font) + CTFontGetDescent(font) + CTFontGetLeading(font)
        return max(suggested.height, fallback)
    }
}
