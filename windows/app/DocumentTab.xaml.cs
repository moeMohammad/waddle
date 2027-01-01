using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.Windows.Storage.Pickers;
using Waddle.Engine;

namespace Waddle;

/// <summary>
/// One tab: a document with its view, sidebar and search bar. This owns everything that happens
/// to the file itself: saving, the unsaved-changes prompts, and reloading when it changes on disk.
/// </summary>
public sealed partial class DocumentTab : UserControl, IDisposable
{
    private static readonly TimeSpan s_reloadDelay = TimeSpan.FromMilliseconds(400);   // the writer may still be busy
    private static readonly TimeSpan s_missingPoll = TimeSpan.FromSeconds(1);

    private readonly WindowId _window;
    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _reloadTimer;
    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _missingTimer;
    private FileSystemWatcher? _watcher;
    private string[]? _labels;
    private bool _signatureWarningShown;
    private Task<bool> _save = Task.FromResult(true);   // the last one, which may still be running
    private bool _reloading;
    private int _edits;                  // counts annotation changes, to spot those made during a save
    private static bool s_asking;        // a close prompt is open in some window

    public DocumentTab(PdfDocument document, PageBounds[] pages, bool isPdf, WindowId window)
    {
        _window = window;
        InitializeComponent();

        View = new DocumentView(document, pages, isPdf);
        ViewHost.Children.Add(View);
        View.StateChanged += OnViewStateChanged;
        View.AnnotationsChanged += OnAnnotationsChanged;

        Find.Attach(View);
        Find.Closed += () => View.Focus(FocusState.Programmatic);
        SidePanel.Attach(this);
        Splitter.CurrentWidth = () => SidePanel.Width;
        Splitter.Resized += ResizeSidebar;
        ApplySidebarWidth();

        _reloadTimer = DispatcherQueue.CreateTimer();
        _reloadTimer.Interval = s_reloadDelay;
        _reloadTimer.IsRepeating = false;
        _reloadTimer.Tick += (_, _) => _ = OnFileChangedAsync();
        // The watcher misses the file coming back if its folder was deleted too, so poll until then.
        _missingTimer = DispatcherQueue.CreateTimer();
        _missingTimer.Interval = s_missingPoll;
        _missingTimer.Tick += (_, _) => {
            if (!File.Exists(FilePath)) return;
            _missingTimer.Stop();
            _ = OnFileChangedAsync();
        };
        Watch();
        SizeChanged += (_, _) => ApplySidebarWidth();
    }

    /// <summary>The title, modified or undo state, page, zoom or view options changed. Fires during scrolling,
    /// so handlers must be cheap.</summary>
    public event Action? StateChanged;

    public event Action<string>? StatusMessage;

    public event Action? RecentFilesChanged;

    public DocumentView View { get; }
    internal PageBounds[] Pages => View.Pages;
    public string FilePath => View.Document.Path;
    public string DisplayName => Path.GetFileName(FilePath);
    public bool IsModified { get; private set; }
    public bool HasUnsavedWork => IsModified || View.IsEditingTextBox;
    // Cached, because the toolbar reads these on every page change while scrolling, and asking
    // the core would wait for the document lock.
    public bool CanUndo { get; private set; }
    public bool CanRedo { get; private set; }
    public bool SidebarVisible => SidePanel.Visibility == Visibility.Visible;
    public List<int> Bookmarks => App.Settings.FileStateFor(FilePath).Bookmarks;

    public string PageLabel(int page) => _labels != null && page < _labels.Length ? _labels[page] : (page + 1).ToString();

    public void SetLabels(string[]? labels)
    {
        _labels = labels;
        SidePanel.ReloadPages();
        SidePanel.ReloadBookmarks();
        OnViewStateChanged();
    }

    public int FindPage(string text) => PageLabels.Find(_labels, Pages.Length, text);

    public void SetSidebarVisible(bool on) => SidePanel.Visibility = Splitter.Visibility = on ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>Another tab may have changed it. It always leaves half of the tab for the page.</summary>
    public void ApplySidebarWidth()
    {
        var most = ActualWidth > 0 ? Math.Max(AppSettings.MinSidebarWidth, ActualWidth / 2) : AppSettings.MaxSidebarWidth;
        SidePanel.Width = Math.Clamp(App.Settings.SidebarWidth, AppSettings.MinSidebarWidth, Math.Min(AppSettings.MaxSidebarWidth, most));
    }

    private void ResizeSidebar(double width, bool final)
    {
        App.Settings.SidebarWidth = Math.Clamp(width, AppSettings.MinSidebarWidth, AppSettings.MaxSidebarWidth);
        ApplySidebarWidth();
        if (final) App.SaveSettings();
    }

    public void ShowSearch() => Find.Open();

    public void FindNext()
    {
        if (Find.Visibility == Visibility.Visible) Find.Next();
        else ShowSearch();
    }

