import AppKit
import PDFKit

/// Spatial text selection, live tool-coloured markup preview, select-tool context menu markup,
/// and the floating MarkupBar for existing highlights, underlines and strike-outs.
extension WaddlePDFView {
    struct TextDragState {
        let pressPoint: NSPoint
        let pressPage: PDFPage
        let pressPagePoint: NSPoint
        let hitMarkup: (annotation: PDFAnnotation, page: PDFPage)?
        let clickCount: Int
        var dragged: Bool = false
        var replaceLastWord: Bool = false
    }

    var isMarkupTool: Bool {
        tool == .highlight || tool == .underline || tool == .strikeOut
    }

    var hasActiveTextSelection: Bool {
        textSelection.hasSelection || (currentSelection?.string?.isEmpty == false)
    }

    var activeSelectedText: String {
        if textSelection.hasSelection { return textSelection.text() }
        return currentSelection?.string ?? ""
    }

    // MARK: MarkupBar

    func setupMarkupBar() {
        addSubview(markupBar)
        markupBar.onColorChosen = { [weak self] color in
            guard let self, let s = self.selected, self.commentingAllowed else { return }
            self.editor.setColor(s.annotation, color, on: s.page)
            self.markupBar.configure(subtype: AnnotationFactory.subtype(s.annotation),
                                     color: AnnotationFactory.color(of: s.annotation))
            self.positionMarkupBar()
            self.onSelectionChanged?()
            self.window?.makeFirstResponder(self)
        }
        markupBar.onRemove = { [weak self] in
            self?.deleteSelectedAnnotation()
            self?.window?.makeFirstResponder(self)
        }
    }

    func openMarkupBar(for annotation: PDFAnnotation, on page: PDFPage, at pagePoint: NSPoint) {
        guard commentingAllowed, AnnotationFactory.isMarkup(annotation) else { return }
        markupBarAnchor = (page, pagePoint)
        selected = (annotation, page)
        markupBar.configure(subtype: AnnotationFactory.subtype(annotation),
                            color: AnnotationFactory.color(of: annotation))
        positionMarkupBar()
        markupBar.isHidden = false
        if markupBar.superview === self {
            addSubview(markupBar, positioned: .above, relativeTo: overlay)
        }
    }

    func syncMarkupBar() {
        guard let s = selected, commentingAllowed, AnnotationFactory.isMarkup(s.annotation),
              markupBarAnchor != nil else {
            hideMarkupBar()
            return
        }
        markupBar.configure(subtype: AnnotationFactory.subtype(s.annotation),
                            color: AnnotationFactory.color(of: s.annotation))
        positionMarkupBar()
        markupBar.isHidden = false
    }

    func hideMarkupBar() {
        markupBarAnchor = nil
        markupBar.isHidden = true
    }

    func positionMarkupBar() {
        guard !markupBar.isHidden, let anchor = markupBarAnchor else { return }
        let viewPoint = convert(anchor.point, from: anchor.page)
        markupBar.position(around: viewPoint, in: bounds)
    }

    // MARK: Text selection & markup interaction

    func clearTextSelection() {
        textSelection.clear()
        clearSelection()
        refreshSelectionOverlay()
    }

    func refreshSelectionOverlay() {
        overlay.selectionStyle = selectionOverlayStyle()
        overlay.selectionQuads = textSelection.parts.flatMap { part in
            part.quads.map { quad in quad.mapped { convert($0, from: part.page) } }
        }
    }

    private func selectionOverlayStyle() -> OverlayView.SelectionStyle {
        switch tool {
        case .highlight: .highlight(Preferences.color(for: .highlight))
        case .underline: .underline(Preferences.color(for: .underline))
        case .strikeOut: .strikeOut(Preferences.color(for: .strikeOut))
        default: .text
        }
    }

