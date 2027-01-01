import AppKit

/// Per-paragraph list metadata stored as an attribute in `NSTextStorage` so list markers aren't editable characters.
nonisolated final class TextBoxListTag: NSObject, Sendable {
    let kind: ListKind
    let id: Int
    let start: Int

    init(kind: ListKind, id: Int, start: Int) {
        self.kind = kind
        self.id = id
        self.start = start
    }

    override func isEqual(_ object: Any?) -> Bool {
        guard let other = object as? TextBoxListTag else { return false }
        return kind == other.kind && id == other.id && start == other.start
    }

    override var hash: Int {
        var h = Hasher()
        h.combine(kind)
        h.combine(id)
        h.combine(start)
        return h.finalize()
    }
}

/// Custom `NSTextView` for in-place rich-text editing over a PDF page: supports bold, italic, underline,
/// bulleted & numbered lists with drawn hanging markers, `⌘B`/`⌘I`/`⌘U`, `⌘Return`, `Esc`, and plain-text paste.
/// Formatting operations live in `TextBoxTextView+Formatting.swift`.
final class TextBoxTextView: NSTextView {
    static let listTagKey = NSAttributedString.Key("WaddleTextBoxListTag")

    var boxStyle = TextBoxStyle()
    var shownColor: NSColor = .black
    var zoomScale: CGFloat = 1

    var onCommit: (() -> Void)?
    var onCancel: (() -> Void)?
    var onFormatChanged: (() -> Void)?
    var onTextOrFormatMutated: (() -> Void)?

    var nextListID = 1
    /// Preserves the trailing empty paragraph's list tag so empty list items still show their marker.
    var emptyDocumentListTag: TextBoxListTag?

    func configure() {
        isRichText = true
        allowsUndo = true
        importsGraphics = false
        usesFontPanel = false
        usesRuler = false
        drawsBackground = false
        isAutomaticQuoteSubstitutionEnabled = false
        isAutomaticDashSubstitutionEnabled = false
        isAutomaticTextReplacementEnabled = false
        isAutomaticSpellingCorrectionEnabled = false
        textContainerInset = .zero
        textContainer?.lineFragmentPadding = 0
        textContainer?.widthTracksTextView = false
        textContainer?.heightTracksTextView = false
        isHorizontallyResizable = false
        isVerticallyResizable = false
    }

    /// Loads `richText` into the text storage and clears the internal undo stack.
    func load(_ richText: RichText, style: TextBoxStyle, shownColor: NSColor, scale: CGFloat) {
        self.boxStyle = style
        self.shownColor = shownColor
        self.zoomScale = scale
        emptyDocumentListTag = nil

        let storage = NSMutableAttributedString()
        let indent = richText.listIndent(style: style) * scale
        for (i, p) in richText.paragraphs.enumerated() {
            if i > 0 {
                storage.append(NSAttributedString(string: "\n", attributes: baseAttributes(
                    bold: false, italic: false, underline: false, listTag: nil, listIndent: indent)))
            }
            for r in p.runs {
                storage.append(NSAttributedString(string: r.text, attributes: baseAttributes(
                    bold: r.bold, italic: r.italic, underline: r.underline, listTag: nil, listIndent: indent)))
            }
        }
        textStorage?.setAttributedString(storage)
        applyParagraphTags(for: richText, style: style, scale: scale)
        refreshTypingAttributes()
        undoManager?.removeAllActions()
        setSelectedRange(NSRange(location: string.utf16.count, length: 0))
    }

    private func applyParagraphTags(for richText: RichText, style: TextBoxStyle, scale: CGFloat) {
        guard let storage = textStorage else { return }
        let indent = richText.listIndent(style: style) * scale
        var currentNumberTag: TextBoxListTag?
        var lastNumber = 0
        var currentBulletTag: TextBoxListTag?
        let ranges = paragraphRanges()
        storage.beginEditing()
        for (i, p) in richText.paragraphs.enumerated() where i < ranges.count {
            let tag: TextBoxListTag?
            switch p.list {
            case .none:
                currentBulletTag = nil
                tag = nil
            case .bulleted:
                if currentBulletTag == nil { currentBulletTag = TextBoxListTag(kind: .bulleted, id: allocListID(), start: 0) }
                tag = currentBulletTag
            case .numbered:
                currentBulletTag = nil
                if let existing = currentNumberTag, p.number == lastNumber + 1 {
                    tag = existing
                } else {
                    let created = TextBoxListTag(kind: .numbered, id: allocListID(), start: max(1, p.number))
                    currentNumberTag = created
                    tag = created
                }
                lastNumber = p.number
            }
            let r = ranges[i]
            if r.length > 0 {
                if let tag {
                    storage.addAttribute(Self.listTagKey, value: tag, range: r)
                } else {
                    storage.removeAttribute(Self.listTagKey, range: r)
                }
                storage.addAttribute(.paragraphStyle, value: makeParagraphStyle(isList: tag != nil, indent: indent), range: r)
            } else if i == ranges.count - 1 {
                emptyDocumentListTag = tag
            }
        }
        storage.endEditing()
    }

