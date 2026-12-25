using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.Windows.Storage.Pickers;
using Waddle.Engine;
using Windows.ApplicationModel.DataTransfer;
using Windows.Storage;
using Windows.System;

namespace Waddle;

public sealed partial class MainWindow : Window
{
    private const int BackgroundMeasureThreshold = 300;   // pages; bigger documents measure in the background
    private const VirtualKey EqualsKey = (VirtualKey)187;
    private const VirtualKey MinusKey = (VirtualKey)189;
    private const VirtualKey CommaKey = (VirtualKey)188;
    private const string ModifiedPrefix = "• ";
    private const int MaxTabShortcuts = 9;

    private static readonly string[] s_fileTypes = [".pdf", ".epub", ".xps", ".cbz", ".fb2"];
    private static readonly TimeSpan s_messageTime = TimeSpan.FromSeconds(5);

    private static readonly (ToolMode Tool, string Name, string Glyph, string Key)[] s_tools = [
        (ToolMode.Hand, "Hand", "", ""),
        (ToolMode.Select, "Select", "", "S"),
        (ToolMode.Highlight, "Highlight", "", "H"),
        (ToolMode.Underline, "Underline", "", "U"),
        (ToolMode.StrikeOut, "Strike Out", "", "K"),
        (ToolMode.Note, "Note", "", "N"),
        (ToolMode.FreeText, "Text Box", "", "T"),
        (ToolMode.Pen, "Pen", "", "P"),
        (ToolMode.Eraser, "Eraser", "", "E"),
    ];

    private readonly string[] _initialFiles;
    private readonly Dictionary<ToolMode, ToggleButton> _toolButtons = [];
    private readonly Dictionary<ToolMode, ToggleMenuFlyoutItem> _toolItems = [];
    private readonly List<MenuFlyoutItemBase> _documentItems = [];
    private readonly List<MenuFlyoutItemBase> _pdfItems = [];
    private readonly Stack<string> _closedFiles = new();
    private readonly SemaphoreSlim _openLock = new(1, 1);   // one file at a time, because each can ask for a password
    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _messageTimer;
    private ToolMode _tool = ToolMode.Select;
    private MenuFlyoutSubItem _recentMenu = null!;
    private ToggleMenuFlyoutItem _twoPageItem = null!;
    private ToggleMenuFlyoutItem _darkItem = null!;
    private ToggleMenuFlyoutItem _sidebarItem = null!;
    private MenuFlyoutItem _undoItem = null!;
    private MenuFlyoutItem _redoItem = null!;
    private MenuFlyoutItem _backItem = null!;
    private MenuFlyoutItem _forwardItem = null!;
    private Border _colorSwatch = null!;
    private Button _colorButton = null!;
    private Button _presentButton = null!;
    private PresentationWindow? _presentation;
    private readonly DocumentPrinter _printer;
    private bool _closeConfirmed;

    public MainWindow(string[] initialFiles)
    {
        _initialFiles = initialFiles;
        InitializeComponent();
        AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "Assets", "waddle.ico"));
        _messageTimer = DispatcherQueue.CreateTimer();
        _messageTimer.Interval = s_messageTime;
        _messageTimer.IsRepeating = false;
        _messageTimer.Tick += (_, _) => MessageText.Text = "";
        _printer = new DocumentPrinter(this, ShowMessage, (title, message) => Dialogs.Error(Root.XamlRoot, title, message));
        BuildMenus();
        BuildToolbar();
        AppWindow.Closing += OnClosing;
#if DEBUG
        TestDriver.Start(this);
#endif
        Closed += (_, _) => DisposeTabs();
        UpdateState();
    }

    private DocumentTab? CurrentTab => (Tabs.SelectedItem as TabViewItem)?.Content as DocumentTab;
    private DocumentView? CurrentView => CurrentTab?.View;
#if DEBUG
    internal DocumentView? ActiveView => CurrentView;
    internal void TestPrint() => _ = PrintAsync();
