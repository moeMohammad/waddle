import AppKit
import PDFKit

/// Tool handlers: markup, notes, text boxes, pen, eraser, and moving annotations.
extension WaddlePDFView {
    // MARK: Hit testing

    /// The topmost editable annotation under view point `p`.
    func editableAnnotation(at p: NSPoint) -> (annotation: PDFAnnotation, page: PDFPage)? {
        guard let page = page(for: p, nearest: false) else { return nil }
        let pp = convert(p, to: page)
        let slop = 3 / scaleFactor
        for a in page.annotations.reversed() where AnnotationFactory.isEditable(a) {
            guard a.bounds.insetBy(dx: -slop, dy: -slop).contains(pp) else { continue }
            if AnnotationFactory.subtype(a) == "Ink",
               !AnnotationFactory.inkHit(a, at: pp, tolerance: inkTolerance(a)) { continue }
            return (a, page)
        }
        return nil
    }

    private func inkTolerance(_ a: PDFAnnotation) -> CGFloat {
        max(6 / scaleFactor, a.border?.lineWidth ?? 1)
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

    func endAnnotationDrag() {
        defer { drag = nil }
        guard let d = drag, let s = selected else { return }
        if d.moved {
            registerMove()
        } else if AnnotationFactory.subtype(s.annotation) == "Text" {
            noteEditor.show(s.annotation, on: s.page, isNew: false)
        }
    }

    private func registerMove() {
        guard let d = drag, d.moved, let s = selected else { return }
        drag?.moved = false
        editor.setBounds(s.annotation, s.annotation.bounds, from: d.original, on: s.page)
        refreshOverlay()
    }

    /// A key can end a move or an erase before the mouse button is up. What it did so far becomes the undo step.
    func registerInterruptedGesture() {
        registerMove()
        endErase()
    }

    // MARK: Changing an existing annotation

    private static let swatches = [("Yellow", "#FFD84D"), ("Green", "#5CC46B"), ("Blue", "#4D9DE0"),
                                   ("Pink", "#F06FA4"), ("Red", "#E5484D"), ("Black", "#000000")]

    func annotationMenu(for a: PDFAnnotation) -> NSMenu {
        let menu = NSMenu()
        let subtype = AnnotationFactory.subtype(a)
        if subtype == "Text" || subtype == "FreeText" {
            menu.addItem(action("Edit Text…", #selector(editSelectedAnnotation(_:))))
        }
        let colours = NSMenu()
        for (name, hex) in Self.swatches {
            let item = action(name, #selector(setSelectedColor(_:)), value: hex)
            item.image = swatch(hex)
            colours.addItem(item)
        }
        addSubmenu("Colour", colours, to: menu)
        if subtype == "Ink" {
            let widths = NSMenu()
            for w in [1.0, 2.0, 3.0, 4.0, 6.0, 8.0] {
                let item = action("\(w.formatted()) pt", #selector(setSelectedLineWidth(_:)), value: w)
                item.state = abs(AnnotationFactory.lineWidth(of: a) - w) < 0.01 ? .on : .off
                widths.addItem(item)
            }
            addSubmenu("Line Width", widths, to: menu)
        }
        if subtype == "FreeText" {
            let sizes = NSMenu()
            for s in [9.0, 10.0, 12.0, 14.0, 18.0, 24.0, 36.0] {
                let item = action("\(s.formatted()) pt", #selector(setSelectedFontSize(_:)), value: s)
                item.state = abs(AnnotationFactory.fontSize(of: a) - s) < 0.01 ? .on : .off
                sizes.addItem(item)
            }
            addSubmenu("Font Size", sizes, to: menu)
        }
        menu.addItem(.separator())
        menu.addItem(action("Delete Annotation", #selector(deleteFromMenu(_:))))
        return menu
    }

    private func action(_ title: String, _ selector: Selector, value: Any? = nil) -> NSMenuItem {
        let item = NSMenuItem(title: title, action: selector, keyEquivalent: "")
        item.target = self
        item.representedObject = value
        return item
    }

    private func addSubmenu(_ title: String, _ submenu: NSMenu, to menu: NSMenu) {
        let item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        item.submenu = submenu
        menu.addItem(item)
    }

    private func swatch(_ hex: String) -> NSImage {
        NSImage(size: NSSize(width: 12, height: 12), flipped: false) { r in
            (NSColor(hex: hex) ?? .black).setFill()
            NSBezierPath(ovalIn: r.insetBy(dx: 1, dy: 1)).fill()
            return true
        }
    }

    @objc func editSelectedAnnotation(_ sender: Any?) {
        guard let s = selected else { return }
        if AnnotationFactory.subtype(s.annotation) == "FreeText" {
            editTextBox(s.annotation, on: s.page)
        } else {
            noteEditor.show(s.annotation, on: s.page, isNew: false)
        }
    }

    @objc func setSelectedColor(_ sender: NSMenuItem) {
        guard let s = selected, let hex = sender.representedObject as? String,
              let color = NSColor(hex: hex) else { return }
        editor.setColor(s.annotation, color, on: s.page)
        onSelectionChanged?()
    }

    @objc func setSelectedLineWidth(_ sender: NSMenuItem) {
        guard let s = selected, let width = sender.representedObject as? Double else { return }
        editor.setLineWidth(s.annotation, CGFloat(width), on: s.page)
    }

    @objc func setSelectedFontSize(_ sender: NSMenuItem) {
        guard let s = selected, let size = sender.representedObject as? Double else { return }
        editor.setFontSize(s.annotation, CGFloat(size), on: s.page)
    }

    @objc func deleteFromMenu(_ sender: Any?) { deleteSelectedAnnotation() }

    /// Scrolls to an annotation from the list and selects it.
    func reveal(_ a: PDFAnnotation, on page: PDFPage) {
        tool = .select
        go(to: a.bounds, on: page)
        selected = (a, page)
    }

    // MARK: Highlight, underline, strike-out

    func commitMarkup() {
        guard markupPending else { return }
        markupPending = false
        guard let sel = currentSelection, let type = AnnotationFactory.markupType(for: tool) else { return }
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
        guard let page = page(for: p, nearest: false) else { return }
        let a = AnnotationFactory.note(at: convert(p, to: page), color: Preferences.color(for: .note))
        // Added without undo: the undo step is registered when the note gets text (NoteEditor).
        page.addAnnotation(a)
        annotationsChanged(on: page)
        noteEditor.show(a, on: page, isNew: true)
    }

    // MARK: Text boxes

    func beginTextBox(at p: NSPoint) {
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

    func endBand() {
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
        let color = existing.map(AnnotationFactory.color(of:)) ?? Preferences.color(for: .textBox)
        let ed = TextBoxEditor(pdfView: self, page: page, rect: rect, text: existing?.contents ?? "",
                               color: color,
                               fontSize: existing.map(AnnotationFactory.fontSize(of:)) ?? AnnotationFactory.textFontSize)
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
                    self.editor.setText(a, text, bounds: finalRect, on: page)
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
