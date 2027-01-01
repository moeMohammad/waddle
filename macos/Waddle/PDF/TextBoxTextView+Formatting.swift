import AppKit

/// Rich-text extraction, inline/list format queries and toggles, and paragraph helpers for `TextBoxTextView`.
extension TextBoxTextView {
    func extractRichText() -> RichText {
        extractRichText(in: NSRange(location: 0, length: textStorage?.length ?? 0))
    }

    func extractRichText(in slice: NSRange) -> RichText {
        guard let storage = textStorage else { return RichText() }
        let allRanges = paragraphRanges()
        let numbers = paragraphNumbers(for: allRanges)
        var out: [TextParagraph] = []

        for (idx, pRange) in allRanges.enumerated() {
            let contentRange = contentRangeOfParagraph(pRange)
            let isWholeDoc = slice.location == 0 && slice.length == storage.length
            if !isWholeDoc {
                let pEnd = NSMaxRange(pRange)
                if pEnd < slice.location || (pEnd == slice.location && slice.length > 0) { continue }
                if pRange.location > NSMaxRange(slice) || (pRange.location == NSMaxRange(slice) && !out.isEmpty) { break }
            }
            var p = TextParagraph()
            if let tag = listTag(forParagraphAt: pRange, index: idx) {
                p.list = tag.kind
                p.number = numbers[idx]
            }
            let start = max(slice.location, contentRange.location)
            let end = min(NSMaxRange(slice), NSMaxRange(contentRange))
            if start < end {
                storage.enumerateAttributes(in: NSRange(location: start, length: end - start)) { attrs, r, _ in
                    let sub = (storage.string as NSString).substring(with: r)
                    let (bold, italic) = Self.traits(of: attrs[.font] as? NSFont)
                    let underline = (attrs[.underlineStyle] as? Int ?? 0) != 0
                    p.add(TextRun(text: sub, bold: bold, italic: italic, underline: underline))
                }
            }
            out.append(p)
        }
        return RichText(paragraphs: out)
    }

    // MARK: Format queries & toggles

    func has(_ format: TextFormat) -> Bool {
        let sel = selectedRange()
        if sel.length > 0 {
            let selected = extractRichText(in: sel)
            if !selected.isBlank { return selected.has(format) }
        }
        switch format {
        case .bold: return Self.traits(of: typingAttributes[.font] as? NSFont).bold
        case .italic: return Self.traits(of: typingAttributes[.font] as? NSFont).italic
        case .underline: return (typingAttributes[.underlineStyle] as? Int ?? 0) != 0
        case .bulletedList: return currentParagraphListTag()?.kind == .bulleted
        case .numberedList: return currentParagraphListTag()?.kind == .numbered
        }
    }

    func toggle(_ format: TextFormat, everywhere: Bool = false) {
        let storageLen = textStorage?.length ?? 0
        let range = everywhere ? NSRange(location: 0, length: storageLen) : selectedRange()
        if format == .bulletedList { toggleList(.bulleted, in: range); return }
        if format == .numberedList { toggleList(.numbered, in: range); return }

        let turnOn = !(everywhere ? extractRichText().has(format) : has(format))
        var target = range
        if target.length == 0 && !everywhere, let word = wordStrictlyContaining(caret: target.location) {
            target = word
        }
        if target.length > 0 {
            applyInlineFormat(format, on: turnOn, to: target)
        } else {
            applyInlineToTypingAttributes(format, on: turnOn)
            onFormatChanged?()
        }
    }

