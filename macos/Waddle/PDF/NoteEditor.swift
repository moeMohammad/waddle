import AppKit
import PDFKit

/// A popover for editing a sticky note's text.
final class NoteEditor: NSObject, NSPopoverDelegate {
    private unowned let pdfView: WaddlePDFView
    private var popover: NSPopover?
    private(set) var textView: NSTextView?
    private var current: (annotation: PDFAnnotation, page: PDFPage, isNew: Bool, original: String)?

    init(pdfView: WaddlePDFView) {
        self.pdfView = pdfView
    }

    var hasChanges: Bool { current.map { $0.original != textView?.string } ?? false }

    func show(_ a: PDFAnnotation, on page: PDFPage, isNew: Bool) {
        commit()
        let editable = pdfView.commentingAllowed
        let scroll = NSScrollView(frame: NSRect(x: 0, y: 0, width: 240, height: 160))
        scroll.hasVerticalScroller = true
        scroll.borderType = .noBorder
        scroll.drawsBackground = false
        let tv = NSTextView(frame: scroll.bounds)
        tv.autoresizingMask = [.width]
        tv.isRichText = false
        tv.allowsUndo = true
        tv.isEditable = editable
        tv.font = .systemFont(ofSize: NSFont.systemFontSize)
        tv.drawsBackground = false
        tv.textContainerInset = NSSize(width: 6, height: 6)
        tv.string = a.contents ?? ""
        scroll.documentView = tv

        let vc = NSViewController()
        vc.view = scroll
        let pop = NSPopover()
        pop.contentViewController = vc
        pop.contentSize = scroll.frame.size
        pop.behavior = .transient
        pop.delegate = self
        current = (a, page, isNew, a.contents ?? "")
        popover = pop
        textView = tv
        let anchor = pdfView.convert(a.bounds, from: page)
        pop.show(relativeTo: anchor, of: pdfView, preferredEdge: .maxX)
        tv.window?.makeFirstResponder(tv)
    }

    /// Arrives only after the closing animation, when another note's popover may already be open.
    func popoverDidClose(_ notification: Notification) {
        if notification.object as? NSPopover === popover { commit() }
    }

    /// Stores the text and closes the popover.
    func commit() {
        guard let c = current, let tv = textView else { return }
        let closing = popover
        current = nil
        popover = nil
        textView = nil
        closing?.close()
        let text = tv.string
        let editor = pdfView.editor
        if c.isNew {
            if text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                // A brand-new note left empty disappears without leaving an undo step.
                editor.withoutUndo { c.page.removeAnnotation(c.annotation) }
                editor.refresh(c.page)
            } else {
                editor.withoutUndo { c.annotation.contents = text }
                editor.refresh(c.page)
                editor.registerAdded(c.annotation, on: c.page, name: "Note")
            }
        } else if text != c.original {
            editor.setContents(c.annotation, text, on: c.page)
        }
        pdfView.window?.makeFirstResponder(pdfView)
    }
}