#endif
    private IEnumerable<TabViewItem> AllTabs => Tabs.TabItems.OfType<TabViewItem>();
    internal XamlRoot DialogRoot => Root.XamlRoot;
    internal bool IsPresentingOrFullScreen =>
        _presentation != null || AppWindow.Presenter.Kind == AppWindowPresenterKind.FullScreen;

    // ---- Menus ---------------------------------------------------------------------------

    private void BuildMenus()
    {
        const VirtualKeyModifiers Ctrl = VirtualKeyModifiers.Control;
        const VirtualKeyModifiers CtrlShift = Ctrl | VirtualKeyModifiers.Shift;
        const VirtualKeyModifiers Alt = VirtualKeyModifiers.Menu;
        const VirtualKeyModifiers Shift = VirtualKeyModifiers.Shift;
        const VirtualKeyModifiers None = VirtualKeyModifiers.None;

        var file = AddMenu("File");
        AddItem(file, "Open…", VirtualKey.O, Ctrl, () => _ = PickFilesAsync());
        _recentMenu = new MenuFlyoutSubItem { Text = "Open Recent" };
        file.Items.Add(_recentMenu);
        UpdateRecentMenu();
        file.Items.Add(new MenuFlyoutSeparator());
        _pdfItems.Add(AddItem(file, "Save", VirtualKey.S, Ctrl, () => _ = CurrentTab?.SaveAsync()));
        _pdfItems.Add(AddItem(file, "Save As…", VirtualKey.S, CtrlShift, () => _ = CurrentTab?.SaveAsAsync()));
        file.Items.Add(new MenuFlyoutSeparator());
        _documentItems.Add(AddItem(file, "Close Tab", VirtualKey.W, Ctrl, () => {
            if (Tabs.SelectedItem is TabViewItem tab) _ = CloseTabAsync(tab);
        }));
        AddItem(file, "Reopen Closed Tab", VirtualKey.T, CtrlShift, () => _ = ReopenClosedTabAsync());
        file.Items.Add(new MenuFlyoutSeparator());
        _pdfItems.Add(AddItem(file, "Export Annotations…", VirtualKey.None, None, () => _ = CurrentTab?.ExportAnnotationsAsync()));
        _documentItems.Add(AddItem(file, "Print…", VirtualKey.P, Ctrl, () => _ = PrintAsync()));
        file.Items.Add(new MenuFlyoutSeparator());
        AddItem(file, "Quit", VirtualKey.Q, Ctrl, () => _ = App.Current?.QuitAsync(this));

        var edit = AddMenu("Edit");
        _undoItem = AddItem(edit, "Undo", VirtualKey.Z, Ctrl, () => CurrentTab?.Undo());
        _redoItem = AddItem(edit, "Redo", VirtualKey.Z, CtrlShift, () => CurrentTab?.Redo());
        _redoItem.KeyboardAccelerators.Add(new KeyboardAccelerator { Key = VirtualKey.Y, Modifiers = Ctrl });
        edit.Items.Add(new MenuFlyoutSeparator());
        _documentItems.Add(AddViewItem(edit, "Copy", VirtualKey.C, Ctrl, v => v.CopySelection()));
        _documentItems.Add(AddViewItem(edit, "Select All Text on Page", VirtualKey.A, Ctrl, v => v.SelectAllOnPage()));
        _pdfItems.Add(AddViewItem(edit, "Delete Annotation", VirtualKey.None, None, v => v.DeleteSelectedAnnotation()));
        edit.Items.Add(new MenuFlyoutSeparator());
        _documentItems.Add(AddItem(edit, "Find…", VirtualKey.F, Ctrl, () => CurrentTab?.ShowSearch()));
        _documentItems.Add(AddItem(edit, "Find Next", VirtualKey.F3, None, () => CurrentTab?.FindNext()));
        _documentItems.Add(AddItem(edit, "Find Previous", VirtualKey.F3, Shift, () => CurrentTab?.FindPrevious()));
        edit.Items.Add(new MenuFlyoutSeparator());
        AddItem(edit, "Preferences…", CommaKey, Ctrl, () => _ = ShowPreferencesAsync());

        var view = AddMenu("View");
        var zoomIn = AddViewItem(view, "Zoom In", EqualsKey, Ctrl, v => v.ZoomIn());
        zoomIn.KeyboardAccelerators.Add(new KeyboardAccelerator { Key = VirtualKey.Add, Modifiers = Ctrl });
        var zoomOut = AddViewItem(view, "Zoom Out", MinusKey, Ctrl, v => v.ZoomOut());
        zoomOut.KeyboardAccelerators.Add(new KeyboardAccelerator { Key = VirtualKey.Subtract, Modifiers = Ctrl });
        _documentItems.Add(zoomIn);
        _documentItems.Add(zoomOut);
        _documentItems.Add(AddViewItem(view, "Actual Size", VirtualKey.Number0, Ctrl, v => v.ZoomToActualSize()));
        _documentItems.Add(AddViewItem(view, "Fit Width", VirtualKey.Number1, Ctrl, v => v.FitWidth()));
        _documentItems.Add(AddViewItem(view, "Fit Page", VirtualKey.Number2, Ctrl, v => v.FitPage()));
        _twoPageItem = AddToggle(view, "Two Pages", VirtualKey.Number3, Ctrl, on => CurrentView?.SetTwoPage(on));
        view.Items.Add(new MenuFlyoutSeparator());
        _documentItems.Add(AddViewItem(view, "Rotate Right", VirtualKey.R, Ctrl, v => v.Rotate(90)));
        _documentItems.Add(AddViewItem(view, "Rotate Left", VirtualKey.R, CtrlShift, v => v.Rotate(-90)));
        view.Items.Add(new MenuFlyoutSeparator());
        _darkItem = AddToggle(view, "Dark Pages", VirtualKey.D, Ctrl, on => {
            App.Settings.DarkPages = on;
            foreach (var tab in AllTabs) (tab.Content as DocumentTab)?.View.SetDarkPages(on);
        });
        _sidebarItem = AddToggle(view, "Sidebar", VirtualKey.F4, None, on => CurrentTab?.SetSidebarVisible(on));
        AddItem(view, "Full Screen", VirtualKey.F11, None, ToggleFullScreen);
        view.Items.Add(new MenuFlyoutSeparator());
        _documentItems.Add(AddItem(view, "Present from Start", VirtualKey.F5, None, () => StartPresentation(fromCurrent: false)));
        _documentItems.Add(AddItem(view, "Present from Current Page", VirtualKey.F5, Shift, () => StartPresentation(fromCurrent: true)));

        var tools = AddMenu("Tools");
        foreach (var (tool, name, _, key) in s_tools) {
            var item = new ToggleMenuFlyoutItem { Text = name, KeyboardAcceleratorTextOverride = key };
            item.Click += (_, _) => SetTool(tool);
            tools.Items.Add(item);
            _toolItems[tool] = item;
        }

        var go = AddMenu("Go");
        _backItem = AddViewItem(go, "Back", VirtualKey.Left, Alt, v => v.GoBack());
        _forwardItem = AddViewItem(go, "Forward", VirtualKey.Right, Alt, v => v.GoForward());
        go.Items.Add(new MenuFlyoutSeparator());
        _documentItems.Add(AddItem(go, "Go to Page…", VirtualKey.G, Ctrl, () => _ = GoToPageAsync()));
        _documentItems.Add(AddItem(go, "Toggle Bookmark", VirtualKey.B, Ctrl, () => CurrentTab?.ToggleBookmark()));
        go.Items.Add(new MenuFlyoutSeparator());
        _documentItems.Add(AddViewItem(go, "Previous Page", VirtualKey.None, None, v => v.GoToPreviousPage()));
        _documentItems.Add(AddViewItem(go, "Next Page", VirtualKey.None, None, v => v.GoToNextPage()));
        _documentItems.Add(AddViewItem(go, "First Page", VirtualKey.Home, Ctrl, v => v.GoToFirstPage()));
        _documentItems.Add(AddViewItem(go, "Last Page", VirtualKey.End, Ctrl, v => v.GoToLastPage()));
        go.Items.Add(new MenuFlyoutSeparator());
        AddItem(go, "Next Tab", VirtualKey.Tab, Ctrl, () => CycleTab(1));
        AddItem(go, "Previous Tab", VirtualKey.Tab, CtrlShift, () => CycleTab(-1));

        var help = AddMenu("Help");
        AddItem(help, "Check for Updates…", VirtualKey.None, None, () => _ = Updater.CheckNowAsync(this));
        help.Items.Add(new MenuFlyoutSeparator());
        AddItem(help, "About Waddle", VirtualKey.None, None, () => _ = ShowAboutAsync());

        for (var i = 1; i <= MaxTabShortcuts; ++i) {
            var index = i - 1;
            var accelerator = new KeyboardAccelerator { Key = VirtualKey.Number0 + i, Modifiers = Alt };
            accelerator.Invoked += (_, args) => {
                if (index < Tabs.TabItems.Count) Tabs.SelectedIndex = index;
                args.Handled = true;
            };
            Root.KeyboardAccelerators.Add(accelerator);
        }
    }

    private MenuBarItem AddMenu(string title)
    {
        var menu = new MenuBarItem { Title = title };
        Menu.Items.Add(menu);
        return menu;
    }

    private static MenuFlyoutItem AddItem(MenuBarItem menu, string text, VirtualKey key, VirtualKeyModifiers modifiers, Action action)
    {
        var item = new MenuFlyoutItem { Text = text };
        if (key != VirtualKey.None) item.KeyboardAccelerators.Add(new KeyboardAccelerator { Key = key, Modifiers = modifiers });
        item.Click += (_, _) => action();
        menu.Items.Add(item);
        return item;
    }

    private MenuFlyoutItem AddViewItem(MenuBarItem menu, string text, VirtualKey key, VirtualKeyModifiers modifiers, Action<DocumentView> action) =>
        AddItem(menu, text, key, modifiers, () => {
            if (CurrentView is { } view) action(view);
        });

    private ToggleMenuFlyoutItem AddToggle(MenuBarItem menu, string text, VirtualKey key, VirtualKeyModifiers modifiers, Action<bool> action)
    {
        var item = new ToggleMenuFlyoutItem { Text = text };
        item.KeyboardAccelerators.Add(new KeyboardAccelerator { Key = key, Modifiers = modifiers });
        item.Click += (_, _) => action(item.IsChecked);
        menu.Items.Add(item);
        _documentItems.Add(item);
        return item;
    }

    private void UpdateRecentMenu()
    {
        _recentMenu.Items.Clear();
        foreach (var path in App.Settings.RecentFiles) {
            var item = new MenuFlyoutItem { Text = Path.GetFileName(path) };
            ToolTipService.SetToolTip(item, path);
            item.Click += (_, _) => _ = OpenFilesAsync(new[] { path });
            _recentMenu.Items.Add(item);
        }
        if (_recentMenu.Items.Count > 0) {
            _recentMenu.Items.Add(new MenuFlyoutSeparator());
            var clear = new MenuFlyoutItem { Text = "Clear Menu" };
            clear.Click += (_, _) => {
                App.Settings.RecentFiles.Clear();
                App.SaveSettings();
                UpdateRecentMenu();
            };
            _recentMenu.Items.Add(clear);
        }
        _recentMenu.IsEnabled = _recentMenu.Items.Count > 0;
    }

    // ---- Tools ---------------------------------------------------------------------------

    private void BuildToolbar()
    {
        foreach (var (tool, name, glyph, key) in s_tools) {
            var button = new ToggleButton {
                Content = new FontIcon { Glyph = glyph, FontSize = 15 },
                Padding = new Thickness(10, 6, 10, 6),
            };
            var label = key.Length > 0 ? $"{name} ({key})" : name;
            ToolTipService.SetToolTip(button, label);
            AutomationProperties.SetName(button, name);
            button.Click += (_, _) => SetTool(tool);
            Tools.Children.Add(button);
            _toolButtons[tool] = button;
        }

        _colorSwatch = new Border { Width = 16, Height = 16, CornerRadius = new CornerRadius(3) };
        _colorButton = new Button { Content = _colorSwatch, Padding = new Thickness(10, 6, 10, 6), Margin = new Thickness(8, 0, 0, 0) };
        ToolTipService.SetToolTip(_colorButton, "Tool colour");
        AutomationProperties.SetName(_colorButton, "Tool colour");
        _colorButton.Click += (_, _) => _ = ChangeToolColorAsync();
        Tools.Children.Add(_colorButton);

        _presentButton = new Button {
            Content = new FontIcon { Glyph = "\uE786", FontSize = 15 },
            Padding = new Thickness(10, 6, 10, 6),
            Margin = new Thickness(8, 0, 0, 0),
        };
        ToolTipService.SetToolTip(_presentButton, "Present from current page (Shift+F5)");
        AutomationProperties.SetName(_presentButton, "Present");
        _presentButton.Click += (_, _) => StartPresentation(fromCurrent: true);
        Tools.Children.Add(_presentButton);

        var options = new Button { Content = new FontIcon { Glyph = "", FontSize = 15 }, Padding = new Thickness(10, 6, 10, 6) };
        ToolTipService.SetToolTip(options, "Pen width and font size");
        AutomationProperties.SetName(options, "Tool options");
        options.Click += (_, _) => _ = ChangeToolOptionsAsync();
        Tools.Children.Add(options);
    }

    private void SetTool(ToolMode tool)
    {
        _tool = tool;
        if (CurrentView is { } view) view.Tool = tool;
        UpdateState();
    }

    private async Task ChangeToolColorAsync()
    {
        if (!_tool.HasColor()) return;
        if (await Dialogs.Color(Root.XamlRoot, "Tool colour", _tool.Color()) is not { } color) return;
        _tool.SetColor(color);
        App.SaveSettings();
        UpdateState();
    }

    private async Task ChangeToolOptionsAsync()
    {
        var tools = App.Settings.Tools;
        var width = new NumberBox {
            Header = "Pen width (points)", Value = tools.PenWidth, Minimum = 0.25, Maximum = 48,
            SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Inline,
        };
        var size = new NumberBox {
            Header = "Text box font size (points)", Value = tools.FontSize, Minimum = 4, Maximum = 96,
            SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Inline,
        };
        var panel = new StackPanel { Spacing = 12, MinWidth = 280 };
        panel.Children.Add(width);
        panel.Children.Add(size);
        if (!await Dialogs.ShowForm(Root.XamlRoot, "Tool options", panel)) return;
        if (!double.IsNaN(width.Value)) tools.PenWidth = width.Value;
        if (!double.IsNaN(size.Value)) tools.FontSize = size.Value;
        App.SaveSettings();
    }

    // ---- Windows and dialogs -------------------------------------------------------------

    private void ToggleFullScreen() =>
        AppWindow.SetPresenter(AppWindow.Presenter.Kind == AppWindowPresenterKind.FullScreen
            ? AppWindowPresenterKind.Default
            : AppWindowPresenterKind.FullScreen);

    private void CycleTab(int step)
    {
        var count = Tabs.TabItems.Count;
        if (count > 1) Tabs.SelectedIndex = (Tabs.SelectedIndex + step + count) % count;
    }

    private async Task GoToPageAsync()
    {
        if (CurrentTab is not { } tab) return;
        var text = await Dialogs.Text(Root.XamlRoot, "Go to page", $"Page (1 to {tab.Pages.Length}, or a printed number)");
        if (text == null) return;
        var page = tab.FindPage(text);
        if (page >= 0) tab.View.JumpToPage(page);
        else ShowMessage($"There is no page “{text.Trim()}”");
    }

    private async Task ShowAboutAsync()
    {
        var panel = new StackPanel { Spacing = 8 };
        var version = typeof(MainWindow).Assembly.GetName().Version;
        panel.Children.Add(new TextBlock { Text = $"Waddle {version?.ToString(3)}" });
        panel.Children.Add(new TextBlock { Text = "A PDF reader, built on MuPDF by Artifex Software.", TextWrapping = TextWrapping.Wrap });
        panel.Children.Add(new TextBlock { Text = "AGPL-3.0-or-later", Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"] });
        await Dialogs.ShowPanel(Root.XamlRoot, "About Waddle", panel);
    }

    private async Task ShowPreferencesAsync()
    {
        var settings = App.Settings;
        var restore = new CheckBox { Content = "Reopen the previous tabs when Waddle starts without files", IsChecked = settings.RestoreSession };
        var newWindow = new CheckBox { Content = "Open files from Explorer in a new window instead of a tab", IsChecked = settings.OpenInNewWindow };
        var updates = new CheckBox { Content = "Check for updates automatically", IsChecked = settings.CheckForUpdates };
        var screens = new ComboBox { Header = "Presentation display", HorizontalAlignment = HorizontalAlignment.Stretch };
        screens.Items.Add("The window's display");
        var displays = DisplayArea.FindAll();
        for (var i = 0; i < displays.Count; ++i) {
            var bounds = displays[i].OuterBounds;
            screens.Items.Add($"Display {i + 1} ({bounds.Width} × {bounds.Height})");
        }
        screens.SelectedIndex = 0;
        for (var i = 0; i < displays.Count; ++i)
            if (DisplayKey(displays[i]) == settings.PresentationScreen) screens.SelectedIndex = i + 1;

        var panel = new StackPanel { Spacing = 12, MinWidth = 400 };
        panel.Children.Add(restore);
        panel.Children.Add(newWindow);
        panel.Children.Add(updates);
        panel.Children.Add(screens);
        if (!await Dialogs.ShowForm(Root.XamlRoot, "Preferences", panel)) return;

        settings.RestoreSession = restore.IsChecked == true;
        settings.OpenInNewWindow = newWindow.IsChecked == true;
        settings.CheckForUpdates = updates.IsChecked == true;
        settings.PresentationScreen = screens.SelectedIndex > 0 ? DisplayKey(displays[screens.SelectedIndex - 1]) : "";
        App.SaveSettings();
    }

    private static string DisplayKey(DisplayArea display) => display.DisplayId.Value.ToString();

    private void StartPresentation(bool fromCurrent)
    {
        if (CurrentTab is not { } tab) return;
        _presentation?.Close();
        var displays = DisplayArea.FindAll();
        DisplayArea? display = null;
        for (var i = 0; i < displays.Count; ++i)
            if (DisplayKey(displays[i]) == App.Settings.PresentationScreen) display = displays[i];
        display ??= DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Nearest);

        var view = tab.View;
        var window = new PresentationWindow(view.Document, tab.Pages, fromCurrent ? view.CurrentPage : 0, DateTime.UtcNow.Ticks, view.DarkPages, display);
        window.Finished += page => {
            _presentation = null;
            // The tab may have closed while the presentation ran.
            if (AllTabs.Any(item => ReferenceEquals(item.Content, tab))) view.GoToPage(page);
        };
        _presentation = window;
        window.Activate();
    }

    private async Task PrintAsync()
    {
        if (CurrentTab is not { } tab) return;
        tab.View.CommitTextBox();
        if (DocumentPrinter.IsSupported) {
            await _printer.PrintAsync(tab.View.Document, tab.Pages, tab.View.CurrentPage, tab.DisplayName);
            return;
        }
        // Fallback for Windows editions without the modern print UI.
        var document = tab.View.Document;
        var pages = tab.Pages.Length;
        var name = tab.DisplayName;
        try {
            using var job = PrintJob.ShowDialog(WinRT.Interop.WindowNative.GetWindowHandle(this), pages, tab.View.CurrentPage);
            if (job == null) return;
            ShowMessage($"Printing {name}…");
            await Task.Run(() => job.Print(document, name, pages));
            ShowMessage($"Sent {name} to the printer");
        } catch (EngineException error) {
            await Dialogs.Error(Root.XamlRoot, "Printing failed", error.Message);
        } catch (ObjectDisposedException) {
            // The tab closed while it printed.
        }
    }

    public void ShowMessage(string message)
    {
        MessageText.Text = message;
        _messageTimer.Stop();
        _messageTimer.Start();
    }

    // ---- Opening -------------------------------------------------------------------------

    private async void OnRootLoaded(object sender, RoutedEventArgs e)
    {
        Tabs.TabItemsChanged += (_, _) => UpdateState();
        if (_initialFiles.Length > 0) {
            await OpenFilesAsync(_initialFiles);
        } else if (App.Settings.RestoreSession && !Program.Independent) {
            var session = App.Settings.Session.Select(entry => entry.Path).Where(File.Exists).ToArray();
            var index = App.Settings.SessionIndex;
            await OpenFilesAsync(session);
            if (index >= 0 && index < Tabs.TabItems.Count) Tabs.SelectedIndex = index;
        }
    }

    /// <summary>Another launch handed over its files, or just asked to be shown.</summary>
    public void ReceiveFiles(string[] files)
    {
        Activate();
        if (AppWindow.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Minimized } presenter) presenter.Restore();
        if (files.Length > 0) _ = OpenFilesAsync(files);
    }

    private async void OnAddTab(TabView sender, object args) => await PickFilesAsync();

    private async Task PickFilesAsync()
    {
        var picker = new FileOpenPicker(AppWindow.Id);
        foreach (var type in s_fileTypes) picker.FileTypeFilter.Add(type);
        var files = await picker.PickMultipleFilesAsync();
        if (files.Count > 0) await OpenFilesAsync(files.Select(file => file.Path));
    }

    /// <summary>Opens each file in a tab, or switches to its tab if it's already open.</summary>
    public async Task OpenFilesAsync(IEnumerable<string> paths)
    {
        await _openLock.WaitAsync();
        try {
            foreach (var path in paths) await OpenFileAsync(path);
        } finally {
            _openLock.Release();
        }
    }

    private async Task OpenFileAsync(string path)
    {
        var fullPath = Path.GetFullPath(path);
        var existing = AllTabs.FirstOrDefault(
            tab => string.Equals((tab.Content as DocumentTab)?.FilePath, fullPath, StringComparison.OrdinalIgnoreCase));
        if (existing != null) {
            Tabs.SelectedItem = existing;
            return;
        }

        var name = Path.GetFileName(fullPath);
        PdfDocument? document = null;
        try {
            document = await Task.Run(() => PdfDocument.Open(fullPath));
            if (!await UnlockAsync(document, name)) {
                document.Dispose();
                return;
            }
            var opened = document;
            var (pages, isPdf) = await Task.Run(() => {
                opened.FinishOpen();
                return (FirstMeasure(opened), opened.IsPdf);
            });
            AddTab(document, pages, isPdf, name);
        } catch (EngineException error) {
            document?.Dispose();
            await Dialogs.Error(Root.XamlRoot, $"Waddle can't open {name}", error.Message);
        }
    }

    private async Task<bool> UnlockAsync(PdfDocument document, string name)
    {
        if (!document.NeedsPassword) return true;
        var message = $"{name} is protected by a password.";
        while (true) {
            var password = await Dialogs.Password(Root.XamlRoot, message);
            if (password == null) return false;
            if (await Task.Run(() => document.Authenticate(password))) return true;
            message = "That password isn't right. Try again.";
        }
    }

    /// <summary>Big documents start with every page the size of the first, and are corrected afterwards.</summary>
    private static PageBounds[] FirstMeasure(PdfDocument document)
    {
        var count = document.PageCount;
        if (count <= 0) throw new EngineException("The document has no pages");
        if (count > BackgroundMeasureThreshold) {
            var pages = new PageBounds[count];
            Array.Fill(pages, document.GetPageBounds(0));
            return pages;
        }
        return Measure(document, count);
    }

    public static PageBounds[] Measure(PdfDocument document, int count)
    {
        var pages = new PageBounds[count];
        for (var i = 0; i < count; ++i) pages[i] = document.GetPageBounds(i);
        return pages;
    }

    private static async Task MeasureInBackgroundAsync(DocumentTab tab, bool sizes)
    {
        var document = tab.View.Document;
        var count = tab.Pages.Length;
        try {
            var (pages, labels) = await Task.Run(() => {
                var bounds = sizes ? Measure(document, count) : null;
                var names = new string[count];
                for (var i = 0; i < count; ++i) names[i] = document.GetPageLabel(i);
                return (bounds, PageLabels.Useful(names));
            });
            if (pages != null) tab.View.UpdatePageSizes(pages);
            tab.SetLabels(labels);
        } catch (Exception e) when (e is ObjectDisposedException or EngineException) {
            // The tab closed first, so nobody needs the sizes.
        }
    }

    private void AddTab(PdfDocument document, PageBounds[] pages, bool isPdf, string name)
    {
        var content = new DocumentTab(document, pages, isPdf, AppWindow.Id);
        var header = new TextBlock { Text = name, VerticalAlignment = VerticalAlignment.Center };
        var tab = new TabViewItem {
            Header = header,
            Content = content,
            IconSource = new SymbolIconSource { Symbol = Symbol.Document },
            // TabViewItem centres its content by default, which would shrink the view to nothing.
            HorizontalContentAlignment = HorizontalAlignment.Stretch,
            VerticalContentAlignment = VerticalAlignment.Stretch,
        };
        ToolTipService.SetToolTip(tab, document.Path);
        AutomationProperties.SetName(tab, name);

        content.StateChanged += () => {
            header.Text = (content.IsModified ? ModifiedPrefix : "") + content.DisplayName;
            AutomationProperties.SetName(tab, header.Text);
            ToolTipService.SetToolTip(tab, content.FilePath);
            if (content == CurrentTab) UpdateState();
        };
        content.StatusMessage += ShowMessage;
        content.View.ToolRequested += SetTool;
        content.View.Tool = _tool;
        content.View.SetDarkPages(App.Settings.DarkPages);
        if (App.Settings.GetFileState(document.Path) is { } state) content.RestoreState(state);

        Tabs.TabItems.Add(tab);
        Tabs.SelectedItem = tab;
        content.View.Focus(FocusState.Programmatic);
        App.Settings.AddRecentFile(document.Path);
        App.SaveSettings();
        UpdateRecentMenu();
        _ = MeasureInBackgroundAsync(content, sizes: pages.Length > BackgroundMeasureThreshold);
    }

    // ---- Closing -------------------------------------------------------------------------

    private async void OnTabCloseRequested(TabView sender, TabViewTabCloseRequestedEventArgs args) => await CloseTabAsync(args.Tab);

    private async Task CloseTabAsync(TabViewItem tab)
    {
        if (tab.Content is not DocumentTab content) return;
        Tabs.SelectedItem = tab;
        if (!await content.MaybeSaveAsync()) return;
        content.StoreState();
        _closedFiles.Push(content.FilePath);
        Tabs.TabItems.Remove(tab);
        content.Dispose();
        App.SaveSettings();
        UpdateState();
    }

    private async Task ReopenClosedTabAsync()
    {
        while (_closedFiles.TryPop(out var path)) {
            if (!File.Exists(path)) continue;
            await OpenFilesAsync(new[] { path });
            return;
        }
    }

    private async void OnClosing(AppWindow sender, AppWindowClosingEventArgs args)
    {
        if (_closeConfirmed) return;
        args.Cancel = true;
        if (!await ConfirmCloseAsync()) return;
        SaveSession();
        CloseConfirmed();
    }

    /// <summary>The Save/Discard/Cancel prompt for each tab with unsaved annotations. False if the user cancelled.</summary>
    internal async Task<bool> ConfirmCloseAsync()
    {
        foreach (var tab in AllTabs.ToArray()) {
            if (tab.Content is not DocumentTab content) continue;
            content.View.CommitTextBox();
            if (!content.IsModified) continue;
            Activate();   // an update quits every window, so this one may be behind
            Tabs.SelectedItem = tab;
            if (!await content.MaybeSaveAsync()) return false;
        }
        return true;
    }

    /// <summary>Closes without asking again. Call after <see cref="ConfirmCloseAsync"/> and saving the session.</summary>
    internal void CloseConfirmed()
    {
        _closeConfirmed = true;
        Close();
    }

    private void SaveSession()
    {
        StoreTabStates();
        if (!Program.Independent && App.Current?.IsLastWindow == true) {
            App.Settings.Session = SessionEntries().ToList();
            App.Settings.SessionIndex = SelectedTabIndex;
        }
        App.SaveSettings();
    }

    internal void StoreTabStates()
    {
        foreach (var tab in AllTabs) (tab.Content as DocumentTab)?.StoreState();
    }

    internal IEnumerable<SessionEntry> SessionEntries() =>
        AllTabs.Select(tab => tab.Content).OfType<DocumentTab>().Select(tab => new SessionEntry { Path = tab.FilePath });

    internal int SelectedTabIndex => Tabs.SelectedIndex;

    private void DisposeTabs()
    {
        _printer.Dispose();
        _presentation?.Close();
        foreach (var tab in AllTabs.ToArray()) (tab.Content as DocumentTab)?.Dispose();
        Tabs.TabItems.Clear();
    }

    private void OnTabChanged(object sender, SelectionChangedEventArgs e)
    {
        if (CurrentView is { } view) {
            view.Tool = _tool;
            view.Focus(FocusState.Programmatic);
        }
        UpdateState();
    }

    private void UpdateState()
    {
        var tab = CurrentTab;
        var view = tab?.View;
        var pdf = view?.IsPdf == true;

        Title = tab != null ? $"{(tab.IsModified ? ModifiedPrefix : "")}{tab.DisplayName} - Waddle" : "Waddle";
        EmptyHint.Visibility = Tabs.TabItems.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        PageText.Text = tab != null ? PageSummary(tab) : "";
        ZoomText.Text = view != null ? $"{view.Zoom:P0}" : "";

        foreach (var item in _documentItems) SetEnabled(item, view != null);
        foreach (var item in _pdfItems) SetEnabled(item, pdf);
        _undoItem.IsEnabled = tab?.CanUndo == true;
        _redoItem.IsEnabled = tab?.CanRedo == true;
        _backItem.IsEnabled = view?.CanGoBack == true;
        _forwardItem.IsEnabled = view?.CanGoForward == true;
        _twoPageItem.IsChecked = view?.TwoPage ?? false;
        _darkItem.IsChecked = view?.DarkPages ?? App.Settings.DarkPages;
        _sidebarItem.IsChecked = tab?.SidebarVisible ?? false;

        foreach (var (tool, button) in _toolButtons) {
            button.IsChecked = tool == _tool;
            button.IsEnabled = pdf || !tool.NeedsPdf();
            _toolItems[tool].IsChecked = tool == _tool;
            _toolItems[tool].IsEnabled = button.IsEnabled;
        }
        // Only tools with a colour show the swatch.
        _colorButton.Visibility = pdf && _tool.HasColor() ? Visibility.Visible : Visibility.Collapsed;
        _presentButton.IsEnabled = view != null;
        var color = RgbColor.Parse(_tool.Color());
        _colorSwatch.Background = new SolidColorBrush(ColorHelper.FromArgb(_tool.HasColor() ? (byte)255 : (byte)0,
            (byte)(color.R * 255), (byte)(color.G * 255), (byte)(color.B * 255)));
    }

    private static void SetEnabled(MenuFlyoutItemBase item, bool enabled)
    {
        if (item is Control control) control.IsEnabled = enabled;
    }

    private static string PageSummary(DocumentTab tab)
    {
        var page = tab.View.CurrentPage;
        var label = tab.PageLabel(page);
        var count = tab.Pages.Length;
        return label == (page + 1).ToString() ? $"Page {page + 1} of {count}" : $"Page {label} ({page + 1} of {count})";
    }

    private void OnDragOver(object sender, DragEventArgs e)
    {
        if (e.DataView.Contains(StandardDataFormats.StorageItems)) e.AcceptedOperation = DataPackageOperation.Copy;
    }

    private async void OnDrop(object sender, DragEventArgs e)
    {
        if (!e.DataView.Contains(StandardDataFormats.StorageItems)) return;
        var deferral = e.GetDeferral();
        var items = await e.DataView.GetStorageItemsAsync();
        deferral.Complete();
        await OpenFilesAsync(items.OfType<StorageFile>().Select(file => file.Path));
    }
}
