#if DEBUG
using System.IO.Pipes;
using System.Runtime.InteropServices;
using Microsoft.UI.Xaml.Input;
using Windows.Foundation;

namespace Waddle;

/// <summary>
/// Lets a test script feed pointer input to the newest window's current tab, without taking over the real mouse.
/// It exists only in Debug builds and only runs when WADDLE_TEST_PIPE is set, so it isn't in the
/// Release build that gets installed. Each line sent to the pipe is one command, with positions as
/// fractions of a page:
///   drag PAGE X0 Y0 X1 Y1
///   press PAGE X Y       the start of a drag, to look at it halfway: then move, then release PAGE X Y
///   right PAGE X Y       opens the context menu there
///   tool PAGE NAME       picks a tool, such as Pen
///   zoom PAGE FACTOR     dark PAGE 1|0    rotate PAGE DEGREES    undo PAGE    redo PAGE
///   idle PAGE            replies with idle, or with busy while a page image is being rendered or drawn
///   visible PAGE         replies with the part of the page that is in view: X0 Y0 X1 Y1
///   draws PAGE           replies with how often the pages were drawn and the largest part of the ink canvas drawn at
///                        once, and starts again at 0
///   then PAGE FILE COMMAND...   runs that command, then saves what the view shows at once, before anything new has rendered
///   save PAGE FILE       saves what the view shows
///   click PAGE X Y
///   move PAGE X Y
///   glide PAGE DIPS      starts a smooth scroll
///   frames PAGE          replies with the longest frame while gliding, in milliseconds
///   present PAGE         steps a presentation to that page
///   print PAGE           opens the print dialog
///   ctrl PAGE 1          holds Ctrl for this thread only (0 lets go), for key messages posted to the window
///   state PAGE           replies with the focus, the tool, any text being typed, and the page's annotations
/// </summary>
internal static class TestDriver
{
    private const int DragSteps = 12;
    private const double Pressure = 0.5;
    private const int ControlKey = 0x11;
    private const byte KeyIsDown = 0x80;

    [DllImport("user32.dll")] private static extern bool GetKeyboardState(byte[] keys);
    [DllImport("user32.dll")] private static extern bool SetKeyboardState(byte[] keys);

    public static void Start(App app)
    {
        var name = Environment.GetEnvironmentVariable("WADDLE_TEST_PIPE");
        if (string.IsNullOrEmpty(name)) return;
        var thread = new Thread(() => Serve(name, app)) { IsBackground = true };
        thread.Start();
    }

    private static void Serve(string name, App app)
    {
        while (true) {
            try {
                using var pipe = new NamedPipeServerStream(name);
                pipe.WaitForConnection();
                var reader = new StreamReader(pipe);
                var writer = new StreamWriter(pipe) { AutoFlush = true };
                while (reader.ReadLine() is { } line) {
                    var done = new TaskCompletionSource<string>();
                    app.Dispatcher.TryEnqueue(() => {
                        try {
                            done.SetResult(Run(app.NewestWindow!, line));
                        } catch (Exception e) {
                            done.SetResult("error: " + e.Message);
                        }
                    });
                    writer.WriteLine(done.Task.Result);
                }
            } catch (IOException) {
                // The script went away. Wait for the next one.
            }
        }
    }

    private static string Run(MainWindow window, string line)
    {
        var view = window.ActiveView ?? throw new InvalidOperationException("no document");
        var parts = line.Split(' ');
        var page = int.Parse(parts[1]);
        double Number(int i) => double.Parse(parts[i], System.Globalization.CultureInfo.InvariantCulture);

        switch (parts[0]) {
        case "then":
            var reply = Run(window, string.Join(' ', parts[3..]));
            _ = view.TestCaptureAsync(parts[2]);
            return reply;
        case "save":
            _ = view.TestCaptureAsync(parts[2]);
            break;
        case "tool":
            window.TestTool(Enum.Parse<ToolMode>(parts[2]));
            break;
        case "zoom":
            view.TestZoom(Number(2));
            break;
        case "dark":
            view.SetDarkPages(Number(2) != 0);
            break;
        case "rotate":
            view.Rotate(int.Parse(parts[2]));
            break;
        case "undo":
            window.TestUndo(redo: false);
            break;
        case "redo":
            window.TestUndo(redo: true);
            break;
        case "idle":
            return view.TestIsIdle ? "idle" : "busy";
        case "visible":
            return view.TestVisiblePart(page);
        case "draws":
            var draws = $"pages={view.TestPageDraws} ink={view.TestLargestInkShare:F4}";
            (view.TestPageDraws, view.TestLargestInkShare) = (0, 0);
            return draws;
        case "press":
            view.Press(view.ViewPosition(page, Number(2), Number(3)), false, Pressure);
            break;
        case "release":
            view.Release(view.ViewPosition(page, Number(2), Number(3)));
            break;
        case "right":
            view.ShowContextMenu(view.ViewPosition(page, Number(2), Number(3)));
            break;
        case "click": {
            var at = view.ViewPosition(page, Number(2), Number(3));
            view.Press(at, false, Pressure);
            view.Release(at);
            break;
        }
        case "move":
            view.Move(view.ViewPosition(page, Number(2), Number(3)), Pressure);
            break;
        case "drag": {
            var from = view.ViewPosition(page, Number(2), Number(3));
            var to = view.ViewPosition(page, Number(4), Number(5));
            view.Press(from, false, Pressure);
            for (var i = 1; i <= DragSteps; ++i)
                view.Move(new Point(from.X + (to.X - from.X) * i / DragSteps, from.Y + (to.Y - from.Y) * i / DragSteps), Pressure);
            view.Release(to);
            break;
        }
        case "glide":
            view.TestGlide(Number(2));
            break;
        case "frames":
            var longest = view.LongestGlideFrameSeconds * 1000;
            view.LongestGlideFrameSeconds = 0;
            return $"{longest:F1} gliding={view.IsGliding}";
        case "ctrl": {
            var keys = new byte[256];
            GetKeyboardState(keys);
            keys[ControlKey] = Number(2) != 0 ? KeyIsDown : (byte)0;
            SetKeyboardState(keys);
            break;
        }
        case "state": {
            var focused = FocusManager.GetFocusedElement(view.XamlRoot)?.GetType().Name ?? "nothing";
            var annotations = view.Document.GetAnnotations(page, withText: true);
            var typed = view.TestEditorText?.Replace('\r', '/');   // a reply must stay on one line
            return $"focus={focused} tool={view.Tool} editing={view.IsEditingTextBox} typed='{typed}' " +
                   $"annotations={annotations.Length} last='{annotations.LastOrDefault()?.Contents.Replace('\r', '/').Replace('\n', '/')}'";
        }
        case "print":
            view.DispatcherQueue.TryEnqueue(() => window.TestPrint());
            break;
        case "present":
            PresentationView.Active?.TestGoTo(page);
            break;
        default:
            throw new InvalidOperationException("unknown command");
        }
        return "ok";
    }
}
#endif
