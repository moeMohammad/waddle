using System.Globalization;
using System.Security.Cryptography;
using System.Text;

namespace Waddle.Tests;

/// <summary>
/// Writes small PDFs by hand, so the tests need no fixtures and never touch the user's documents.
/// Every page has a red square at <see cref="SquareX"/>, <see cref="SquareY"/> (from the bottom left).
/// </summary>
internal static class TestPdf
{
    public const int SquareX = 50;
    public const int SquareY = 60;
    public const int SquareSize = 100;

    private static readonly byte[] s_passwordPad = Convert.FromHexString(
        "28BF4E5E4E758A4164004E56FFFA01082E2E00B6D0683E802F0CA9FE6453697A");

    public static byte[] Create((int Width, int Height)[] pages, string? title = null, string? userPassword = null)
    {
        var writer = new Writer(userPassword);
        var objects = new List<string>();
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
        var info = 3 + pages.Length * 2;
        if (title != null) writer.Add(info, $"<< /Title {writer.EncodeString(info, title)} >>");
        return writer.Finish(info, title != null);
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

        public void AddStream(int number, string content)
        {
            var bytes = Encrypt(number, Encoding.ASCII.GetBytes(content));
            _offsets[number] = _out.Position;
            Write($"{number} 0 obj\n<< /Length {bytes.Length} >>\nstream\n");
            _out.Write(bytes);
            Write("\nendstream\nendobj\n");
        }

        public string EncodeString(int number, string text) =>
            $"<{Convert.ToHexString(Encrypt(number, Encoding.ASCII.GetBytes(text)))}>";

        private byte[] Encrypt(int number, byte[] data)
        {
            if (_key == null) return data;
            byte[] suffix = [(byte)number, (byte)(number >> 8), (byte)(number >> 16), 0, 0];
            return Rc4(MD5.HashData([.. _key, .. suffix])[..10], data);
        }

        public byte[] Finish(int infoNumber, bool hasInfo)
        {
            var size = infoNumber + 1;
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
            if (hasInfo) trailer.Append($" /Info {infoNumber} 0 R");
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
