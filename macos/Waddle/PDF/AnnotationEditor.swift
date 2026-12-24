import AppKit
import PDFKit

/// Every annotation change goes through here: it refreshes the view and registers undo.
/// Registering undo marks the NSDocument as edited, so nothing calls updateChangeCount.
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

    /// Registers the undo for an annotation that is already on the page (added without undo).
    func registerAdded(_ a: PDFAnnotation, on page: PDFPage, name: String) {
        let item: Removed = ([a], page)
        undoManager?.registerUndo(withTarget: self) { $0.detachAll([item], name: name) }
        undoManager?.setActionName(name)
        onChange?(page)
    }

    func remove(_ a: PDFAnnotation, from page: PDFPage, name: String) {
        detachAll([detach(a, from: page)], name: name, alreadyDetached: true)
    }

    /// Takes an annotation off its page without registering undo; pass the result to `registerRemoved`.
    /// PDFKit removes the popup of a note it made itself, but not of one from another app (MuPDF).
    func detach(_ a: PDFAnnotation, from page: PDFPage) -> Removed {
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

    /// Registers one undo step for annotations already taken off their pages (an eraser drag).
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

    private func detachAll(_ items: [Removed], name: String, alreadyDetached: Bool = false) {
        if !alreadyDetached {
            for (annots, page) in items {
                for a in annots.reversed() { page.removeAnnotation(a) }      // popups first
                refresh(page)
            }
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
    /// write both again. (QuadPoints of markup follow the bounds on their own.)
    static func refreshAfterMove(_ a: PDFAnnotation) {
        if AnnotationFactory.subtype(a) == "Ink", let paths = a.paths {
            for p in paths { a.remove(p) }
            for p in paths { a.add(p) }
        }
        let color = a.color
        a.color = .clear
        a.color = color
    }

    func setContents(_ a: PDFAnnotation, _ text: String, on page: PDFPage, name: String = "Edit Note") {
        let old = a.contents ?? ""
        a.contents = text
        refresh(page)
        undoManager?.registerUndo(withTarget: self) { $0.setContents(a, old, on: page, name: name) }
        undoManager?.setActionName(name)
    }

    func setColor(_ a: PDFAnnotation, _ color: NSColor, on page: PDFPage) {
        let old = AnnotationFactory.color(of: a)
        AnnotationFactory.setColor(color, on: a)
        if AnnotationFactory.subtype(a) == "Ink" { Self.refreshAfterMove(a) }
        refresh(page)
        undoManager?.registerUndo(withTarget: self) { $0.setColor(a, old, on: page) }
        undoManager?.setActionName("Change Colour")
    }

    func setLineWidth(_ a: PDFAnnotation, _ width: CGFloat, on page: PDFPage) {
        let old = AnnotationFactory.lineWidth(of: a)
        AnnotationFactory.setLineWidth(width, on: a)
        Self.refreshAfterMove(a)
        refresh(page)
        undoManager?.registerUndo(withTarget: self) { $0.setLineWidth(a, old, on: page) }
        undoManager?.setActionName("Change Line Width")
    }

    func setFontSize(_ a: PDFAnnotation, _ size: CGFloat, on page: PDFPage) {
        let old = AnnotationFactory.fontSize(of: a)
        AnnotationFactory.setFontSize(size, on: a)
        refresh(page)
        undoManager?.registerUndo(withTarget: self) { $0.setFontSize(a, old, on: page) }
        undoManager?.setActionName("Change Font Size")
    }

    /// Changes made outside undo (live previews, throwaway notes).
    func withoutUndo(_ body: () -> Void) {
        undoManager?.disableUndoRegistration()
        body()
        undoManager?.enableUndoRegistration()
    }
}
