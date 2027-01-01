using Microsoft.UI.Dispatching;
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

    public DispatcherQueue Dispatcher { get; } = DispatcherQueue.GetForCurrentThread();
    public static new App? Current { get; private set; }
    public static AppSettings Settings { get; } = AppSettings.Load(AppSettings.DefaultPath);

    public static void SaveSettings()
    {
        // It would undo what the user's main Waddle has saved since this copy started.
        if (Program.Independent && AppSettings.TestDirectory == null) return;
        try {
            Settings.Save(AppSettings.DefaultPath);
        } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
            // Not a dialog, because this also runs while tabs and windows close.
            Current?.NewestWindow?.ShowMessage($"Could not save the settings: {e.Message}");
        }
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        Current = this;
        OpenWindow(_files);
#if DEBUG
        TestDriver.Start(this);
#endif
        // By then the window can show a dialog, and its own files are ahead in the queue.
        ((FrameworkElement)_windows[0].Content).Loaded += (_, _) => Program.Ready.TrySetResult(this);
        // --new-window runs are for trying builds, so they only check when asked.
        if (!Program.Independent) _ = Updater.RunAutomaticChecksAsync();
    }

    private void OpenWindow(string[] files)
    {
        var window = new MainWindow(files);
        _windows.Add(window);
        window.Closed += (_, _) => _windows.Remove(window);
        window.Activate();
    }

    public int WindowCount => _windows.Count;

    /// <summary>True when closing this window ends the app, so it should save the session.</summary>
    public bool IsLastWindow => _windows.Count <= 1;

    /// <summary>False while a presentation, a full-screen window or a dialog is up, so an automatic update prompt waits.</summary>
    public bool CanPromptNow => !Dialogs.IsOpen && !_windows.Any(window => window.IsPresentingOrFullScreen);

    /// <summary>The newest window, which is where files from another launch go.</summary>
    public MainWindow? NewestWindow => _windows.Count > 0 ? _windows[^1] : null;

    /// <summary>
    /// What quitting would do, for every window: the unsaved-annotations prompts, then the session,
    /// with <paramref name="first"/>'s tabs first and its tab selected. False if the user cancelled,
    /// and then nothing is saved and no window closes.
    /// </summary>
    public async Task<bool> PrepareToQuitAsync(MainWindow first)
    {
        var windows = _windows.OrderBy(window => window == first ? 0 : 1).ToArray();
        foreach (var window in windows)
            if (!await window.ConfirmCloseAsync()) return false;
        foreach (var window in windows) window.StoreTabStates();
        first.StorePlacement();
        if (!Program.Independent) {
            Settings.Session = windows.SelectMany(window => window.SessionEntries()).ToList();
            Settings.SessionIndex = first.SelectedTabIndex;
        }
        SaveSettings();
        return true;
    }

    /// <summary>File → Quit: like closing every window, starting with this one.</summary>
    public async Task QuitAsync(MainWindow first)
    {
        if (await PrepareToQuitAsync(first)) QuitConfirmed();
    }

    /// <summary>Closes every window without asking. Call after <see cref="PrepareToQuitAsync"/>.</summary>
    public void QuitConfirmed()
    {
        foreach (var window in _windows.ToArray()) window.Close();
    }

    /// <summary>Runs on a thread-pool thread, because the launch comes from another process.</summary>
    public void OnFilesFromAnotherLaunch(string[] files) =>
        Dispatcher.TryEnqueue(() => {
            if (NewestWindow is not { } window) return;   // the last one has just closed
            if (files.Length > 0 && Settings.OpenInNewWindow) OpenWindow(files);
            else window.ReceiveFiles(files);
        });
}
