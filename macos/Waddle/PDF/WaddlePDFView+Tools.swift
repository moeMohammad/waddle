import AppKit
import PDFKit

/// Tool handlers: markup, notes, text boxes, pen, eraser, and moving annotations.
extension WaddlePDFView {
    // MARK: Hit testing

    /// The topmost editable annotation under view point `p`.
    func editableAnnotation(at p: NSPoint) -> (annotation: PDFAnnotation, page: PDFPage)? {
        guard let page = page(for: p, nearest: false) else { return nil }
        let pp = convert(p, to: page)
        let slop = 3 / max(scaleFactor, 0.01)
        for a in page.annotations.reversed() where AnnotationFactory.isEditable(a) {
            guard a.bounds.insetBy(dx: -slop, dy: -slop).contains(pp) else { continue }
            if AnnotationFactory.subtype(a) == "Ink",
               !AnnotationFactory.inkHit(a, at: pp, tolerance: inkTolerance(a)) { continue }
            return (a, page)
        }
        return nil
    }

    private func inkTolerance(_ a: PDFAnnotation) -> CGFloat {
        max(6 / max(scaleFactor, 0.01), a.border?.lineWidth ?? 1)
    }

    // MARK: Select tool: select, move, edit

    /// Returns false when the click should go to PDFKit (text selection, links).
    func beginAnnotationDrag(at p: NSPoint, event e: NSEvent) -> Bool {
        // ⌥ forces text selection, even on top of a highlight.
        guard !e.modifierFlags.contains(.option), let hit = editableAnnotation(at: p) else { return false }
        selected = hit
        if e.clickCount == 2, AnnotationFactory.subtype(hit.annotation) == "FreeText", commentingAllowed {
            drag = nil
            editTextBox(hit.annotation, on: hit.page)
            return true
        }
        drag = (convert(p, to: hit.page), hit.annotation.bounds, false)
        return true
    }

    func continueAnnotationDrag(to p: NSPoint) {
        guard let s = selected, var d = drag, commentingAllowed else { return }
        let pp = convert(p, to: s.page)
        let dx = pp.x - d.start.x, dy = pp.y - d.start.y
        if !d.moved, hypot(dx, dy) * scaleFactor < 3 { return }
        d.moved = true
        drag = d
        // Live preview without undo; the move is registered once on mouse-up.
        s.annotation.bounds = d.original.offsetBy(dx: dx, dy: dy)
        annotationsChanged(on: s.page)
        refreshOverlay()
    }

    func endAnnotationDrag(event e: NSEvent) {
        guard let d = drag, let s = selected else { drag = nil; return }
        drag = nil
        if d.moved {
            editor.setBounds(s.annotation, s.annotation.bounds, from: d.original, on: s.page)
            refreshOverlay()
        } else if AnnotationFactory.subtype(s.annotation) == "Text" {
            noteEditor.show(s.annotation, on: s.page, isNew: false)
        }
    }

    // MARK: Highlight, underline, strike-out

    func commitMarkup() {
        guard markupPending else { return }
        markupPending = false
        guard commentingAllowed, let sel = currentSelection,
              let type = AnnotationFactory.markupType(for: tool) else { return }
        let items = AnnotationFactory.markup(for: sel, type: type, color: Preferences.color(for: tool))
        guard !items.isEmpty else { return }
        // groupsByEvent: all lines of one selection undo as one step.
        for (page, a) in items { editor.add(a, to: page, name: tool.title) }
        clearSelection()
    }

    // MARK: Notes

    func placeOrEditNote(at p: NSPoint) {
        if let hit = editableAnnotation(at: p), AnnotationFactory.subtype(hit.annotation) == "Text" {
            noteEditor.show(hit.annotation, on: hit.page, isNew: false)
            return
        }
        guard let page = page(for: p, nearest: true) else { return }
        let a = AnnotationFactory.note(at: convert(p, to: page), color: Preferences.color(for: .note))
        // Added without undo: the undo step is registered when the note gets text (NoteEditor).
        editor.withoutUndo { page.addAnnotation(a) }
        annotationsChanged(on: page)
        noteEditor.show(a, on: page, isNew: true)
    }

    // MARK: Text boxes

    func beginTextBox(at p: NSPoint, event e: NSEvent) {
        if let hit = editableAnnotation(at: p), AnnotationFactory.subtype(hit.annotation) == "FreeText" {
            editTextBox(hit.annotation, on: hit.page)
            return
        }
        guard let page = page(for: p, nearest: true) else { return }
        band = (page, p)
        overlay.rubberBand = NSRect(origin: p, size: .zero)
    }