    public void FindPrevious()
    {
        if (Find.Visibility == Visibility.Visible) Find.Previous();
        else ShowSearch();
    }

    public void RestoreState(FileState state)
    {
        View.ApplyState(state);
        SetSidebarVisible(state.SidebarVisible);
    }

    public void StoreState()
    {
        var state = App.Settings.FileStateFor(FilePath);
        View.StoreState(state);
        state.SidebarVisible = SidebarVisible;
    }

    public void ToggleBookmark()
    {
        var state = App.Settings.FileStateFor(FilePath);
        state.Bookmarks = AppSettings.ToggledBookmark(state.Bookmarks, View.CurrentPage);
        App.SaveSettings();
        SidePanel.ReloadBookmarks();
    }

    private void OnViewStateChanged()
    {
        SidePanel.SetCurrentPage(View.CurrentPage);
        StateChanged?.Invoke();
    }

    private void RefreshHistory()
    {
        CanUndo = View.Document.CanUndo;
        CanRedo = View.Document.CanRedo;
    }

    private void OnAnnotationsChanged(int page)
    {
        IsModified = true;
        ++_edits;
        RefreshHistory();
        SidePanel.OnAnnotationsChanged(page);
        StateChanged?.Invoke();
    }

    public void Undo()
    {
        View.CommitTextBox();
        Run(View.Document.Undo);
        View.AfterHistoryChange();
    }

    public void Redo()
    {
        View.CommitTextBox();
        Run(View.Document.Redo);
        View.AfterHistoryChange();
    }

    private void Run(Action action)
    {
        try {
            action();
        } catch (EngineException error) {
            StatusMessage?.Invoke(error.Message);
        }
    }

    // ---- Saving --------------------------------------------------------------------------

    public async Task<bool> SaveAsync()
    {
        View.CommitTextBox();
        while (!_save.IsCompleted) await _save;   // the one still running may be all that's needed
        if (!IsModified) return true;   // nothing to save, or the text box was empty
        if (View.Document.ChangedOnDisk) {
            switch (await Dialogs.ChangedOnDisk(XamlRoot, DisplayName)) {
            case OverwriteChoice.SaveAs: return await SaveAsAsync();
            case OverwriteChoice.Cancel: return false;
            }
        }
        if (View.Document.SaveBreaksSignatures && !await ConfirmSignatureLossAsync()) return false;

        var saved = await (_save = WriteAsync(View.Document.Save, $"“{DisplayName}” could not be saved."));
        if (saved) StatusMessage?.Invoke($"Saved {DisplayName}");
        return saved;
    }

    public async Task<bool> SaveAsAsync()
    {
        View.CommitTextBox();
        if (View.Document.HasSignatures && !await ConfirmSignatureLossAsync()) return false;

        var picker = new FileSavePicker(_window) { SuggestedFileName = Path.GetFileNameWithoutExtension(FilePath) };
        picker.FileTypeChoices.Add("PDF document", [".pdf"]);
        var result = await picker.PickSaveFileAsync();
        if (result == null) return false;

        var target = result.Path;
        var bookmarks = Bookmarks;
        var saved = await (_save = WriteAsync(() => View.Document.SaveAs(target), "The document could not be saved."));
        if (saved) {
            Watch();
            App.Settings.FileStateFor(FilePath).Bookmarks = bookmarks;   // the sidebar still shows them
            App.Settings.AddRecentFile(FilePath);
            App.SaveSettings();
            RecentFilesChanged?.Invoke();
        }
        return saved;
    }

    private async Task<bool> WriteAsync(Action write, string failure)
    {
        var edits = _edits;
        try {
            await Task.Run(write);
        } catch (EngineException error) {
            await Dialogs.Message(XamlRoot, "Save failed", $"{failure}\n\n{error.Message}");
            return false;
        }
        IsModified = _edits != edits;   // an edit made meanwhile isn't in the file
        RefreshHistory();
        View.ClearAnnotationSelection();
        View.AllPagesChanged();
        StateChanged?.Invoke();
        return true;
    }

    private async Task<bool> ConfirmSignatureLossAsync()
    {
        if (_signatureWarningShown) return true;
        _signatureWarningShown = await Dialogs.Confirm(XamlRoot, "This PDF contains signature fields",
            "Saving rewrites the whole file, so any digital signatures will no longer be valid.", "Save");
        return _signatureWarningShown;
    }

    /// <returns>False if the user cancelled, so whatever is closing must stay open.</returns>
    public async Task<bool> MaybeSaveAsync()
    {
        View.CommitTextBox();   // otherwise closing would lose it without a prompt
        if (!IsModified) return true;
        if (s_asking) return false;   // closing again while the prompt is open mustn't ask twice
        s_asking = true;
        try {
            do {
                switch (await Dialogs.UnsavedChanges(XamlRoot, DisplayName)) {
                case SavePromptResult.Discard: return true;
                case SavePromptResult.Cancel: return false;
                }
                if (!await SaveAsync()) return false;
            } while (HasUnsavedWork);   // something was added while it saved
            return true;
        } finally {
            s_asking = false;
        }
    }