    func beginTextInteraction(at p: NSPoint, event e: NSEvent) {
        clearSelection()
        guard let page = page(for: p, nearest: true) else {
            selected = nil
            clearTextSelection()
            return
        }
        let onPage = self.page(for: p, nearest: false) != nil
        let pp = convert(p, to: page)
        let hit = onPage && !e.modifierFlags.contains(.option) ? editableAnnotation(at: p) : nil
        let hitMarkup = hit.flatMap { AnnotationFactory.isMarkup($0.annotation) ? $0 : nil }

        if e.clickCount >= 3 {
            if isMarkupTool {
                let replaceWord = lastWordMarkup.map {
                    $0.page === page && hypot(p.x - $0.viewPoint.x, p.y - $0.viewPoint.y) < 8
                } ?? false
                if !replaceWord, hitMarkup != nil { return }
                selected = nil
                textSelection.selectLine(on: page, at: pp)
                textDrag = TextDragState(pressPoint: p, pressPage: page, pressPagePoint: pp,
                                         hitMarkup: nil, clickCount: 3, dragged: true,
                                         replaceLastWord: replaceWord)
                refreshSelectionOverlay()
                return
            }
            selected = nil
            textSelection.selectLine(on: page, at: pp)
            textDrag = TextDragState(pressPoint: p, pressPage: page, pressPagePoint: pp,
                                     hitMarkup: nil, clickCount: 3, dragged: true)
            refreshSelectionOverlay()
            return
        }

        if e.clickCount == 2 {
            if isMarkupTool {
                // First click already opened/hit the markup; never double-mark already-marked text.
                if hitMarkup != nil || (selected.map { $0.page === page && AnnotationFactory.isMarkup($0.annotation) } == true) {
                    return
                }
                selected = nil
                textSelection.selectWord(on: page, at: pp)
                textDrag = TextDragState(pressPoint: p, pressPage: page, pressPagePoint: pp,
                                         hitMarkup: nil, clickCount: 2, dragged: true)
                refreshSelectionOverlay()
                return
            }
            selected = nil
            textSelection.selectWord(on: page, at: pp)
            textDrag = TextDragState(pressPoint: p, pressPage: page, pressPagePoint: pp,
                                     hitMarkup: nil, clickCount: 2, dragged: true)
            refreshSelectionOverlay()
            return
        }

        lastWordMarkup = nil
        selected = nil
        textSelection.begin(page: page, at: pp)
        textDrag = TextDragState(pressPoint: p, pressPage: page, pressPagePoint: pp,
                                 hitMarkup: hitMarkup, clickCount: 1)
        refreshSelectionOverlay()
    }

    func continueTextInteraction(to p: NSPoint, event e: NSEvent) {
        guard var td = textDrag else { return }
        if td.clickCount >= 2 { return }
        if !td.dragged {
            guard hypot(p.x - td.pressPoint.x, p.y - td.pressPoint.y) >= 3 else { return }
            td.dragged = true
            textDrag = td
        }
        documentView?.autoscroll(with: e)
        guard let page = page(for: p, nearest: true) else { return }
        textSelection.update(page: page, at: convert(p, to: page))
        refreshSelectionOverlay()
    }

    func endTextInteraction(at p: NSPoint) {
        guard let td = textDrag else { return }
        textDrag = nil
        if !td.dragged {
            clearTextSelection()
            if tool == .select {
                if followLink(at: td.pressPagePoint, on: td.pressPage) { return }
                if let hm = td.hitMarkup, commentingAllowed {
                    openMarkupBar(for: hm.annotation, on: hm.page, at: td.pressPagePoint)
                }
            } else if isMarkupTool, let hm = td.hitMarkup, commentingAllowed {
                openMarkupBar(for: hm.annotation, on: hm.page, at: td.pressPagePoint)
            }
            return
        }
        if isMarkupTool {
            if td.replaceLastWord, let prev = lastWordMarkup {
                let stillPresent = prev.annotations.allSatisfy { a in
                    prev.page.annotations.contains { $0 === a }
                }
                if stillPresent {
                    if undoManagerForEdits?.canUndo == true {
                        undoManagerForEdits?.undo()
                    } else {
                        for a in prev.annotations { prev.page.removeAnnotation(a) }
                        editor.refresh(prev.page)
                    }
                }
                lastWordMarkup = nil
            }
            let added = commitTextMarkup(mode: tool)
            if td.clickCount == 2, !added.isEmpty, let firstPage = added.first?.1 {
                lastWordMarkup = (firstPage, added.map(\.0), td.pressPoint)
            } else {
                lastWordMarkup = nil
            }
            clearTextSelection()
        }
    }