    func continueBand(to p: NSPoint) {
        guard let b = band else { return }
        overlay.rubberBand = NSRect(x: min(b.start.x, p.x), y: min(b.start.y, p.y),
                                    width: abs(p.x - b.start.x), height: abs(p.y - b.start.y))
    }

    func endBand(at p: NSPoint) {
        guard let b = band else { return }
        band = nil
        let viewRect = overlay.rubberBand ?? .zero
        overlay.rubberBand = nil
        var rect: NSRect
        if viewRect.width < 6 || viewRect.height < 6 {
            // A plain click: a 200×40 pt box whose top-left corner is at the click.
            let pp = convert(b.start, to: b.page)
            rect = NSRect(x: pp.x, y: pp.y - 40, width: 200, height: 40)
        } else {
            rect = convert(viewRect, to: b.page)
        }
        rect = rect.intersection(b.page.bounds(for: displayBox))
        guard !rect.isEmpty else { return }
        openTextBoxEditor(rect: rect, page: b.page, existing: nil)
    }

    func editTextBox(_ a: PDFAnnotation, on page: PDFPage) {
        openTextBoxEditor(rect: a.bounds, page: page, existing: a)
    }

    private func openTextBoxEditor(rect: NSRect, page: PDFPage, existing: PDFAnnotation?) {
        textBoxEditor?.commit()
        let color = existing?.fontColor ?? Preferences.color(for: .textBox)
        let ed = TextBoxEditor(pdfView: self, page: page, rect: rect, text: existing?.contents ?? "",
                               color: color)
        ed.onFinish = { [weak self] text, finalRect in
            guard let self else { return }
            self.textBoxEditor = nil
            guard let text else { return }                       // cancelled
            let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
            if let a = existing {
                if trimmed.isEmpty {
                    self.selected = nil
                    self.editor.remove(a, from: page, name: "Delete")
                } else if text != (a.contents ?? "") {
                    self.editor.setContents(a, text, on: page, name: "Edit Text")
                }
            } else if !trimmed.isEmpty {
                let a = AnnotationFactory.freeText(text, in: finalRect, color: color)
                self.editor.add(a, to: page, name: "Text Box")
            }
        }
        textBoxEditor = ed
        ed.begin()
    }

    // MARK: Pen

    func beginStroke(at p: NSPoint, event e: NSEvent) {
        guard let page = page(for: p, nearest: true) else { return }
        stroke = (page, [p], [pressure(e)])
        overlay.strokeColor = Preferences.color(for: .pen)
        overlay.strokeWidth = Preferences.penWidth * scaleFactor
        overlay.strokePoints = [p]
    }

    func continueStroke(to p: NSPoint, event e: NSEvent) {
        guard var s = stroke, let last = s.points.last else { return }
        // Only the overlay redraws per point; PDFKit is touched once, on mouse-up.
        guard hypot(p.x - last.x, p.y - last.y) >= 1.5 else { return }
        s.points.append(p)
        s.pressures.append(pressure(e))
        stroke = s
        overlay.strokePoints = s.points
    }

    func endStroke() {
        guard let s = stroke else { return }
        stroke = nil
        overlay.strokePoints = []
        let pagePoints = AnnotationFactory.smooth(s.points.map { convert($0, to: s.page) })
        let width = AnnotationFactory.penWidth(base: Preferences.penWidth, pressures: s.pressures)
        guard let a = AnnotationFactory.ink(points: pagePoints, width: width,
                                            color: Preferences.color(for: .pen)) else { return }
        editor.add(a, to: s.page, name: "Pen")
    }

    /// 0–1 on tablets and Force Touch trackpads; 1.0 for a mouse.
    private func pressure(_ e: NSEvent) -> CGFloat {
        let p = CGFloat(e.pressure)
        return p > 0 ? p : 1
    }

    // MARK: Eraser

    func erase(at p: NSPoint) {
        guard let hit = editableAnnotation(at: p) else { return }
        // Removed now without undo; one undo step for the whole drag is registered on mouse-up.
        if selected?.annotation === hit.annotation { selected = nil }
        erased.append(editor.detach(hit.annotation, from: hit.page))
    }

    func endErase() {
        guard !erased.isEmpty else { return }
        editor.registerRemoved(erased, name: "Erase")
        erased = []
    }
}
