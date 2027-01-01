import AppKit
import PDFKit

/// Every annotation change goes through here: it refreshes the view and registers undo.
/// Registering undo marks the NSDocument as edited when the event ends, so nothing here calls updateChangeCount.
final class AnnotationEditor {
    /// What came off a page in one removal: the annotation plus a popup PDFKit didn't remove with it.
    typealias Removed = (annotations: [PDFAnnotation], page: PDFPage)

    weak var pdfView: PDFView?
    let undoManager: UndoManager?
    /// Called with the page after every change, undo and redo included.
    var onChange: ((PDFPage) -> Void)?

    init(pdfView: PDFView?, undoManager: UndoManager?) {
        self.pdfView = pdfView
        self.undoManager = undoManager
    }

    /// Redraws the page and tells the sidebar.
    func refresh(_ page: PDFPage) {
        pdfView?.annotationsChanged(on: page)
        onChange?(page)
    }

    func add(_ a: PDFAnnotation, to page: PDFPage, name: String) {
        attachAll([([a], page)], name: name)
    }

    /// Adds annotations across one or more pages as a single undo step.
    func add(_ items: [(PDFAnnotation, PDFPage)], name: String) {
        guard !items.isEmpty else { return }
        attachAll(items.map { ([$0.0], $0.1) }, name: name)
    }

    /// Registers the undo for an annotation that is already on the page (added without undo).
    func registerAdded(_ a: PDFAnnotation, on page: PDFPage, name: String) {
        let item: Removed = ([a], page)
        undoManager?.registerUndo(withTarget: self) { $0.detachAll([item], name: name) }
        undoManager?.setActionName(name)
        refresh(page)
    }

    func remove(_ a: PDFAnnotation, from page: PDFPage, name: String) {
        registerRemoved([detach(a, from: page)], name: name)
    }

    /// Takes an annotation off its page without registering undo; pass the result to `registerRemoved`.
    /// PDFKit removes the popup of a note it made itself, but not of one from another app (MuPDF).
    func detach(_ a: PDFAnnotation, from page: PDFPage) -> Removed {
        FreeTextAnnotation.hydrate(page: page)
        var removed = [a]
        // The popup must go first: removed after its note, PDFKit still writes it to the file.
        if let popup = a.popup, page.annotations.contains(where: { $0 === popup }) {
            page.removeAnnotation(popup)
            removed.append(popup)
        }
        page.removeAnnotation(a)
        refresh(page)
        return (removed, page)
    }

    /// Registers one undo step for annotations already taken off their pages.
    func registerRemoved(_ items: [Removed], name: String) {
        undoManager?.registerUndo(withTarget: self) { $0.attachAll(items, name: name) }
        undoManager?.setActionName(name)
    }

    private func attachAll(_ items: [Removed], name: String) {
        for (annots, page) in items {
            for a in annots where !page.annotations.contains(where: { $0 === a }) { page.addAnnotation(a) }
            refresh(page)
        }
        undoManager?.registerUndo(withTarget: self) { $0.detachAll(items, name: name) }
        undoManager?.setActionName(name)
    }

    private func detachAll(_ items: [Removed], name: String) {
        for (annots, page) in items {
            for a in annots.reversed() { page.removeAnnotation(a) }      // popups first
            refresh(page)
        }
        registerRemoved(items, name: name)
    }

    func setBounds(_ a: PDFAnnotation, _ new: NSRect, from old: NSRect, on page: PDFPage) {
        a.bounds = new
        Self.refreshAfterMove(a)
        refresh(page)
        undoManager?.registerUndo(withTarget: self) { $0.setBounds(a, old, from: new, on: page) }
        undoManager?.setActionName("Move")
    }

    /// For an ink annotation read from a file, PDFKit moves /Rect but keeps the old /InkList and
    /// regenerates the appearance without a colour. Re-adding the paths and the colour makes it
    /// write both again. (QuadPoints of markup follow the bounds on their own; FreeText must keep /RC and /DS.)
    static func refreshAfterMove(_ a: PDFAnnotation) {
        let type = AnnotationFactory.subtype(a)
        if type == "FreeText" { return }
        if type == "Ink", let paths = a.paths {
            for p in paths { a.remove(p) }
            for p in paths { a.add(p) }
        }
        let color = a.color
        a.color = .clear
        a.color = color
    }

    func setContents(_ a: PDFAnnotation, _ text: String, on page: PDFPage) {
        let old = a.contents ?? ""
        a.contents = text
        refresh(page)
        undoManager?.registerUndo(withTarget: self) { $0.setContents(a, old, on: page) }
        undoManager?.setActionName("Edit Note")
    }