    /// Re-applies font family, size, colour and list indents (after style change or zoom) without clearing undo.
    func updateAppearance(style: TextBoxStyle, shownColor: NSColor, scale: CGFloat) {
        self.boxStyle = style
        self.shownColor = shownColor
        self.zoomScale = scale
        insertionPointColor = shownColor

        guard let storage = textStorage else { return }
        let rich = extractRichText()
        let indent = rich.listIndent(style: style) * scale
        let full = NSRange(location: 0, length: storage.length)

        storage.beginEditing()
        storage.enumerateAttributes(in: full) { attrs, range, _ in
            let (bold, italic) = Self.traits(of: attrs[.font] as? NSFont)
            storage.addAttribute(.font, value: style.font.nsFont(size: style.size * scale, bold: bold, italic: italic), range: range)
            storage.addAttribute(.foregroundColor, value: shownColor, range: range)
            storage.addAttribute(.kern, value: 0, range: range)
            let isList = attrs[Self.listTagKey] != nil
            storage.addAttribute(.paragraphStyle, value: makeParagraphStyle(isList: isList, indent: indent), range: range)
        }
        storage.endEditing()
        refreshTypingAttributes()
        needsDisplay = true
    }

    func syncListIndents() {
        guard let storage = textStorage else { return }
        let rich = extractRichText()
        let indent = rich.listIndent(style: boxStyle) * zoomScale
        storage.beginEditing()
        for r in paragraphRanges() where r.length > 0 {
            let isList = storage.attribute(Self.listTagKey, at: r.location, effectiveRange: nil) != nil
            storage.addAttribute(.paragraphStyle, value: makeParagraphStyle(isList: isList, indent: indent), range: r)
        }
        storage.endEditing()
        refreshTypingAttributes()
        needsDisplay = true
    }

