import AppKit
import PDFKit

/// Custom print settings stored in `NSPrintInfo`'s dictionary so both `PrintAccessoryViewController`
/// and `PrintView` stay in sync during live preview updates.
struct PrintOptions: Equatable {
    enum ScalingMode: Int {
        case scale = 0
        case scaleToFit = 1
        case scaleToFill = 2
    }

    var autoRotate: Bool = true
    var scalingMode: ScalingMode = .scaleToFit
    var scalePercent: Double = 100
    var showAnnotations: Bool = true
    var copiesPerPage: Int = 1

    static let allowedCopiesPerPage = [1, 2, 4, 6, 9, 16]

    enum Key {
        static let autoRotate = NSPrintInfo.AttributeKey("WaddlePrintAutoRotate")
        static let scalingMode = NSPrintInfo.AttributeKey("WaddlePrintScalingMode")
        static let scalePercent = NSPrintInfo.AttributeKey("WaddlePrintScalePercent")
        static let showAnnotations = NSPrintInfo.AttributeKey("WaddlePrintShowAnnotations")
        static let copiesPerPage = NSPrintInfo.AttributeKey("WaddlePrintCopiesPerPage")
    }

    static func read(from info: NSPrintInfo) -> PrintOptions {
        let dict = info.dictionary()
        var opts = PrintOptions()
        if let v = dict[Key.autoRotate] as? Bool { opts.autoRotate = v }
        if let raw = dict[Key.scalingMode] as? Int, let mode = ScalingMode(rawValue: raw) { opts.scalingMode = mode }
        if let pct = dict[Key.scalePercent] as? Double, pct > 0 { opts.scalePercent = pct }
        if let v = dict[Key.showAnnotations] as? Bool { opts.showAnnotations = v }
        if let c = dict[Key.copiesPerPage] as? Int, allowedCopiesPerPage.contains(c) { opts.copiesPerPage = c }
        return opts
    }

    func write(to info: NSPrintInfo) {
        let dict = info.dictionary()
        dict[Key.autoRotate] = autoRotate
        dict[Key.scalingMode] = scalingMode.rawValue
        dict[Key.scalePercent] = scalePercent
        dict[Key.showAnnotations] = showAnnotations
        dict[Key.copiesPerPage] = copiesPerPage
    }

    /// Visual size of a PDF page in points after its own `/Rotate` attribute.
    static func visualPageSize(of page: PDFPage) -> CGSize {
        let box = page.bounds(for: .cropBox)
        let rot90 = ((page.rotation % 180) + 180) % 180 == 90
        return rot90 ? CGSize(width: box.height, height: box.width) : box.size
    }

    /// Grid dimensions (columns, rows) for tiling N copies of one page onto a sheet.
    static func copiesGrid(count: Int, landscapeArea: Bool) -> (cols: Int, rows: Int) {
        switch count {
        case 2: return landscapeArea ? (2, 1) : (1, 2)
        case 4: return (2, 2)
        case 6: return landscapeArea ? (3, 2) : (2, 3)
        case 9: return (3, 3)
        case 16: return (4, 4)
        default: return (1, 1)
        }
    }

    /// Printable rectangle on the sheet for the active scaling mode.
    static func destinationArea(for info: NSPrintInfo, fillPaper: Bool) -> CGRect {
        let paper = CGRect(origin: .zero, size: info.paperSize)
        guard !fillPaper else { return paper }
        let imageable = info.imageablePageBounds
        guard imageable.width > 1, imageable.height > 1 else { return paper }
        let clamped = imageable.intersection(paper)
        return clamped.isEmpty ? paper : clamped
    }

    /// Computes the percentage that Scale to Fit / Fill Entire Paper would use for a given page.
    static func effectiveScalePercent(for page: PDFPage, info: NSPrintInfo, options: PrintOptions) -> Double {
        let src = visualPageSize(of: page)
        guard src.width > 0, src.height > 0 else { return 100 }
        let area = destinationArea(for: info, fillPaper: options.scalingMode == .scaleToFill)
        let (cols, rows) = copiesGrid(count: options.copiesPerPage, landscapeArea: area.width >= area.height)
        let cellW = area.width / CGFloat(cols)
        let cellH = area.height / CGFloat(rows)
        let turn = options.autoRotate && src.width != src.height && (src.width > src.height) != (cellW > cellH)
        let shownW = turn ? src.height : src.width
        let shownH = turn ? src.width : src.height
        let scale = options.scalingMode == .scaleToFill
            ? max(cellW / shownW, cellH / shownH)
            : min(cellW / shownW, cellH / shownH)
        return max(1, Double(scale * 100))
    }
}