    private func applyInlineFormat(_ format: TextFormat, on turnOn: Bool, to range: NSRange) {
        guard let storage = textStorage, range.length > 0 else { return }
        let oldCopy = storage.attributedSubstring(from: range)
        let savedSelection = selectedRange()

        storage.beginEditing()
        storage.enumerateAttributes(in: range) { attrs, sub, _ in
            switch format {
            case .bold:
                let (_, italic) = Self.traits(of: attrs[.font] as? NSFont)
                storage.addAttribute(.font, value: boxStyle.font.nsFont(size: boxStyle.size * zoomScale, bold: turnOn, italic: italic), range: sub)
            case .italic:
                let (bold, _) = Self.traits(of: attrs[.font] as? NSFont)
                storage.addAttribute(.font, value: boxStyle.font.nsFont(size: boxStyle.size * zoomScale, bold: bold, italic: turnOn), range: sub)
            case .underline:
                if turnOn { storage.addAttribute(.underlineStyle, value: NSUnderlineStyle.single.rawValue, range: sub) }
                else { storage.removeAttribute(.underlineStyle, range: sub) }
            case .bulletedList, .numberedList:
                break
            }
        }
        storage.endEditing()

        undoManager?.registerUndo(withTarget: self) { tv in
            tv.restoreAttributedSubstring(oldCopy, in: range, selection: savedSelection)
        }
        setSelectedRange(savedSelection)
        if savedSelection.length == 0, storage.length > 0 {
            let sample = min(max(0, savedSelection.location - 1), storage.length - 1)
            typingAttributes = storage.attributes(at: sample, effectiveRange: nil)
        }
        refreshTypingAttributes()
        needsDisplay = true
        onTextOrFormatMutated?()
        onFormatChanged?()
    }

    private func restoreAttributedSubstring(_ saved: NSAttributedString, in range: NSRange, selection: NSRange) {
        guard let storage = textStorage, NSMaxRange(range) <= storage.length else { return }
        let current = storage.attributedSubstring(from: range)
        storage.beginEditing()
        storage.replaceCharacters(in: range, with: saved)
        storage.endEditing()
        undoManager?.registerUndo(withTarget: self) { tv in
            tv.restoreAttributedSubstring(current, in: range, selection: selection)
        }
        setSelectedRange(selection)
        syncListIndents()
        onTextOrFormatMutated?()
        onFormatChanged?()
    }

    private func applyInlineToTypingAttributes(_ format: TextFormat, on turnOn: Bool) {
        var attrs = typingAttributes
        let (bold, italic) = Self.traits(of: attrs[.font] as? NSFont)
        switch format {
        case .bold:
            attrs[.font] = boxStyle.font.nsFont(size: boxStyle.size * zoomScale, bold: turnOn, italic: italic)
        case .italic:
            attrs[.font] = boxStyle.font.nsFont(size: boxStyle.size * zoomScale, bold: bold, italic: turnOn)
        case .underline:
            if turnOn { attrs[.underlineStyle] = NSUnderlineStyle.single.rawValue }
            else { attrs.removeValue(forKey: .underlineStyle) }
        case .bulletedList, .numberedList:
            break
        }
        typingAttributes = attrs
    }

    private func toggleList(_ kind: ListKind, in range: NSRange) {
        guard let storage = textStorage else { return }
        let all = paragraphRanges()
        var touched: [Int] = []
        for (i, pr) in all.enumerated() {
            if range.length == 0 {
                let end = NSMaxRange(pr)
                let contentEnd = NSMaxRange(contentRangeOfParagraph(pr))
                if (range.location >= pr.location && range.location <= contentEnd)
                    || (i == all.count - 1 && range.location == end) {
                    touched = [i]
                    break
                }
            } else if pr.location < NSMaxRange(range) && NSMaxRange(pr) > range.location {
                touched.append(i)
            }
        }
        if touched.isEmpty { touched = [max(0, all.count - 1)] }

        let ns = storage.string as NSString
        let isBlankAt: (Int) -> Bool = { idx in
            ns.substring(with: self.contentRangeOfParagraph(all[idx]))
                .trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        }
        if !touched.allSatisfy(isBlankAt) { touched.removeAll(where: isBlankAt) }

        let allHaveKind = touched.allSatisfy { listTag(forParagraphAt: all[$0], index: $0)?.kind == kind }
        let newTag: TextBoxListTag?
        if allHaveKind {
            newTag = nil
        } else {
            var adjacent: TextBoxListTag?
            if let first = touched.first, first > 0,
               let prev = listTag(forParagraphAt: all[first - 1], index: first - 1), prev.kind == kind {
                adjacent = prev
            } else if let last = touched.last, last + 1 < all.count,
                      let next = listTag(forParagraphAt: all[last + 1], index: last + 1), next.kind == kind {
                adjacent = next
            }
            newTag = adjacent ?? TextBoxListTag(kind: kind, id: allocListID(), start: kind == .numbered ? 1 : 0)
        }

        let snapshot = captureListTags(for: all)
        let savedSel = selectedRange()
        applyListTag(newTag, toParagraphIndices: touched, allRanges: all)
        undoManager?.registerUndo(withTarget: self) { tv in tv.restoreListTags(snapshot, selection: savedSel) }
        syncListIndents()
        onTextOrFormatMutated?()
        onFormatChanged?()
    }