    // ---- Annotations list ----------------------------------------------------------------

    public async Task<List<ListedAnnotation>> ListAnnotationsAsync()
    {
        var document = View.Document;
        var pages = Pages.Length;
        var labels = _labels;
        return await Task.Run(() => {
            var items = new List<ListedAnnotation>();
            try {
                for (var page = 0; page < pages; ++page) {
                    var label = labels != null && page < labels.Length ? labels[page] : (page + 1).ToString();
                    try {
                        foreach (var info in document.GetAnnotations(page, withText: true))
                            items.Add(new ListedAnnotation(page, label, info));
                    } catch (EngineException) {
                        // One bad page shouldn't hide the annotations after it.
                    }
                }
            } catch (ObjectDisposedException) {
                // The tab closed.
            }
            return items;
        });
    }

    public async Task ExportAnnotationsAsync()
    {
        var picker = new FileSavePicker(_window) { SuggestedFileName = Path.GetFileNameWithoutExtension(FilePath) + " annotations" };
        picker.FileTypeChoices.Add("Markdown", [".md"]);
        var result = await picker.PickSaveFileAsync();
        if (result == null) return;

        var items = await ListAnnotationsAsync();
        try {
            await File.WriteAllTextAsync(result.Path, AnnotationExport.ToMarkdown(DisplayName, items));
            StatusMessage?.Invoke(items.Count == 1 ? "Exported 1 annotation" : $"Exported {items.Count} annotations");
        } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
            await Dialogs.Message(XamlRoot, "Export failed", e.Message);
        }
    }

    // ---- Changes on disk -----------------------------------------------------------------

    private void Watch()
    {
        _watcher?.Dispose();
        _watcher = null;
        try {
            _watcher = new FileSystemWatcher(Path.GetDirectoryName(FilePath)!, Path.GetFileName(FilePath)) {
                NotifyFilter = NotifyFilters.LastWrite | NotifyFilters.FileName | NotifyFilters.Size,
                EnableRaisingEvents = true,
            };
        } catch (Exception e) when (e is IOException or ArgumentException) {
            return;   // the folder is gone, or it's a network share that can't be watched
        }
        _watcher.Changed += OnWatcherEvent;
        _watcher.Created += OnWatcherEvent;
        _watcher.Renamed += OnWatcherEvent;
        _watcher.Deleted += OnWatcherEvent;
    }

    private void OnWatcherEvent(object sender, FileSystemEventArgs e) =>
        DispatcherQueue.TryEnqueue(() => {
            _reloadTimer.Stop();
            _reloadTimer.Start();
        });

    private async Task OnFileChangedAsync()
    {
        if (!File.Exists(FilePath)) {
            _missingTimer.Start();   // deleted, or being replaced
            return;
        }
        var document = View.Document;
        try {
            // In the background, because it waits for a render that is running.
            if (!await Task.Run(() => document.ChangedOnDisk)) return;   // our own save, for one
        } catch (ObjectDisposedException) {
            return;   // the tab closed
        }
        if (!_save.IsCompleted) {
            _reloadTimer.Start();
            return;
        }
        if (IsModified) {
            StatusMessage?.Invoke("The file changed on disk. It wasn't reloaded because you have unsaved annotations.");
            return;
        }
        // Whatever the user is in the middle of is about the pages as they are now, so it comes first.
        if (_reloading || View.IsBusy || Dialogs.IsOpen || IsMenuOpen) {
            _reloadTimer.Start();
            return;
        }

        // An annotation added or deleted while the file is read would be lost, or land on the wrong page.
        _reloading = true;
        View.ClearSelections();
        IsHitTestVisible = false;
        try {
            var (pages, labels) = await Task.Run(() => {
                document.Reload();
                var count = document.PageCount;
                return (MainWindow.Measure(document, count), MainWindow.ReadLabels(document, count));
            });
            View.DocumentReloaded(pages);
            Find.Repeat();
            SetLabels(labels);   // also reloads the sidebar
            StatusMessage?.Invoke($"Reloaded {DisplayName}");
        } catch (EngineException error) {
            StatusMessage?.Invoke($"Could not reload: {error.Message}");
        } catch (ObjectDisposedException) {
            // The tab closed while it was reloading.
        } finally {
            IsHitTestVisible = true;
            _reloading = false;
        }
    }

    private bool IsMenuOpen =>
        XamlRoot != null && VisualTreeHelper.GetOpenPopupsForXamlRoot(XamlRoot).Any(popup => popup.Child is MenuFlyoutPresenter);

    public void Dispose()
    {
        _reloadTimer.Stop();
        _missingTimer.Stop();
        _watcher?.Dispose();
        View.Dispose();
    }
}
