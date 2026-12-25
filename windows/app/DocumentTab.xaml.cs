using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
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
    private const int OwnSaveQuietMs = 2000;

    private readonly WindowId _window;
    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _reloadTimer;
    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _missingTimer;
    private FileSystemWatcher? _watcher;
    private string[]? _labels;
    private long _lastSaveTicks;
    private bool _signatureWarningShown;
    private bool _saving;
    private int _edits;                  // counts annotation changes, to spot those made during a save
    private static bool s_asking;        // a close prompt is open in some window

    public DocumentTab(PdfDocument document, PageBounds[] pages, bool isPdf, WindowId window)
    {
        _window = window;
        Pages = pages;
        InitializeComponent();

        View = new DocumentView(document, pages, isPdf);
        ViewHost.Children.Add(View);
        View.StateChanged += OnViewStateChanged;
        View.AnnotationsChanged += OnAnnotationsChanged;

        Find.Attach(View);
        Find.Closed += () => View.Focus(FocusState.Programmatic);
        SidePanel.Attach(this);

        _reloadTimer = DispatcherQueue.CreateTimer();
        _reloadTimer.Interval = s_reloadDelay;
        _reloadTimer.IsRepeating = false;
        _reloadTimer.Tick += (_, _) => _ = OnFileChangedAsync();
        // The watcher loses a deleted file, so poll until it is back.
        _missingTimer = DispatcherQueue.CreateTimer();
        _missingTimer.Interval = s_missingPoll;
        _missingTimer.Tick += (_, _) => {
            if (!File.Exists(FilePath)) return;
            _missingTimer.Stop();
            _ = OnFileChangedAsync();
        };
        Watch();
    }

    /// <summary>The title, modified state or undo state changed.</summary>
    public event Action? StateChanged;

    public event Action<string>? StatusMessage;

    public DocumentView View { get; }
    internal PageBounds[] Pages { get; private set; }   // internal, or the XAML compiler tries to generate setters for it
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

    public void SetSidebarVisible(bool on) => SidePanel.Visibility = on ? Visibility.Visible : Visibility.Collapsed;

    public void ShowSearch() => Find.Open();

    public void FindNext()
    {
        if (Find.Visibility == Visibility.Visible) View.Search.Next();
        else ShowSearch();
    }

    public void FindPrevious()
    {
        if (Find.Visibility == Visibility.Visible) View.Search.Previous();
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
        Run(View.Document.Undo);
        View.AfterHistoryChange();
    }

    public void Redo()
    {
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
        if (!View.IsPdf) {
            await Dialogs.Message(XamlRoot, "Save", "Only PDF documents can be saved.");
            return false;
        }
        View.CommitTextBox();
        if (!IsModified) return true;   // the text box was empty
        if (View.Document.ChangedOnDisk) {
            switch (await Dialogs.ChangedOnDisk(XamlRoot, DisplayName)) {
            case OverwriteChoice.SaveAs: return await SaveAsAsync();
            case OverwriteChoice.Cancel: return false;
            }
        }
        if (View.Document.SaveBreaksSignatures && !await ConfirmSignatureLossAsync()) return false;

        var saved = await WriteAsync(View.Document.Save, $"“{DisplayName}” could not be saved.");
        if (saved) StatusMessage?.Invoke($"Saved {DisplayName}");
        return saved;
    }

    public async Task<bool> SaveAsAsync()
    {
        if (!View.IsPdf) {
            await Dialogs.Message(XamlRoot, "Save As", "Only PDF documents can be saved.");
            return false;
        }
        View.CommitTextBox();
        if (View.Document.HasSignatures && !await ConfirmSignatureLossAsync()) return false;

        var picker = new FileSavePicker(_window) { SuggestedFileName = Path.GetFileNameWithoutExtension(FilePath) };
        picker.FileTypeChoices.Add("PDF document", [".pdf"]);
        var result = await picker.PickSaveFileAsync();
        if (result == null) return false;

        var target = result.Path;
        var saved = await WriteAsync(() => View.Document.SaveAs(target), "The document could not be saved.");
        if (saved) {
            Watch();
            App.Settings.AddRecentFile(FilePath);
        }
        return saved;
    }

    private async Task<bool> WriteAsync(Action write, string failure)
    {
        if (_saving) return false;
        _saving = true;
        _lastSaveTicks = Environment.TickCount64;
        var edits = _edits;
        try {
            await Task.Run(write);
        } catch (EngineException error) {
            await Dialogs.Message(XamlRoot, "Save failed", $"{failure}\n\n{error.Message}");
            return false;
        } finally {
            _saving = false;
        }
        _lastSaveTicks = Environment.TickCount64;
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
                    foreach (var info in document.GetAnnotations(page, withText: true))
                        items.Add(new ListedAnnotation(page, label, info));
                }
            } catch (Exception e) when (e is EngineException or ObjectDisposedException) {
                // Show what was found. The tab may have closed.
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
        var folder = Path.GetDirectoryName(FilePath);
        if (string.IsNullOrEmpty(folder) || !Directory.Exists(folder)) return;
        try {
            _watcher = new FileSystemWatcher(folder, Path.GetFileName(FilePath)) {
                NotifyFilter = NotifyFilters.LastWrite | NotifyFilters.FileName | NotifyFilters.Size,
                EnableRaisingEvents = true,
            };
        } catch (Exception e) when (e is IOException or ArgumentException) {
            return;   // some network shares can't be watched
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
        // Our own save also touches the file.
        if (_saving || Environment.TickCount64 - _lastSaveTicks < OwnSaveQuietMs) return;
        if (IsModified) {
            StatusMessage?.Invoke("The file changed on disk. It wasn't reloaded because you have unsaved annotations.");
            return;
        }

        var document = View.Document;
        var state = new FileState();
        View.StoreState(state);
        try {
            var pages = await Task.Run(() => {
                document.Reload();
                return MainWindow.Measure(document, document.PageCount);
            });
            Pages = pages;
            View.UpdatePageSizes(pages);
            View.ApplyState(state);
            Find.Repeat();
            SidePanel.ReloadPages();
            StatusMessage?.Invoke($"Reloaded {DisplayName}");
        } catch (EngineException error) {
            StatusMessage?.Invoke($"Could not reload: {error.Message}");
        } catch (ObjectDisposedException) {
            // The tab closed while it was reloading.
        }
    }

    public void Dispose()
    {
        _reloadTimer.Stop();
        _missingTimer.Stop();
        _watcher?.Dispose();
        View.Dispose();
    }
}
