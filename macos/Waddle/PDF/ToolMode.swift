enum ToolMode: Int, CaseIterable {
    case hand, select, highlight, underline, strikeOut, note, textBox, pen, eraser

    var title: String {
        switch self {
        case .hand: "Hand"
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
        case .hand: "hand.raised"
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

    /// The single-letter shortcut, active unless a text field has focus. Empty when the tool has none.
    var key: String {
        switch self {
        case .hand: ""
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

    static func forKey(_ key: String) -> ToolMode? {
        guard !key.isEmpty else { return nil }
        return allCases.first { $0.key == key }
    }

    /// Tools that create or remove annotations, disabled when the PDF forbids commenting.
    var editsAnnotations: Bool { self != .hand && self != .select }

    var hasColor: Bool { self != .hand && self != .select && self != .eraser }
}