    func leaveCurrentList() {
        let all = paragraphRanges()
        let idx = currentParagraphIndex(in: all)
        let snapshot = captureListTags(for: all)
        let savedSel = selectedRange()
        applyListTag(nil, toParagraphIndices: [idx], allRanges: all)
        undoManager?.registerUndo(withTarget: self) { tv in tv.restoreListTags(snapshot, selection: savedSel) }
        syncListIndents()
        onTextOrFormatMutated?()
        onFormatChanged?()
    }

    private func captureListTags(for ranges: [NSRange]) -> ([TextBoxListTag?], TextBoxListTag?) {
        (ranges.enumerated().map { listTag(forParagraphAt: $0.element, index: $0.offset) }, emptyDocumentListTag)
    }

    private func restoreListTags(_ saved: ([TextBoxListTag?], TextBoxListTag?), selection: NSRange) {
        let all = paragraphRanges()
        let current = captureListTags(for: all)
        emptyDocumentListTag = saved.1
        if let storage = textStorage {
            storage.beginEditing()
            for (i, pr) in all.enumerated() where i < saved.0.count && pr.length > 0 {
                if let tag = saved.0[i] { storage.addAttribute(Self.listTagKey, value: tag, range: pr) }
                else { storage.removeAttribute(Self.listTagKey, range: pr) }
            }
            storage.endEditing()
        }
        undoManager?.registerUndo(withTarget: self) { tv in tv.restoreListTags(current, selection: selection) }
        setSelectedRange(selection)
        syncListIndents()
        onTextOrFormatMutated?()
        onFormatChanged?()
    }

    private func applyListTag(_ tag: TextBoxListTag?, toParagraphIndices indices: [Int], allRanges: [NSRange]) {
        guard let storage = textStorage else { return }
        storage.beginEditing()
        for idx in indices where idx < allRanges.count {
            let pr = allRanges[idx]
            if pr.length == 0 {
                emptyDocumentListTag = tag
            } else if let tag {
                storage.addAttribute(Self.listTagKey, value: tag, range: pr)
            } else {
                storage.removeAttribute(Self.listTagKey, range: pr)
            }
        }
        storage.endEditing()
    }

    // MARK: Paragraph & attribute helpers

    func allocListID() -> Int {
        defer { nextListID += 1 }
        return nextListID
    }

    func paragraphRanges() -> [NSRange] {
        let ns = (textStorage?.string ?? "") as NSString
        if ns.length == 0 { return [NSRange(location: 0, length: 0)] }
        var ranges: [NSRange] = []
        var loc = 0
        while loc < ns.length {
            let pr = ns.paragraphRange(for: NSRange(location: loc, length: 0))
            ranges.append(pr)
            loc = NSMaxRange(pr)
        }
        if ns.character(at: ns.length - 1) == 0x0A {
            ranges.append(NSRange(location: ns.length, length: 0))
        }
        return ranges
    }

    func contentRangeOfParagraph(_ pr: NSRange) -> NSRange {
        guard pr.length > 0, let ns = textStorage?.string as NSString? else { return pr }
        let last = ns.character(at: NSMaxRange(pr) - 1)
        return (last == 0x0A || last == 0x0D) ? NSRange(location: pr.location, length: pr.length - 1) : pr
    }

    func listTag(forParagraphAt pr: NSRange, index: Int) -> TextBoxListTag? {
        guard let storage = textStorage else { return nil }
        if pr.length > 0 {
            return storage.attribute(Self.listTagKey, at: pr.location, effectiveRange: nil) as? TextBoxListTag
        }
        return index == paragraphRanges().count - 1 ? emptyDocumentListTag : nil
    }

