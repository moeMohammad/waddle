import AppKit
import PDFKit

/// Text box creation, editing, handle dragging, closed-box dragging, and live style/format state.
extension WaddlePDFView {
    struct BoxDragState {
        let startPagePoint: NSPoint
        let originalRect: NSRect
        let pageHandle: (x: Int, y: Int)
    }

    struct ClosedBoxDragState {
        let annotation: PDFAnnotation
        let page: PDFPage
        let startViewPoint: NSPoint
        let startPagePoint: NSPoint
        let originalBounds: NSRect
        var moved: Bool
    }

    // MARK: Querying active text box state for the toolbar

    /// The selected annotation when it is a FreeText (and no editor is currently open).
    var selectedFreeText: (annotation: PDFAnnotation, page: PDFPage)? {
        guard textBoxEditor == nil, let s = selected, AnnotationFactory.subtype(s.annotation) == "FreeText" else {
            return nil
        }
        return s
    }

    var hasOpenOrSelectedTextBox: Bool {
        textBoxEditor != nil || selectedFreeText != nil
    }

    var activeTextBoxStyle: TextBoxStyle? {
        if let ed = textBoxEditor { return ed.style }
        if let s = selectedFreeText { return AnnotationFactory.textBoxStyle(of: s.annotation) }
        return nil
    }

    func hasTextBoxFormat(_ format: TextFormat) -> Bool {
        if let ed = textBoxEditor { return ed.has(format) }
        if let s = selectedFreeText { return AnnotationFactory.richText(of: s.annotation).has(format) }
        return false
    }

    /// Applies a style change live to the open or selected text box without closing it.
    func applyTextBoxStyle(_ change: (inout TextBoxStyle) -> Void) {
        guard commentingAllowed else { return }
        if let ed = textBoxEditor {
            var s = ed.style
            change(&s)
            ed.setStyle(s)
            onSelectionChanged?()
            return
        }
        if let sel = selectedFreeText {
            let responder = window?.firstResponder
            var s = AnnotationFactory.textBoxStyle(of: sel.annotation)
            change(&s)
            openTextBoxEditor(rect: sel.annotation.bounds, page: sel.page, existing: sel.annotation, caretAt: nil)
            textBoxEditor?.setStyle(s)
            if let responder, keepsTextBoxOpen?(responder) == true {
                window?.makeFirstResponder(responder)
            }
            onSelectionChanged?()
        }
    }

    /// Toggles bold, italic, underline, bulleted list or numbered list on the open or selected text box.
    func toggleTextBoxFormat(_ format: TextFormat) {
        guard commentingAllowed else { return }
        let wasClosed = textBoxEditor == nil
        if wasClosed, let sel = selectedFreeText {
            openTextBoxEditor(rect: sel.annotation.bounds, page: sel.page, existing: sel.annotation, caretAt: nil)
        }
        textBoxEditor?.toggle(format, everywhere: wasClosed)
        onSelectionChanged?()
    }

    // MARK: Frame hit-testing, handle resizing and moving open/selected boxes

    var currentTextBoxViewRect: NSRect? {
        guard commentingAllowed else { return nil }
        if let ed = textBoxEditor { return convert(ed.rect, from: ed.page) }
        if drag == nil, let sel = selectedFreeText { return convert(sel.annotation.bounds, from: sel.page) }
        return nil
    }

    func boxPart(at viewPoint: NSPoint) -> TextBoxFrame.Part? {
        guard commentingAllowed, let rect = currentTextBoxViewRect else { return nil }
        return TextBoxFrame.hitTest(viewPoint, viewRect: rect, viewBounds: bounds,
                                    isFlipped: isFlipped, includeFrameBorder: textBoxEditor != nil)
    }

    func beginBoxDrag(at viewPoint: NSPoint) -> Bool {
        guard let part = boxPart(at: viewPoint) else { return false }
        if textBoxEditor == nil, let sel = selectedFreeText {
            openTextBoxEditor(rect: sel.annotation.bounds, page: sel.page, existing: sel.annotation, caretAt: nil)
        }
        guard let ed = textBoxEditor else { return false }
        let pageHandle = TextBoxFrame.pageDirection(for: part, on: ed.page, in: self)
        boxDrag = BoxDragState(
            startPagePoint: convert(viewPoint, to: ed.page),
            originalRect: ed.rect,
            pageHandle: pageHandle
        )
        return true
    }

    func updateBoxDrag(to viewPoint: NSPoint) {
        guard let ed = textBoxEditor, let drag = boxDrag else { return }
        let now = convert(viewPoint, to: ed.page)
        let delta = NSPoint(x: now.x - drag.startPagePoint.x, y: now.y - drag.startPagePoint.y)
        ed.updateAfterDrag(originalRect: drag.originalRect, delta: delta, pageHandle: drag.pageHandle)
    }

    func endBoxDrag() {
        guard boxDrag != nil else { return }
        boxDrag = nil
        textBoxEditor?.focus()
    }

    // MARK: Text box tool: click/drag on empty spot, click to edit, drag to move closed box

    func beginTextBox(at p: NSPoint) {
        if let hit = editableAnnotation(at: p), AnnotationFactory.subtype(hit.annotation) == "FreeText" {
            closedBoxDrag = ClosedBoxDragState(
                annotation: hit.annotation,
                page: hit.page,
                startViewPoint: p,
                startPagePoint: convert(p, to: hit.page),
                originalBounds: hit.annotation.bounds,
                moved: false
            )
            return
        }
        guard let page = page(for: p, nearest: true) else { return }
        band = (page, p)
        overlay.rubberBand = NSRect(origin: p, size: .zero)
    }

