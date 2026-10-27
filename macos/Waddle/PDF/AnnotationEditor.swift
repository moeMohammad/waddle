import AppKit
import PDFKit

/// Every annotation change goes through here: it refreshes the view and registers undo.
/// Registering undo marks the NSDocument as edited, so nothing calls updateChangeCount.
final class AnnotationEditor {
    /// What came off a page in one removal: the annotation plus a popup PDFKit didn't remove with it.
    typealias Removed = (annotations: [PDFAnnotation], page: PDFPage)

    weak var pdfView: PDFView?
    let undoManager: UndoManager?

    init(pdfView: PDFView?, undoManager: UndoManager?) {
        self.pdfView = pdfView
        self.undoManager = undoManager
    }

    func add(_ a: PDFAnnotation, to page: PDFPage, name: String) {
        attachAll([([a], page)], name: name)
    }

    /// Registers the undo for an annotation that is already on the page (added without undo).
    func registerAdded(_ a: PDFAnnotation, on page: PDFPage, name: String) {
        let item: Removed = ([a], page)
        undoManager?.registerUndo(withTarget: self) { $0.detachAll([item], name: name) }
        undoManager?.setActionName(name)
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
        pdfView?.annotationsChanged(on: page)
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
            pdfView?.annotationsChanged(on: page)
        }
        undoManager?.registerUndo(withTarget: self) { $0.detachAll(items, name: name) }
        undoManager?.setActionName(name)
    }

    private func detachAll(_ items: [Removed], name: String, alreadyDetached: Bool = false) {
        if !alreadyDetached {
            for (annots, page) in items {
                for a in annots.reversed() { page.removeAnnotation(a) }      // popups first
                pdfView?.annotationsChanged(on: page)
            }
        }
        registerRemoved(items, name: name)
    }

    func setBounds(_ a: PDFAnnotation, _ new: NSRect, from old: NSRect, on page: PDFPage) {
        a.bounds = new
        Self.refreshAfterMove(a)
        pdfView?.annotationsChanged(on: page)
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
        pdfView?.annotationsChanged(on: page)
        undoManager?.registerUndo(withTarget: self) { $0.setContents(a, old, on: page, name: name) }
        undoManager?.setActionName(name)
    }

    /// Changes made outside undo (live previews, throwaway notes).
    func withoutUndo(_ body: () -> Void) {
        undoManager?.disableUndoRegistration()
        body()
        undoManager?.enableUndoRegistration()
    }
}