    // MARK: Keyboard, Paste & Responder Overrides

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        guard window?.firstResponder === self, event.type == .keyDown else {
            return super.performKeyEquivalent(with: event)
        }
        if handleCommandShortcut(event) { return true }
        return super.performKeyEquivalent(with: event)
    }

    override func keyDown(with event: NSEvent) {
        if handleCommandShortcut(event) { return }
        super.keyDown(with: event)
    }

    private func handleCommandShortcut(_ event: NSEvent) -> Bool {
        let mods = event.modifierFlags.intersection(.deviceIndependentFlagsMask)
        guard mods == [.command] else { return false }
        if event.keyCode == 36 || event.keyCode == 76
            || event.specialKey == .carriageReturn || event.specialKey == .enter {
            onCommit?()
            return true
        }
        switch event.charactersIgnoringModifiers?.lowercased() {
        case "b": toggle(.bold); return true
        case "i": toggle(.italic); return true
        case "u": toggle(.underline); return true
        default: return false
        }
    }

    override func doCommand(by selector: Selector) {
        if selector == #selector(NSResponder.cancelOperation(_:)) {
            onCancel?()
            return
        }
        let sel = selectedRange()
        if selector == #selector(NSResponder.insertNewline(_:)) || selector == #selector(NSResponder.insertLineBreak(_:)) {
            let all = paragraphRanges()
            let idx = currentParagraphIndex(in: all)
            let tag = listTag(forParagraphAt: all[idx], index: idx)
            if sel.length == 0, tag != nil, contentRangeOfParagraph(all[idx]).length == 0 {
                leaveCurrentList()
                return
            }
            if let tag {
                var attrs = typingAttributes
                attrs[Self.listTagKey] = tag
                typingAttributes = attrs
            }
            insertNewlineIgnoringFieldEditor(self)
            if let tag {
                let updated = paragraphRanges()
                let newIdx = currentParagraphIndex(in: updated)
                if updated[newIdx].length == 0 {
                    emptyDocumentListTag = tag
                } else if let storage = textStorage {
                    storage.addAttribute(Self.listTagKey, value: tag, range: updated[newIdx])
                }
            }
            syncListIndents()
            onFormatChanged?()
            return
        }
        if selector == #selector(NSResponder.deleteBackward(_:)) {
            let all = paragraphRanges()
            let idx = currentParagraphIndex(in: all)
            if sel.length == 0, sel.location == all[idx].location,
               listTag(forParagraphAt: all[idx], index: idx) != nil {
                leaveCurrentList()
                return
            }
        }
        super.doCommand(by: selector)
    }

    override func paste(_ sender: Any?) {
        guard let raw = NSPasteboard.general.string(forType: .string) else { return }
        let clean = raw.replacingOccurrences(of: "\r\n", with: "\n")
            .replacingOccurrences(of: "\r", with: "\n")
            .replacingOccurrences(of: "\u{2028}", with: "\n")
            .replacingOccurrences(of: "\u{2029}", with: "\n")
        insertText(clean, replacementRange: selectedRange())
    }

    override func changeColor(_ sender: Any?) {
        // Whole-box colour is owned by ToolbarController / TextBoxEditor, not per-run NSTextView colour.
    }

    override func setSelectedRanges(_ ranges: [NSValue], affinity: NSSelectionAffinity, stillSelecting stillSelectingFlag: Bool) {
        super.setSelectedRanges(ranges, affinity: affinity, stillSelecting: stillSelectingFlag)
        refreshTypingAttributes()
        onFormatChanged?()
    }

    override func didChangeText() {
        super.didChangeText()
        if let storage = textStorage, storage.length > 0, let tag = emptyDocumentListTag {
            let all = paragraphRanges()
            let lastIdx = all.count - 1
            if all[lastIdx].length > 0 {
                if storage.attribute(Self.listTagKey, at: all[lastIdx].location, effectiveRange: nil) == nil {
                    storage.addAttribute(Self.listTagKey, value: tag, range: all[lastIdx])
                }
                emptyDocumentListTag = nil
            }
        }
        syncListIndents()
        onTextOrFormatMutated?()
        onFormatChanged?()
    }

    // MARK: Drawing list markers

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        guard let lm = layoutManager, let tc = textContainer, let storage = textStorage else { return }
        lm.ensureLayout(for: tc)
        let rich = extractRichText()
        guard rich.paragraphs.contains(where: { $0.list != .none }) else { return }

        let indent = rich.listIndent(style: boxStyle) * zoomScale
        let ranges = paragraphRanges()
        let numbers = paragraphNumbers(for: ranges)
        let origin = textContainerOrigin

        for (i, pr) in ranges.enumerated() {
            guard let tag = listTag(forParagraphAt: pr, index: i) else { continue }
            var p = TextParagraph()
            p.list = tag.kind
            p.number = numbers[i]
            let content = contentRangeOfParagraph(pr)
            if content.length > 0 {
                let attrs = storage.attributes(at: content.location, effectiveRange: nil)
                let (bold, italic) = Self.traits(of: attrs[.font] as? NSFont)
                p.runs = [TextRun(text: " ", bold: bold, italic: italic)]
            }
            let marker = p.marker()
            let markerWidth = RichText.width(of: marker, style: boxStyle) * zoomScale
            let markerFont = boxStyle.font.nsFont(size: boxStyle.size * zoomScale, bold: marker.bold, italic: marker.italic)
            let markerAttrs: [NSAttributedString.Key: Any] = [
                .font: markerFont,
                .foregroundColor: shownColor,
                .kern: 0,
            ]
            let lineRect: NSRect
            if pr.location < storage.length {
                let glyphIndex = lm.glyphIndexForCharacter(at: pr.location)
                lineRect = lm.lineFragmentRect(forGlyphAt: glyphIndex, effectiveRange: nil)
            } else if lm.extraLineFragmentRect.height > 0 {
                lineRect = lm.extraLineFragmentRect
            } else {
                let lineH = boxStyle.size * RichText.lineHeightFactor * zoomScale
                lineRect = NSRect(x: 0, y: CGFloat(i) * lineH, width: tc.containerSize.width, height: lineH)
            }
            let drawPoint = NSPoint(x: origin.x + indent - markerWidth, y: origin.y + lineRect.minY)
            (marker.text as NSString).draw(at: drawPoint, withAttributes: markerAttrs)
        }
    }
}