    func continueTextBoxTool(to p: NSPoint) {
        if var c = closedBoxDrag {
            let dist = hypot(p.x - c.startViewPoint.x, p.y - c.startViewPoint.y)
            if !c.moved && dist < 3 { return }
            c.moved = true
            closedBoxDrag = c
            let now = convert(p, to: c.page)
            let moved = c.originalBounds.offsetBy(dx: now.x - c.startPagePoint.x, dy: now.y - c.startPagePoint.y)
            c.annotation.bounds = TextBoxFrame.clampedToPage(moved, pageBounds: c.page.bounds(for: displayBox))
            annotationsChanged(on: c.page)
            refreshOverlay()
            return
        }
        continueBand(to: p)
    }

    func endTextBoxTool(at p: NSPoint) {
        if let c = closedBoxDrag {
            closedBoxDrag = nil
            if c.moved {
                editor.setBounds(c.annotation, c.annotation.bounds, from: c.originalBounds, on: c.page)
                refreshOverlay()
            } else {
                editTextBox(c.annotation, on: c.page, caretAt: p)
            }
            return
        }
        endBand()
    }

    func registerInterruptedClosedBoxDrag() {
        guard let c = closedBoxDrag else { return }
        closedBoxDrag = nil
        guard c.moved else { return }
        editor.setBounds(c.annotation, c.annotation.bounds, from: c.originalBounds, on: c.page)
        refreshOverlay()
    }

    func continueBand(to p: NSPoint) {
        guard let b = band else { return }
        overlay.rubberBand = NSRect(x: min(b.start.x, p.x), y: min(b.start.y, p.y),
                                    width: abs(p.x - b.start.x), height: abs(p.y - b.start.y))
    }

    func endBand() {
        guard let b = band else { return }
        band = nil
        let viewRect = overlay.rubberBand ?? .zero
        overlay.rubberBand = nil
        let style = Preferences.textStyle
        let pageBounds = b.page.bounds(for: displayBox)
        let lineHeight = style.size * RichText.lineHeightFactor
        var rect: NSRect
        if viewRect.width < 6 || viewRect.height < 6 {
            let pp = convert(b.start, to: b.page)
            let defaultWidth = min(max(style.size * 16, 120), pageBounds.width)
            rect = NSRect(x: pp.x, y: pp.y - lineHeight / 2, width: defaultWidth, height: lineHeight)
        } else {
            rect = convert(viewRect, to: b.page)
            if rect.height < lineHeight {
                rect.origin.y = rect.maxY - lineHeight
                rect.size.height = lineHeight
            }
        }
        rect = TextBoxFrame.clampedToPage(rect, pageBounds: pageBounds)
        guard !rect.isEmpty else { return }
        openTextBoxEditor(rect: rect, page: b.page, existing: nil, caretAt: nil)
    }

    func editTextBox(_ a: PDFAnnotation, on page: PDFPage, caretAt viewPoint: NSPoint? = nil) {
        openTextBoxEditor(rect: a.bounds, page: page, existing: a, caretAt: viewPoint)
    }

    func openTextBoxEditor(rect: NSRect, page: PDFPage, existing: PDFAnnotation?,
                           caretAt viewPoint: NSPoint?) {
        textBoxEditor?.commit()
        if existing != nil {
            // The editor's frame replaces the selection outline cleanly without double-notifying the toolbar.
            selectedWithoutNotify()
        }
        let snapshot = existing.map(AnnotationFactory.snapshot(of:))
        let style = snapshot?.style ?? Preferences.textStyle
        let rich = snapshot?.richText ?? RichText()
        let ed = TextBoxEditor(pdfView: self, page: page, rect: rect, existing: existing,
                               richText: rich, style: style, originalSnapshot: snapshot)
        ed.onGeometryChanged = { [weak self] in self?.refreshOverlay() }
        ed.onFormatChanged = { [weak self] in self?.onSelectionChanged?() }
        ed.onFinish = { [weak self] resultRich, finalStyle, finalRect in
            guard let self else { return }
            self.textBoxEditor = nil
            self.boxDrag = nil
            defer {
                self.refreshOverlay()
                self.onSelectionChanged?()
            }
            guard let resultRich else { return } // cancelled (Esc)
            if let a = existing, let old = snapshot {
                if resultRich.isBlank && !old.richText.isBlank {
                    self.selected = nil
                    self.editor.remove(a, from: page, name: "Delete")
                } else {
                    let sameText = resultRich == old.richText
                    let sameStyle = finalStyle == old.style
                    let sameBounds = abs(finalRect.minX - old.bounds.minX) < 0.01
                        && abs(finalRect.minY - old.bounds.minY) < 0.01
                        && abs(finalRect.width - old.bounds.width) < 0.01
                        && abs(finalRect.height - old.bounds.height) < 0.01
                    guard !sameText || !sameStyle || !sameBounds else { return }
                    let newSnap = FreeTextSnapshot(
                        bounds: finalRect,
                        richText: sameText ? old.richText : resultRich,
                        style: finalStyle,
                        rawRC: (sameText && sameStyle) ? old.rawRC : nil,
                        rawDS: (sameText && sameStyle) ? old.rawDS : nil,
                        rawDA: (sameText && sameStyle) ? old.rawDA : nil,
                        preserveOriginalRich: sameText && sameStyle && old.preserveOriginalRich
                    )
                    self.editor.updateFreeText(a, to: newSnap, from: old, on: page, name: "Edit Text")
                }
            } else if !resultRich.isBlank {
                let a = AnnotationFactory.freeText(resultRich, in: finalRect, style: finalStyle)
                self.editor.add(a, to: page, name: "Text Box")
            }
        }
        textBoxEditor = ed
        ed.begin(caretAt: viewPoint, selectAll: false)
        refreshOverlay()
        onSelectionChanged?()
    }
}
