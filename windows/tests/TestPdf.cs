using System.Globalization;
using System.Security.Cryptography;
using System.Text;

namespace Waddle.Tests;

/// <summary>
/// Writes small PDFs by hand, so the tests need no fixtures and never touch the user's documents.
/// Pages from <see cref="Create"/> have a red square at <see cref="SquareX"/>, <see cref="SquareY"/> (from the bottom left).
/// </summary>
internal static class TestPdf
{
    public const int SquareX = 50;
    public const int SquareY = 60;
    public const int SquareSize = 100;

    private static readonly byte[] s_passwordPad = Convert.FromHexString(
        "28BF4E5E4E758A4164004E56FFFA01082E2E00B6D0683E802F0CA9FE6453697A");

    public static byte[] Create((int Width, int Height)[] pages, string? userPassword = null)
    {
        var writer = new Writer(userPassword);
        var kids = string.Join(' ', pages.Select((_, i) => $"{3 + i * 2} 0 R"));

        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R >>");
        writer.Add(2, $"<< /Type /Pages /Kids [{kids}] /Count {pages.Length} >>");
        for (var i = 0; i < pages.Length; ++i) {
            var page = 3 + i * 2;
            var (width, height) = pages[i];
            writer.Add(page, $"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {width} {height}] " +
                             $"/Contents {page + 1} 0 R /Resources << >> >>");
            writer.AddStream(page + 1, $"1 0 0 rg {SquareX} {SquareY} {SquareSize} {SquareSize} re f");
        }
        return writer.Finish(3 + pages.Length * 2);
    }

    public const int TextX = 72;
    private const int PageHeight = 792;
    private const int FirstLineBaseline = 700;
    private const int LineSpacing = 30;
    private const int FontSize = 18;

    /// <summary>The middle of a text line, in page space (origin at the top left).</summary>
    public static float LineY(int line) => PageHeight - FirstLineBaseline + line * LineSpacing - FontSize / 3f;