/// Vector PDF print view that reads paper size, orientation and `PrintOptions` live from the active
/// `NSPrintOperation`, so changes in the print sheet update the preview immediately.
final class PrintView: NSView {
    private let pdf: PDFDocument
    private let fallbackInfo: NSPrintInfo
    private let jobTitleText: String
    private var sheetSize: CGSize

    init(document: PDFDocument, printInfo: NSPrintInfo, jobTitle: String) {
        self.pdf = document
        self.fallbackInfo = printInfo
        self.jobTitleText = jobTitle
        let size = Self.validSize(printInfo.paperSize)
        self.sheetSize = size
        super.init(frame: NSRect(x: 0, y: 0, width: size.width, height: size.height * CGFloat(max(1, document.pageCount))))
    }

    required init?(coder: NSCoder) { fatalError() }

    override var isFlipped: Bool { false }
    override var printJobTitle: String { jobTitleText }

    private var activePrintInfo: NSPrintInfo {
        NSPrintOperation.current?.printInfo ?? fallbackInfo
    }

    private static func validSize(_ size: CGSize) -> CGSize {
        CGSize(width: max(1, size.width), height: max(1, size.height))
    }

    override func knowsPageRange(_ range: NSRangePointer) -> Bool {
        sheetSize = Self.validSize(activePrintInfo.paperSize)
        let count = max(1, pdf.pageCount)
        frame = NSRect(x: 0, y: 0, width: sheetSize.width, height: sheetSize.height * CGFloat(count))
        range.pointee = NSRange(location: 1, length: pdf.pageCount)
        return true
    }

    override func rectForPage(_ page: Int) -> NSRect {
        let size = Self.validSize(activePrintInfo.paperSize)
        if size != sheetSize {
            sheetSize = size
            frame = NSRect(x: 0, y: 0, width: size.width, height: size.height * CGFloat(max(1, pdf.pageCount)))
        }
        return NSRect(x: 0, y: CGFloat(page - 1) * sheetSize.height, width: sheetSize.width, height: sheetSize.height)
    }

    override func draw(_ dirtyRect: NSRect) {
        guard pdf.pageCount > 0, sheetSize.height > 0,
              let ctx = NSGraphicsContext.current?.cgContext else { return }

        let index = max(0, min(pdf.pageCount - 1, Int(floor(dirtyRect.midY / sheetSize.height))))
        guard let page = pdf.page(at: index) else { return }

        let info = activePrintInfo
        let options = PrintOptions.read(from: info)
        let src = PrintOptions.visualPageSize(of: page)
        guard src.width > 0, src.height > 0 else { return }

        let sheetOriginY = CGFloat(index) * sheetSize.height
        let destArea = PrintOptions.destinationArea(for: info, fillPaper: options.scalingMode == .scaleToFill)
        let (cols, rows) = PrintOptions.copiesGrid(count: options.copiesPerPage,
                                                   landscapeArea: destArea.width >= destArea.height)
        let cellW = destArea.width / CGFloat(cols)
        let cellH = destArea.height / CGFloat(rows)

        let turn = options.autoRotate
            && src.width != src.height
            && (src.width > src.height) != (cellW > cellH)
        let shownW = turn ? src.height : src.width
        let shownH = turn ? src.width : src.height

        let scale: CGFloat
        switch options.scalingMode {
        case .scale:
            scale = max(0.01, CGFloat(options.scalePercent / 100.0))
        case .scaleToFit:
            scale = min(cellW / shownW, cellH / shownH)
        case .scaleToFill:
            scale = max(cellW / shownW, cellH / shownH)
        }

        let prevAnnotations = page.displaysAnnotations
        if prevAnnotations != options.showAnnotations {
            page.displaysAnnotations = options.showAnnotations
        }
        defer {
            if prevAnnotations != options.showAnnotations {
                page.displaysAnnotations = prevAnnotations
            }
        }

        for row in 0..<rows {
            for col in 0..<cols {
                let cell = CGRect(
                    x: destArea.minX + CGFloat(col) * cellW,
                    y: sheetOriginY + destArea.minY + CGFloat(row) * cellH,
                    width: cellW,
                    height: cellH
                )
                ctx.saveGState()
                ctx.clip(to: cell)
                ctx.translateBy(x: cell.midX, y: cell.midY)
                ctx.scaleBy(x: scale, y: scale)
                if turn { ctx.rotate(by: .pi / 2) }
                ctx.translateBy(x: -src.width / 2, y: -src.height / 2)
                page.draw(with: .cropBox, to: ctx)
                ctx.restoreGState()
            }
        }
    }
}
