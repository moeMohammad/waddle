import AppKit

enum ToolMode: Int, CaseIterable {
    case select, highlight, underline, strikeOut, note, textBox, pen, eraser

    var title: String {
        switch self {
        case .select: "Select"
        case .highlight: "Highlight"
        case .underline: "Underline"
        case .strikeOut: "Strike-out"
        case .note: "Note"
        case .textBox: "Text Box"
        case .pen: "Pen"
        case .eraser: "Eraser"
        }
    }

    var symbolName: String {
        switch self {
        case .select: "cursorarrow"
        case .highlight: "highlighter"
        case .underline: "underline"
        case .strikeOut: "strikethrough"
        case .note: "note.text"
        case .textBox: "textformat"
        case .pen: "pencil.tip"
        case .eraser: "eraser"
        }
    }

    /// The single-letter shortcut, active while the PDF view has focus.
    var key: String {
        switch self {
        case .select: "s"
        case .highlight: "h"
        case .underline: "u"
        case .strikeOut: "k"
        case .note: "n"
        case .textBox: "t"
        case .pen: "p"
        case .eraser: "e"
        }
    }

    static func forKey(_ key: String) -> ToolMode? { allCases.first { $0.key == key } }

    /// Tools that create or remove annotations, disabled when the PDF forbids commenting.
    var editsAnnotations: Bool { self != .select }

    var isTextMarkup: Bool { self == .highlight || self == .underline || self == .strikeOut }

    var hasColor: Bool { self != .select && self != .eraser }

    var image: NSImage {
        NSImage(systemSymbolName: symbolName, accessibilityDescription: title)
            ?? NSImage(size: NSSize(width: 16, height: 16))
    }
}
