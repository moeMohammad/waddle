#if DEBUG
using System.IO.Pipes;
using Windows.Foundation;

namespace Waddle;

/// <summary>
/// Lets a test script feed pointer input to the current tab, without taking over the real mouse.
/// It exists only in Debug builds and only runs when WADDLE_TEST_PIPE is set, so it isn't in the
/// Release build that gets installed. Each line sent to the pipe is one command, with positions as
/// fractions of a page:
///   drag PAGE X0 Y0 X1 Y1
///   click PAGE X Y
///   move PAGE X Y
/// </summary>
internal static class TestDriver
{
    private const int DragSteps = 12;
    private const double Pressure = 0.5;

    public static void Start(MainWindow window)
    {
        var name = Environment.GetEnvironmentVariable("WADDLE_TEST_PIPE");
        if (string.IsNullOrEmpty(name)) return;
        var thread = new Thread(() => Serve(name, window)) { IsBackground = true };
        thread.Start();
    }

    private static void Serve(string name, MainWindow window)
    {
        while (true) {
            try {
                using var pipe = new NamedPipeServerStream(name);
                pipe.WaitForConnection();
                var reader = new StreamReader(pipe);
                var writer = new StreamWriter(pipe) { AutoFlush = true };
                while (reader.ReadLine() is { } line) {
                    var done = new TaskCompletionSource<string>();
                    window.DispatcherQueue.TryEnqueue(() => {
                        try {
                            Run(window.ActiveView, line);
                            done.SetResult("ok");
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

    private static void Run(DocumentView? view, string line)
    {
        if (view == null) throw new InvalidOperationException("no document");
        var parts = line.Split(' ');
        var page = int.Parse(parts[1]);
        double Number(int i) => double.Parse(parts[i], System.Globalization.CultureInfo.InvariantCulture);

        switch (parts[0]) {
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
        default:
            throw new InvalidOperationException("unknown command");
        }
    }
}
#endif
