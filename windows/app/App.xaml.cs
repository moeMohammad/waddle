using Microsoft.UI.Xaml;
using Waddle.Engine;

namespace Waddle;

public partial class App : Application
{
    private readonly string[] _files;
    private readonly List<MainWindow> _windows = [];

    public App(string[] files)
    {
        _files = files;
        InitializeComponent();
    }

    public static new App? Current { get; private set; }
    public static AppSettings Settings { get; } = AppSettings.Load(AppSettings.DefaultPath);

    public static void SaveSettings()
    {
        try {
            Settings.Save(AppSettings.DefaultPath);
        } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
            // Losing a remembered page isn't worth interrupting the user for.
        }
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        Current = this;
        OpenWindow(_files);
    }

    private void OpenWindow(string[] files)
    {
        var window = new MainWindow(files);
        _windows.Add(window);
        window.Closed += (_, _) => _windows.Remove(window);
        window.Activate();
    }

    /// <summary>True when closing this window ends the app, so it should save the session.</summary>
    public bool IsLastWindow => _windows.Count <= 1;

    /// <summary>Runs on a thread-pool thread, because the launch comes from another process.</summary>
    public void OnFilesFromAnotherLaunch(string[] files)
    {
        var main = _windows.FirstOrDefault();
        main?.DispatcherQueue.TryEnqueue(() => {
            if (files.Length > 0 && Settings.OpenInNewWindow) OpenWindow(files);
            else _windows[^1].ReceiveFiles(files);
        });
    }
}
