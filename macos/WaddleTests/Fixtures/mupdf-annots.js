// Made mupdf-annots.pdf, one page with the annotations the Linux and Windows apps create:
//   mutool run mupdf-annots.js mupdf-annots.pdf      (mutool 1.25.1)
// Coordinates are MuPDF's: the origin is at the top left of the page.
var pdf = new PDFDocument();
var font = pdf.addSimpleFont(new Font("Helvetica"), "Latin");
pdf.insertPage(-1, pdf.addPage([0, 0, 612, 792], 0, { Font: { F1: font } },
                               "BT /F1 18 Tf 72 700 Td (Annotated by MuPDF) Tj ET"));
var page = pdf.loadPage(0);

var highlight = page.createAnnotation("Highlight");
highlight.setQuadPoints([[72, 74, 160, 74, 72, 98, 160, 98]]);
highlight.setColor([1, 0.92, 0.23]);

var note = page.createAnnotation("Text");       // MuPDF adds a Popup of its own
note.setRect([400, 80, 420, 100]);
note.setContents("A note");
note.setColor([1, 0.84, 0.31]);

var text = page.createAnnotation("FreeText");
text.setRect([72, 500, 272, 540]);
text.setContents("A text box");
text.setDefaultAppearance("Helv", 12, [0, 0, 1]);

var ink = page.createAnnotation("Ink");
ink.setBorderWidth(2);
ink.setInkList([[[100, 400], [200, 300], [300, 400]]]);
ink.setColor([0.9, 0.22, 0.21]);

page.update();
pdf.save(scriptArgs[0], "garbage");