    /// <summary>Letter pages with one array of text lines each.</summary>
    public static byte[] CreateWithText(params string[][] pages)
    {
        var writer = new Writer(null);
        var kids = string.Join(' ', pages.Select((_, i) => $"{4 + i * 2} 0 R"));
        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R >>");
        writer.Add(2, $"<< /Type /Pages /Kids [{kids}] /Count {pages.Length} >>");
        writer.Add(3, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
        for (var i = 0; i < pages.Length; ++i) {
            var page = 4 + i * 2;
            writer.Add(page, $"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 {PageHeight}] " +
                             $"/Contents {page + 1} 0 R /Resources << /Font << /F1 3 0 R >> >> >>");
            var content = new StringBuilder();
            for (var line = 0; line < pages[i].Length; ++line)
                content.Append($"BT /F1 {FontSize} Tf {TextX} {FirstLineBaseline - line * LineSpacing} Td ({pages[i][line]}) Tj ET\n");
            writer.AddStream(page + 1, content.ToString());
        }
        return writer.Finish(4 + pages.Length * 2);
    }

    /// <summary>One empty page and a form marked as signed. The signature itself is missing, which Waddle never checks.</summary>
    public static byte[] CreateSigned()
    {
        var writer = new Writer(null);
        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R /AcroForm << /SigFlags 3 /Fields [] >> >>");
        writer.Add(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
        writer.Add(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << >> >>");
        return writer.Finish(4);
    }

    /// <summary>The start of a PDF that is still being written: a page, but no catalog yet. MuPDF opens it with 0 pages.</summary>
    public static byte[] CreateUnfinished() => Encoding.ASCII.GetBytes(
        "%PDF-1.4\n3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << >> >>\nendobj\n");

    /// <summary>Two pages, with a web link and a page link on the first, and a two-level outline.</summary>
    public static byte[] CreateWithLinks()
    {
        var writer = new Writer(null);
        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R /Outlines 7 0 R >>");
        writer.Add(2, "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>");
        writer.Add(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << >> /Annots [5 0 R 6 0 R] >>");
        writer.Add(4, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << >> >>");
        writer.Add(5, "<< /Type /Annot /Subtype /Link /Rect [50 30 250 50] /Border [0 0 0] " +
                      "/A << /S /URI /URI (https://example.com/page) >> >>");
        writer.Add(6, "<< /Type /Annot /Subtype /Link /Rect [50 100 250 120] /Border [0 0 0] /Dest [4 0 R /Fit] >>");
        writer.Add(7, "<< /Type /Outlines /First 8 0 R /Last 8 0 R /Count 2 >>");
        writer.Add(8, "<< /Title (Chapter \\\"One\\\") /Parent 7 0 R /First 9 0 R /Last 9 0 R /Count 1 /Dest [3 0 R /Fit] >>");
        writer.Add(9, "<< /Title (Section) /Parent 8 0 R /Dest [4 0 R /Fit] >>");
        return writer.Finish(10);
    }

    /// <summary>One empty page and an outline where every entry has one child, <paramref name="depth"/> levels deep.</summary>
    public static byte[] CreateWithDeepOutline(int depth)
    {
        var writer = new Writer(null);
        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R /Outlines 4 0 R >>");
        writer.Add(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
        writer.Add(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << >> >>");
        writer.Add(4, "<< /Type /Outlines /First 5 0 R /Last 5 0 R /Count 1 >>");
        for (var level = 0; level < depth; ++level) {
            var number = 5 + level;
            var child = level + 1 < depth ? $"/First {number + 1} 0 R /Last {number + 1} 0 R /Count 1 " : "";
            writer.Add(number, $"<< /Title (Level {level}) /Parent {number - 1} 0 R {child}/Dest [3 0 R /Fit] >>");
        }
        return writer.Finish(5 + depth);
    }

    /// <summary>Two empty pages.</summary>
    /// <param name="labels">The page label tree, which is object 5.</param>
    public static byte[] CreateWithPageLabels(string labels)
    {
        var writer = new Writer(null);
        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R /PageLabels 5 0 R >>");
        writer.Add(2, "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>");
        writer.Add(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << >> >>");
        writer.Add(4, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << >> >>");
        writer.Add(5, labels);
        return writer.Finish(6);
    }

    /// <summary>One empty page with a text box, as another program might write it.</summary>
    /// <param name="appearance">Its /DA string: font, size and colour.</param>
    public static byte[] CreateWithTextBox(string appearance)
    {
        var writer = new Writer(null);
        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R >>");
        writer.Add(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
        writer.Add(3, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << >> /Annots [4 0 R] >>");
        writer.Add(4, $"<< /Type /Annot /Subtype /FreeText /Rect [100 600 300 640] /Contents (Boxed) /DA ({appearance}) >>");
        return writer.Finish(5);
    }

    /// <summary>One page that draws <paramref name="content"/>, with a standard font as /F.</summary>
    public static byte[] CreateWithContent(string content, string mediaBox = "0 0 600 800", string font = "Helvetica")
    {
        var writer = new Writer(null);
        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R >>");
        writer.Add(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
        writer.Add(3, $"<< /Type /Page /Parent 2 0 R /MediaBox [{mediaBox}] /Contents 4 0 R " +
                      $"/Resources << /Font << /F << /Type /Font /Subtype /Type1 /BaseFont /{font} >> >> >> >>");
        writer.AddStream(4, content);
        return writer.Finish(5);
    }

    /// <summary>A scanned page: one gray picture that fills it, and no text.</summary>
    public static byte[] CreateScan(byte[] gray, int width, int height, int pageWidth, int pageHeight)
    {
        var writer = new Writer(null);
        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R >>");
        writer.Add(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
        writer.Add(3, $"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {pageWidth} {pageHeight}] /Contents 4 0 R " +
                      "/Resources << /XObject << /Scan 5 0 R >> >> >>");
        writer.AddStream(4, $"q {pageWidth} 0 0 {pageHeight} 0 0 cm /Scan Do Q");
        writer.AddStream(5, Convert.ToHexString(gray) + ">", $"/Type /XObject /Subtype /Image /Width {width} /Height {height} " +
                                                              "/ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /ASCIIHexDecode ");
        return writer.Finish(6);
    }

    /// <summary>One empty page, turned by <paramref name="rotate"/> degrees, with an annotation such as a text box.</summary>
    public static byte[] CreateWithAnnotation(string annotation, int rotate = 0)
    {
        var writer = new Writer(null);
        writer.Add(1, "<< /Type /Catalog /Pages 2 0 R >>");
        writer.Add(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
        writer.Add(3, $"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Rotate {rotate} /Resources << >> /Annots [4 0 R] >>");
        writer.Add(4, annotation);
        return writer.Finish(5);
    }

    private sealed class Writer
    {
        private readonly MemoryStream _out = new();
        private readonly SortedDictionary<int, long> _offsets = [];
        private readonly byte[]? _key;
        private readonly byte[] _owner = new byte[32];
        private readonly byte[] _user = new byte[32];
        private readonly byte[] _id = Encoding.ASCII.GetBytes("waddletestid0000");
        private const int Permissions = -4;

        public Writer(string? password)
        {
            Write("%PDF-1.4\n");
            if (password == null) return;

            // The Standard security handler, revision 2 (40-bit RC4), from the PDF spec.
            var padded = Pad(password);
            _owner = Rc4(MD5.HashData(padded)[..5], padded);
            var input = new List<byte>(padded);
            input.AddRange(_owner);
            input.AddRange(BitConverter.GetBytes(Permissions));
            input.AddRange(_id);
            _key = MD5.HashData(input.ToArray())[..5];
            _user = Rc4(_key, s_passwordPad);
        }

        public void Add(int number, string body)
        {
            _offsets[number] = _out.Position;
            Write($"{number} 0 obj\n{body}\nendobj\n");
        }

        public void AddStream(int number, string content, string keys = "")
        {
            var bytes = Encrypt(number, Encoding.ASCII.GetBytes(content));
            _offsets[number] = _out.Position;
            Write($"{number} 0 obj\n<< {keys}/Length {bytes.Length} >>\nstream\n");
            _out.Write(bytes);
            Write("\nendstream\nendobj\n");
        }

        private byte[] Encrypt(int number, byte[] data)
        {
            if (_key == null) return data;
            byte[] suffix = [(byte)number, (byte)(number >> 8), (byte)(number >> 16), 0, 0];
            return Rc4(MD5.HashData([.. _key, .. suffix])[..10], data);
        }

        /// <param name="size">One more than the highest object number.</param>
        public byte[] Finish(int size)
        {
            string? encrypt = null;
            if (_key != null) {
                encrypt = $"{size} 0 R";
                Add(size, "<< /Filter /Standard /V 1 /R 2 " +
                          $"/O <{Convert.ToHexString(_owner)}> /U <{Convert.ToHexString(_user)}> " +
                          $"/P {Permissions.ToString(CultureInfo.InvariantCulture)} >>");
                ++size;
            }

            var xref = _out.Position;
            Write($"xref\n0 {size}\n0000000000 65535 f \n");
            for (var i = 1; i < size; ++i)
                Write(_offsets.TryGetValue(i, out var offset) ? $"{offset:D10} 00000 n \n" : "0000000000 00000 f \n");

            var trailer = new StringBuilder($"<< /Size {size} /Root 1 0 R /ID [<{Convert.ToHexString(_id)}> <{Convert.ToHexString(_id)}>]");
            if (encrypt != null) trailer.Append($" /Encrypt {encrypt}");
            trailer.Append(" >>");
            Write($"trailer\n{trailer}\nstartxref\n{xref}\n%%EOF\n");
            return _out.ToArray();
        }

        private void Write(string text) => _out.Write(Encoding.ASCII.GetBytes(text));

        private static byte[] Pad(string password)
        {
            var bytes = Encoding.ASCII.GetBytes(password);
            return [.. bytes.Concat(s_passwordPad).Take(32)];
        }
    }

    private static byte[] Rc4(byte[] key, byte[] data)
    {
        var state = Enumerable.Range(0, 256).Select(i => (byte)i).ToArray();
        for (int i = 0, j = 0; i < 256; ++i) {
            j = (j + state[i] + key[i % key.Length]) & 255;
            (state[i], state[j]) = (state[j], state[i]);
        }
        var output = new byte[data.Length];
        for (int k = 0, i = 0, j = 0; k < data.Length; ++k) {
            i = (i + 1) & 255;
            j = (j + state[i]) & 255;
            (state[i], state[j]) = (state[j], state[i]);
            output[k] = (byte)(data[k] ^ state[(state[i] + state[j]) & 255]);
        }
        return output;
    }
}

/// <summary>A folder of test files that disappears after the test.</summary>
internal sealed class TempFolder : IDisposable
{
    public string Path { get; } = Directory.CreateTempSubdirectory("waddle-test-").FullName;

    public string Write(string name, byte[] contents)
    {
        var path = System.IO.Path.Combine(Path, name);
        File.WriteAllBytes(path, contents);
        return path;
    }

    public void Dispose() => Directory.Delete(Path, recursive: true);
}