    func paragraphNumbers(for ranges: [NSRange]) -> [Int] {
        var countsByID: [Int: Int] = [:]
        var out: [Int] = []
        for (i, pr) in ranges.enumerated() {
            if let tag = listTag(forParagraphAt: pr, index: i), tag.kind == .numbered {
                let offset = countsByID[tag.id, default: 0]
                countsByID[tag.id] = offset + 1
                out.append(tag.start + offset)
            } else {
                out.append(0)
            }
        }
        return out
    }

    func currentParagraphIndex(in ranges: [NSRange]) -> Int {
        let loc = selectedRange().location
        for (i, pr) in ranges.enumerated() {
            if loc >= pr.location && loc <= NSMaxRange(contentRangeOfParagraph(pr)) { return i }
        }
        return max(0, ranges.count - 1)
    }

    func currentParagraphListTag() -> TextBoxListTag? {
        let all = paragraphRanges()
        let idx = currentParagraphIndex(in: all)
        return listTag(forParagraphAt: all[idx], index: idx)
    }

    func wordStrictlyContaining(caret: Int) -> NSRange? {
        let ns = (textStorage?.string ?? "") as NSString
        guard caret > 0 && caret < ns.length else { return nil }
        let isWord: (unichar) -> Bool = { ch in
            guard let scalar = UnicodeScalar(ch) else { return false }
            return CharacterSet.alphanumerics.contains(scalar) || scalar == "_"
        }
        guard isWord(ns.character(at: caret - 1)) && isWord(ns.character(at: caret)) else { return nil }
        var start = caret - 1
        while start > 0 && isWord(ns.character(at: start - 1)) { start -= 1 }
        var end = caret + 1
        while end < ns.length && isWord(ns.character(at: end)) { end += 1 }
        return NSRange(location: start, length: end - start)
    }

    func baseAttributes(bold: Bool, italic: Bool, underline: Bool,
                        listTag: TextBoxListTag?, listIndent: CGFloat) -> [NSAttributedString.Key: Any] {
        var attrs: [NSAttributedString.Key: Any] = [
            .font: boxStyle.font.nsFont(size: boxStyle.size * zoomScale, bold: bold, italic: italic),
            .foregroundColor: shownColor,
            .kern: 0,
            .paragraphStyle: makeParagraphStyle(isList: listTag != nil, indent: listIndent),
        ]
        if underline { attrs[.underlineStyle] = NSUnderlineStyle.single.rawValue }
        if let listTag { attrs[Self.listTagKey] = listTag }
        return attrs
    }

    func makeParagraphStyle(isList: Bool, indent: CGFloat) -> NSParagraphStyle {
        let p = NSMutableParagraphStyle()
        let lineH = boxStyle.size * RichText.lineHeightFactor * zoomScale
        p.minimumLineHeight = lineH
        p.maximumLineHeight = lineH
        p.headIndent = isList ? indent : 0
        p.firstLineHeadIndent = isList ? indent : 0
        return p
    }

    func refreshTypingAttributes() {
        let all = paragraphRanges()
        let idx = currentParagraphIndex(in: all)
        let tag = listTag(forParagraphAt: all[idx], index: idx)
        let indent = extractRichText().listIndent(style: boxStyle) * zoomScale
        var attrs = typingAttributes
        let (bold, italic) = Self.traits(of: attrs[.font] as? NSFont)
        attrs[.font] = boxStyle.font.nsFont(size: boxStyle.size * zoomScale, bold: bold, italic: italic)
        attrs[.foregroundColor] = shownColor
        attrs[.kern] = 0
        attrs[.paragraphStyle] = makeParagraphStyle(isList: tag != nil, indent: indent)
        if let tag { attrs[Self.listTagKey] = tag } else { attrs.removeValue(forKey: Self.listTagKey) }
        typingAttributes = attrs
    }

    static func traits(of font: NSFont?) -> (bold: Bool, italic: Bool) {
        guard let font else { return (false, false) }
        let t = font.fontDescriptor.symbolicTraits
        let name = font.fontName.lowercased()
        return (t.contains(.bold) || name.contains("bold"),
                t.contains(.italic) || name.contains("italic") || name.contains("oblique"))
    }
}