    /// Updates a FreeText annotation in one undo step (text, formatting, font, size, colour, bounds).
    /// When only bounds changed, leaves `/RC` and `/DS` untouched so boxes from other programs keep theirs.
    func updateFreeText(_ a: PDFAnnotation, to new: FreeTextSnapshot, from old: FreeTextSnapshot,
                        on page: PDFPage, name: String = "Edit Text") {
        let onlyGeometry = new.richText == old.richText && new.style == old.style
            && new.preserveOriginalRich == old.preserveOriginalRich
        if onlyGeometry {
            let sizeChanged = abs(new.bounds.width - old.bounds.width) > 0.01
                || abs(new.bounds.height - old.bounds.height) > 0.01
            a.bounds = new.bounds
            if sizeChanged, let ft = a as? FreeTextAnnotation {
                // Re-wrap text at the new box size without touching /RC or /DS.
                ft.removeValue(forAnnotationKey: .appearanceDictionary)
                ft.setCustomRendering(richText: new.richText, style: new.style, enabled: true)
            }
        } else {
            AnnotationFactory.apply(snapshot: new, to: a)
        }
        refresh(page)
        undoManager?.registerUndo(withTarget: self) { $0.updateFreeText(a, to: old, from: new, on: page, name: name) }
        undoManager?.setActionName(name)
    }

    /// Convenience for changing plain text and bounds of a text box.
    func setText(_ a: PDFAnnotation, _ text: String, bounds: NSRect, on page: PDFPage) {
        let old = AnnotationFactory.snapshot(of: a)
        var new = old
        new.bounds = bounds
        new.richText = RichText(plain: text)
        new.preserveOriginalRich = false
        updateFreeText(a, to: new, from: old, on: page, name: "Edit Text")
    }

    func setColor(_ a: PDFAnnotation, _ color: NSColor, on page: PDFPage) {
        if AnnotationFactory.subtype(a) == "FreeText" {
            let old = AnnotationFactory.snapshot(of: a)
            var new = old
            new.style = TextBoxStyle(font: old.style.font, size: old.style.size, color: color)
            new.preserveOriginalRich = false
            updateFreeText(a, to: new, from: old, on: page, name: "Change Colour")
            return
        }
        let old = AnnotationFactory.color(of: a)
        AnnotationFactory.setColor(color, on: a)
        if AnnotationFactory.subtype(a) == "Ink" { Self.refreshAfterMove(a) }
        refresh(page)
        undoManager?.registerUndo(withTarget: self) { $0.setColor(a, old, on: page) }
        undoManager?.setActionName("Change Colour")
    }

    func setLineWidth(_ a: PDFAnnotation, _ width: CGFloat, on page: PDFPage) {
        setLineWidth(a, width, bounds: AnnotationFactory.inkBounds(of: a, width: width), on: page)
    }

    private func setLineWidth(_ a: PDFAnnotation, _ width: CGFloat, bounds: NSRect, on page: PDFPage) {
        let old = (width: AnnotationFactory.lineWidth(of: a), bounds: a.bounds)
        AnnotationFactory.setLineWidth(width, on: a)
        AnnotationFactory.setInkBounds(bounds, on: a)
        Self.refreshAfterMove(a)
        refresh(page)
        undoManager?.registerUndo(withTarget: self) { $0.setLineWidth(a, old.width, bounds: old.bounds, on: page) }
        undoManager?.setActionName("Change Line Width")
    }

    func setFontSize(_ a: PDFAnnotation, _ size: CGFloat, on page: PDFPage) {
        let old = AnnotationFactory.snapshot(of: a)
        var new = old
        new.style.size = size
        new.bounds = TextBoxFrame.fitted(old.bounds, minHeight: old.bounds.height, richText: old.richText,
                                         style: new.style, pageBounds: page.bounds(for: .cropBox))
        new.preserveOriginalRich = false
        updateFreeText(a, to: new, from: old, on: page, name: "Change Font Size")
    }

    func setTextFont(_ a: PDFAnnotation, _ font: TextBoxFont, on page: PDFPage) {
        let old = AnnotationFactory.snapshot(of: a)
        var new = old
        new.style.font = font
        new.bounds = TextBoxFrame.fitted(old.bounds, minHeight: old.bounds.height, richText: old.richText,
                                         style: new.style, pageBounds: page.bounds(for: .cropBox))
        new.preserveOriginalRich = false
        updateFreeText(a, to: new, from: old, on: page, name: "Change Font")
    }
}
