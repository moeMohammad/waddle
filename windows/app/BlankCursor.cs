using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Input;
using WinRT;

namespace Waddle;

/// <summary>
/// A cursor that shows nothing. WinUI has none of its own, sets the cursor again after Win32's ShowCursor, and
/// shows the last one instead of a disposed one.
/// </summary>
internal static unsafe partial class BlankCursor
{
    private const int Size = 32;
    private const int FirstMethodAfterInspectable = 6;
    private static readonly Guid s_staticsInterop = new("ac6f5065-90c4-46ce-beb7-05e138e54117");   // IInputCursorStaticsInterop
    private static IntPtr s_cursor;   // never freed: the InputCursors made from it may still be in use

    [LibraryImport("user32.dll")]
    private static partial IntPtr CreateCursor(IntPtr instance, int x, int y, int width, int height, byte* and, byte* xor);

    [LibraryImport("user32.dll")]
    private static partial IntPtr SetCursor(IntPtr cursor);

    [LibraryImport("user32.dll")]
    private static partial int GetCursorPos(long* at);

    [LibraryImport("user32.dll")]
    private static partial IntPtr WindowFromPoint(long at);

    [LibraryImport("user32.dll")]
    private static partial IntPtr GetAncestor(IntPtr window, uint which);

    /// <summary>Hides the cursor at once, if the mouse is over this window. Call it after setting the element's cursor.</summary>
    public static void ShowNow(WindowId window)
    {
        const uint root = 2;
        long at;   // a POINT, which these functions take in one register
        if (s_cursor == 0 || GetCursorPos(&at) == 0) return;
        if (GetAncestor(WindowFromPoint(at), root) == Win32Interop.GetWindowFromWindowId(window)) _ = SetCursor(s_cursor);
    }

    /// <summary>UI thread only. Null if Windows refuses, and then the cursor just stays.</summary>
    public static InputCursor? Create()
    {
        if (s_cursor == 0) {
            const int bytes = Size * Size / 8;
            var keep = stackalloc byte[bytes];   // what is below stays
            var invert = stackalloc byte[bytes];
            new Span<byte>(keep, bytes).Fill(0xFF);
            new Span<byte>(invert, bytes).Clear();
            s_cursor = CreateCursor(0, 0, 0, Size, Size, keep, invert);
            if (s_cursor == 0) return null;
        }
        using var factory = ActivationFactory.Get("Microsoft.UI.Input.InputCursor", s_staticsInterop);
        var self = factory.ThisPtr;
        IntPtr result;
        var create = (delegate* unmanaged[Stdcall]<IntPtr, IntPtr, IntPtr*, int>)(*(void***)self)[FirstMethodAfterInspectable];
        if (create(self, s_cursor, &result) < 0 || result == 0) return null;
        try {
            return InputCursor.FromAbi(result);
        } finally {
            Marshal.Release(result);
        }
    }
}