    @discardableResult
    func commitTextMarkup(mode: ToolMode) -> [(PDFAnnotation, PDFPage)] {
        guard commentingAllowed, let type = AnnotationFactory.markupType(for: mode) else { return [] }
        let color = Preferences.color(for: mode)
        var items: [(PDFAnnotation, PDFPage)] = []
        if textSelection.hasSelection {
            for part in textSelection.parts {
                if let a = AnnotationFactory.markup(quads: part.quads, type: type, color: color) {
                    items.append((a, part.page))
                }
            }
        } else if let sel = currentSelection {
            // Fallback for programmatic PDFSelection (e.g. search or direct PDFSelection).
            var byPage: [(PDFPage, [PageQuad])] = []
            for line in sel.selectionsByLine() {
                for page in line.pages {
                    let b = line.bounds(for: page)
                    guard b.width > 0.5, b.height > 0.5 else { continue }
                    let quad = PageQuad(ul: NSPoint(x: b.minX, y: b.maxY), ur: NSPoint(x: b.maxX, y: b.maxY),
                                        ll: NSPoint(x: b.minX, y: b.minY), lr: NSPoint(x: b.maxX, y: b.minY))
                    if let idx = byPage.firstIndex(where: { $0.0 === page }) {
                        byPage[idx].1.append(quad)
                    } else {
                        byPage.append((page, [quad]))
                    }
                }
            }
            for (page, quads) in byPage {
                if let a = AnnotationFactory.markup(quads: quads, type: type, color: color) {
                    items.append((a, page))
                }
            }
        }
        guard !items.isEmpty else { return [] }
        // Keep the new markup visible in the overlay until PDFKit creates its layer on the next turn.
        var pendingIDs: [UUID] = []
        for (a, page) in items {
            pendingIDs.append(overlay.addPendingMarkup(bounds: a.bounds, type: type, color: color,
                                                       page: page, annotation: a))
        }
        editor.add(items, name: mode.title)
        for id in pendingIDs { schedulePendingRemoval(id: id, waitForRasterization: false) }
        return items
    }

    // MARK: Context menu & links

    func enrichPageMenu(_ menu: NSMenu?, at point: NSPoint) -> NSMenu? {
        let linkURL = linkAnnotation(at: point)?.url ?? (linkAnnotation(at: point)?.action as? PDFActionURL)?.url
        for item in menu?.items ?? [] {
            switch item.action.map(NSStringFromSelector) {
            case "_setAutoSize:": item.action = #selector(DocumentWindowController.zoomFitWidth(_:))
            case "_setActualSize:": item.action = #selector(DocumentWindowController.zoomActualSize(_:))
            case "_setDoublePageScrolling:": item.action = #selector(DocumentWindowController.toggleTwoPages(_:))
            case "_setSinglePage:", "_setSinglePageScrolling:", "_setDoublePage:": menu?.removeItem(item); continue
            case let sel? where sel.localizedCaseInsensitiveContains("open") && sel.localizedCaseInsensitiveContains("link"):
                guard let url = linkURL else { continue }
                item.action = #selector(openContextMenuLink(_:))
                item.target = self
                item.representedObject = url
                continue
            default: continue
            }
            item.target = nil
        }
        guard let menu, tool == .select, hasActiveTextSelection else { return menu }

        let selectedText = activeSelectedText
        var insertIndex = 0
        if let copyIdx = menu.items.firstIndex(where: { $0.action == #selector(NSText.copy(_:)) }) {
            insertIndex = copyIdx + 1
        } else if !selectedText.isEmpty {
            let copyItem = NSMenuItem(title: "Copy", action: #selector(copy(_:)), keyEquivalent: "")
            copyItem.target = self
            menu.insertItem(copyItem, at: 0)
            insertIndex = 1
        }
        if commentingAllowed {
            let choices: [(String, ToolMode)] = [
                ("Highlight", .highlight),
                ("Underline", .underline),
                ("Strike Out", .strikeOut),
            ]
            for (title, mode) in choices {
                let item = NSMenuItem(title: title, action: #selector(markSelectionFromMenu(_:)), keyEquivalent: "")
                item.target = self
                item.representedObject = mode
                menu.insertItem(item, at: insertIndex)
                insertIndex += 1
            }
        }
        if insertIndex > 0, insertIndex < menu.items.count, !menu.items[insertIndex].isSeparatorItem {
            menu.insertItem(.separator(), at: insertIndex)
        }
        return menu
    }

    @objc func markSelectionFromMenu(_ sender: NSMenuItem) {
        guard let mode = sender.representedObject as? ToolMode else { return }
        commitTextMarkup(mode: mode)
        clearTextSelection()
    }

    func followLink(at pagePoint: NSPoint, on page: PDFPage) -> Bool {
        for a in page.annotations.reversed() where AnnotationFactory.subtype(a) == "Link" {
            guard a.bounds.contains(pagePoint) else { continue }
            if let action = a.action {
                perform(action)
                return true
            }
            if let dest = a.destination {
                go(to: dest)
                return true
            }
            if let url = a.url {
                perform(PDFActionURL(url: url))
                return true
            }
        }
        return false
    }
}
