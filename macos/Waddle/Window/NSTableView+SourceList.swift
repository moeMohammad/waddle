import AppKit

extension NSTableView {
    /// Makes this a sidebar list, one column without a header, and returns the scroll view around it.
    func makeSourceListScrollView() -> NSScrollView {
        let column = NSTableColumn()
        column.resizingMask = .autoresizingMask
        addTableColumn(column)
        headerView = nil
        style = .sourceList
        columnAutoresizingStyle = .uniformColumnAutoresizingStyle

        let scroll = NSScrollView()
        scroll.documentView = self
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false
        return scroll
    }
}
