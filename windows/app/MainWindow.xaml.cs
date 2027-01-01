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
using Windows.Graphics;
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
    private const int CascadeStep = 40;   // pixels

    private static readonly string[] s_fileTypes = [".pdf", ".epub", ".xps", ".cbz", ".fb2"];

    internal static bool CanOpen(string path) => s_fileTypes.Contains(Path.GetExtension(path), StringComparer.OrdinalIgnoreCase);
    private static readonly TimeSpan s_messageTime = TimeSpan.FromSeconds(5);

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
    private readonly Flyout _colorFlyout = new() { Placement = FlyoutPlacementMode.BottomEdgeAlignedLeft };
    private readonly StackPanel _basicColors = new() { Orientation = Orientation.Horizontal, Spacing = 2 };
    private Button _presentButton = null!;
    private Button _optionsButton = null!;
    private StackPanel _textTools = null!;      // the font and size
    private StackPanel _formatTools = null!;
    private ComboBox _fontBox = null!;
    private NumberBox _sizeBox = null!;
    private readonly Dictionary<TextFormat, ToggleButton> _formatButtons = [];
    private bool _updatingTextTools;
    private (DocumentView?, ToolMode)? _textToolsFor;   // what they were last updated for
    private PresentationWindow? _presentation;
    private readonly DocumentPrinter _printer;

    public MainWindow(string[] initialFiles)
    {
        _initialFiles = initialFiles;
        InitializeComponent();
        AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "Assets", "waddle.ico"));
        _messageTimer = DispatcherQueue.CreateTimer();
        _messageTimer.Interval = s_messageTime;
        _messageTimer.IsRepeating = false;
        _messageTimer.Tick += (_, _) => MessageText.Text = "";
        RestorePlacement();
        AppWindow.Changed += OnWindowChanged;
        _printer = new DocumentPrinter(this, ShowMessage, ShowPrinting, (title, message) => Dialogs.Message(Root.XamlRoot, title, message));
        BuildMenus();
        BuildToolbar();
        AppWindow.Closing += OnClosing;
        Closed += (_, _) => DisposeTabs();
        Root.SizeChanged += (_, _) => MakeRoomInToolbar();
        UpdateState();
    }

    private DocumentTab? CurrentTab => (Tabs.SelectedItem as TabViewItem)?.Content as DocumentTab;
    private DocumentView? CurrentView => CurrentTab?.View;
#if DEBUG
    internal DocumentView? ActiveView => CurrentView;
    internal void TestPrint() => _ = PrintAsync();
    internal void TestPreferences() => _ = ShowPreferencesAsync();
    internal void TestTool(ToolMode tool) => SetTool(tool);
    internal string TestStatus => $"{MessageText.Text} | {(PrintPanel.Visibility == Visibility.Visible ? PrintText.Text : "")} | " + string.Join(' ',
        VisualTreeHelper.GetOpenPopupsForXamlRoot(Root.XamlRoot).Select(popup => popup.Child).OfType<ContentDialog>()
                        .Select(dialog => $"{dialog.Title}: {dialog.Content as string}")).ReplaceLineEndings(" ");
    internal void TestSave() => _ = CurrentTab?.SaveAsync();
    internal bool TestCanUndo => CurrentTab?.CanUndo == true;
    internal void TestUndo(bool redo)
    {
        if (redo) CurrentTab?.Redo();
        else CurrentTab?.Undo();
    }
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
        foreach (var (tool, name, _, key) in ToolModes.All) {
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
        foreach (var (tool, name, glyph, key) in ToolModes.All) {
            _toolButtons[tool] = AddToolButton(
                new ToggleButton { Content = Icon(glyph) },
                name, key.Length > 0 ? $"{name} ({key})" : name, () => SetTool(tool));
        }

        var margin = new Thickness(8, 0, 0, 0);
        _colorSwatch = new Border { Width = 16, Height = 16, CornerRadius = new CornerRadius(3) };
        _colorButton = AddToolButton(
            new Button { Content = _colorSwatch, Margin = margin },
            "Tool colour", "Tool colour", ShowColors);
        BuildColorFlyout();
        BuildTextTools(margin);
        _presentButton = AddToolButton(
            new Button { Content = Icon("\uE786"), Margin = margin },
            "Present", "Present from current page (Shift+F5)", () => StartPresentation(fromCurrent: true));
        _optionsButton = AddToolButton(
            new Button { Content = Icon("") },
            "Tool options", "Pen width and font size", () => _ = ChangeToolOptionsAsync());
    }

    // ---- Text boxes ----------------------------------------------------------------------

    /// <summary>The font, size and formatting of the open or selected text box.</summary>
    private void BuildTextTools(Thickness margin)
    {
        _fontBox = new ComboBox { Width = 128, VerticalAlignment = VerticalAlignment.Center };
        foreach (var (font, name, family) in new[] {
            (TextStyle.Helvetica, "Helvetica", "Arial"), (TextStyle.Times, "Times", "Times New Roman"), (TextStyle.Courier, "Courier", "Courier New"),
        })
            _fontBox.Items.Add(new ComboBoxItem { Content = name, Tag = font, FontFamily = new FontFamily(family) });
        _fontBox.SelectionChanged += (_, _) => {
            if (_fontBox.SelectedItem is ComboBoxItem { Tag: string font }) ChangeTextStyle(style => style with { Font = font });
        };
        _fontBox.DropDownClosed += (_, _) => CurrentView?.FocusTextBox();
        Describe(_fontBox, "Font", "Font of text boxes");

        _sizeBox = new NumberBox {
            Width = 84, VerticalAlignment = VerticalAlignment.Center,
            Minimum = TextStyle.MinSize, Maximum = TextStyle.MaxSize, SmallChange = 1, LargeChange = 10,
            SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Compact,
        };
        _sizeBox.ValueChanged += (_, _) => {
            if (!double.IsNaN(_sizeBox.Value)) ChangeTextStyle(style => style with { Size = _sizeBox.Value });
            else UpdateTextTools();
        };
        _sizeBox.AddHandler(UIElement.KeyDownEvent, new KeyEventHandler((_, e) => {
            if (e.Key is VirtualKey.Enter or VirtualKey.Escape) CurrentView?.FocusTextBox();
        }), handledEventsToo: true);
        Describe(_sizeBox, "Font size", "Font size in points");

        _textTools = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, Margin = margin };
        _textTools.Children.Add(_fontBox);
        _textTools.Children.Add(_sizeBox);
        Tools.Children.Add(_textTools);

        _formatTools = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 2, Margin = margin };
        AddFormat(TextFormat.Bold, Icon("\uE8DD"), "Bold", "Bold (Ctrl+B)");
        AddFormat(TextFormat.Italic, Icon("\uE8DB"), "Italic", "Italic (Ctrl+I)");
        AddFormat(TextFormat.Underline, Icon("\uE8DC"), "Underlined", "Underline (Ctrl+U)");
        AddFormat(TextFormat.BulletedList, Icon("\uE8FD"), "Bulleted list", "Bulleted list");
        AddFormat(TextFormat.NumberedList, new TextBlock { Text = "1.", FontSize = 14 }, "Numbered list", "Numbered list");
        Tools.Children.Add(_formatTools);
    }

    private static void Describe(FrameworkElement element, string name, string toolTip)
    {
        ToolTipService.SetToolTip(element, toolTip);
        AutomationProperties.SetName(element, name);
    }

    private void AddFormat(TextFormat format, object content, string name, string toolTip)
    {
        // The text box keeps the focus.
        var button = new ToggleButton { Content = content, Padding = new Thickness(10, 6, 10, 6), AllowFocusOnInteraction = false };
        Describe(button, name, toolTip);
        button.Click += (_, _) => {
            CurrentView?.ToggleTextFormat(format);
            UpdateTextTools();
        };
        _formatTools.Children.Add(button);
        _formatButtons[format] = button;
    }

    /// <summary>For the open or selected text box, and for new ones.</summary>
    private void ChangeTextStyle(Func<TextStyle, TextStyle> change)
    {
        if (_updatingTextTools) return;
        var tools = App.Settings.Tools;
        var current = CurrentView?.BoxStyle;
        tools.TextStyle = change(tools.TextStyle);
        App.SaveSettings();
        if (current != null) CurrentView!.SetBoxStyle(change(current));
        UpdateTextTools();
    }

    private void UpdateTextTools()
    {
        var view = CurrentView;
        var box = view?.BoxStyle;
        var style = box ?? App.Settings.Tools.TextStyle;
        _updatingTextTools = true;
        _textTools.Visibility = view?.IsPdf == true && (box != null || _tool == ToolMode.FreeText) ? Visibility.Visible : Visibility.Collapsed;
        _formatTools.Visibility = box != null ? Visibility.Visible : Visibility.Collapsed;
        _fontBox.SelectedItem = _fontBox.Items.OfType<ComboBoxItem>().FirstOrDefault(item => (string)item.Tag == style.Font);
        if (_sizeBox.Value != style.Size) _sizeBox.Value = style.Size;
        foreach (var (format, button) in _formatButtons) button.IsChecked = box != null && view!.HasTextFormat(format);
        _updatingTextTools = false;
        UpdateColorButton();
        MakeRoomInToolbar();
    }

    /// <summary>In a narrow window the controls of a text box come first. What else the toolbar has is in the menus too.</summary>
    private void MakeRoomInToolbar()
    {
        var others = new List<UIElement> { _optionsButton, _presentButton };
        others.AddRange(ToolModes.All.Reverse().Where(tool => tool.Tool != _tool).Select(tool => _toolButtons[tool.Tool]));
        foreach (var button in others) button.Visibility = Visibility.Visible;
        if (_formatTools.Visibility == Visibility.Collapsed) return;
        var room = Root.ActualWidth;
        foreach (var button in others) {
            Tools.Measure(new Windows.Foundation.Size(double.PositiveInfinity, double.PositiveInfinity));
            if (room <= 0 || Tools.DesiredSize.Width <= room) return;
            button.Visibility = Visibility.Collapsed;
        }
    }

    /// <summary>Whether the focus can go there without closing the text box being edited.</summary>
    private bool KeepsTextBoxOpen(DependencyObject focused)
    {
        if (_fontBox.IsDropDownOpen || _colorFlyout.IsOpen) return true;
        for (var element = focused; element != null; element = VisualTreeHelper.GetParent(element))
            if (element == _textTools || element == _formatTools || element == _colorButton) return true;
        return false;
    }

    private static FontIcon Icon(string glyph) => new() { Glyph = glyph, FontSize = 15 };

    private T AddToolButton<T>(T button, string name, string toolTip, Action action) where T : ButtonBase
    {
        button.Padding = new Thickness(10, 6, 10, 6);
        ToolTipService.SetToolTip(button, toolTip);
        AutomationProperties.SetName(button, name);
        button.Click += (_, _) => action();
        Tools.Children.Add(button);
        return button;
    }

    private void SetTool(ToolMode tool)
    {
        _tool = tool;
        if (CurrentView is { } view) view.Tool = tool;
        UpdateState();
    }

    private static readonly (string Color, string Name)[] s_basicColors = [
        ("#000000", "Black"), ("#E53935", "Red"), ("#1E66F5", "Blue"), ("#2E9E44", "Green"), ("#FFEB3B", "Yellow"), ("#FB8C00", "Orange"),
    ];

    /// <summary>The basic colours, one click away, and a button for the picker with all of them.</summary>
    private void BuildColorFlyout()
    {
        foreach (var (color, name) in s_basicColors) {
            var button = new ToggleButton {
                Content = new Border {
                    Width = 22, Height = 22, CornerRadius = new CornerRadius(11), BorderThickness = new Thickness(1),
                    Background = new SolidColorBrush(DocumentView.ToColor(color)),
                    BorderBrush = new SolidColorBrush(Windows.UI.Color.FromArgb(140, 128, 128, 128)),
                },
                Tag = color, Padding = new Thickness(6),
            };
            Describe(button, name, name);
            button.Click += (_, _) => {
                _colorFlyout.Hide();
                SetColor(_tool, CurrentView?.BoxStyle != null, color);
            };
            _basicColors.Children.Add(button);
        }
        var more = new Button { Content = "More colours…", HorizontalAlignment = HorizontalAlignment.Stretch };
        AutomationProperties.SetName(more, "More colours");
        var pick = false;
        more.Click += (_, _) => {
            pick = true;
            _colorFlyout.Hide();
        };
        var panel = new StackPanel { Spacing = 8 };
        panel.Children.Add(_basicColors);
        panel.Children.Add(more);
        _colorFlyout.Content = panel;
        _colorFlyout.Closed += (_, _) => {
            // Only now, or the text box behind the picker would get the focus, and with it the keys.
            if (pick) _ = PickColorAsync();
            else CurrentView?.FocusTextBox();
            pick = false;
        };
    }

    private string CurrentColor => CurrentView?.BoxStyle?.Color ?? _tool.Color();

    private void ShowColors()
    {
        foreach (var button in _basicColors.Children.OfType<ToggleButton>())
            button.IsChecked = string.Equals((string)button.Tag, CurrentColor, StringComparison.OrdinalIgnoreCase);
        _colorFlyout.ShowAt(_colorButton);
    }

    private async Task PickColorAsync()
    {
        var (tool, text) = (_tool, CurrentView?.BoxStyle != null);   // the tool can change while the dialog waits for one in another window
        var color = await Dialogs.Color(Root.XamlRoot, text ? "Text colour" : "Tool colour", CurrentColor);
        if (color != null) SetColor(tool, text, color);
        CurrentView?.FocusTextBox();
    }

    /// <param name="text">For the open or selected text box, and new ones, instead of the tool.</param>
    private void SetColor(ToolMode tool, bool text, string color)
    {
        if (text) {
            ChangeTextStyle(style => style with { Color = color });
            return;
        }
        tool.SetColor(color);
        App.SaveSettings();
        UpdateColorButton();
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
        UpdateTextTools();
    }

    // ---- Size and position ---------------------------------------------------------------

    private WindowPlacement? _placement;   // while the window was neither maximized nor full screen
    private bool _maximized;

    private void RestorePlacement()
    {
        if (App.Settings.Window is not { } saved) return;
        // Another window is open already: a bit beside it, so that both can be seen.
        var others = App.Current?.WindowCount ?? 0;
        var shift = others * CascadeStep;
        var area = DisplayArea.GetFromRect(new RectInt32(saved.X, saved.Y, saved.Width, saved.Height), DisplayAreaFallback.Nearest).WorkArea;
        var place = (saved with { X = saved.X + shift, Y = saved.Y + shift }).FitInto(area.X, area.Y, area.Width, area.Height);
        // First only there: on a display with another scale, Windows changes the size along the way.
        AppWindow.Move(new PointInt32(place.X, place.Y));
        AppWindow.MoveAndResize(new RectInt32(place.X, place.Y, place.Width, place.Height));
        _placement = place;
        if (saved.Maximized && others == 0 && AppWindow.Presenter is OverlappedPresenter presenter) presenter.Maximize();
    }

    private void OnWindowChanged(AppWindow sender, AppWindowChangedEventArgs args)
    {
        if (sender.Presenter is not OverlappedPresenter presenter) return;   // full screen ends with the window as it was
        if (presenter.State == OverlappedPresenterState.Minimized) return;
        _maximized = presenter.State == OverlappedPresenterState.Maximized;
        if (!_maximized) _placement = new WindowPlacement(sender.Position.X, sender.Position.Y, sender.Size.Width, sender.Size.Height);
    }

    internal void StorePlacement()
    {
        if (_placement != null) App.Settings.Window = _placement with { Maximized = _maximized };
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
        panel.Children.Add(new TextBlock { Text = $"Waddle {Updater.CurrentVersion}" });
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
        var wheel = new NumberBox {
            Header = "Mouse wheel speed (%)", Value = settings.WheelSpeedPercent,
            Minimum = AppSettings.MinWheelSpeed, Maximum = AppSettings.MaxWheelSpeed, SmallChange = 25, LargeChange = 50,
            SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Inline,
        };
        Describe(wheel, "Mouse wheel speed", $"How far the pages move per notch of the mouse wheel. The default is {AppSettings.DefaultWheelSpeed}%.");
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
        panel.Children.Add(wheel);
        panel.Children.Add(screens);
        if (!await Dialogs.ShowForm(Root.XamlRoot, "Preferences", panel)) return;

        settings.RestoreSession = restore.IsChecked == true;
        settings.OpenInNewWindow = newWindow.IsChecked == true;
        settings.CheckForUpdates = updates.IsChecked == true;
        if (!double.IsNaN(wheel.Value)) settings.WheelSpeedPercent = (int)Math.Round(wheel.Value);
        settings.PresentationScreen = screens.SelectedIndex > 0 ? DisplayKey(displays[screens.SelectedIndex - 1]) : "";
        App.SaveSettings();
    }

    private static string DisplayKey(DisplayArea display) => display.DisplayId.Value.ToString();

    private void StartPresentation(bool fromCurrent)
    {
        if (CurrentTab is not { } tab) return;
        tab.View.CommitTextBox();
        _presentation?.End();
        var displays = DisplayArea.FindAll();
        DisplayArea? display = null;
        for (var i = 0; i < displays.Count; ++i)
            if (DisplayKey(displays[i]) == App.Settings.PresentationScreen) display = displays[i];
        display ??= DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Nearest);

        var view = tab.View;
        var window = new PresentationWindow(view, fromCurrent ? view.CurrentPage : 0, display);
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
            ShowPrinting($"Printing {name}…", job.Cancel);
            var finished = await Task.Run(() => job.Print(document, name, pages));
            ShowMessage(finished ? $"Sent {name} to the printer" : $"Cancelled printing {name}");
        } catch (EngineException error) {
            await Dialogs.Message(Root.XamlRoot, "Printing failed", error.Message);
        } catch (ObjectDisposedException) {
            // The tab closed while it printed.
        } finally {
            ShowPrinting(null, null);
        }
    }

    private Action? _cancelPrint;

    /// <summary>Shows what is being printed, with a button to cancel it. Null hides it.</summary>
    private void ShowPrinting(string? text, Action? cancel)
    {
        PrintPanel.Visibility = text != null ? Visibility.Visible : Visibility.Collapsed;
        if (text != null) PrintText.Text = text;
        if (cancel != null && cancel != _cancelPrint) CancelPrintButton.IsEnabled = true;
        _cancelPrint = cancel;
    }

    private void OnCancelPrint(object sender, RoutedEventArgs e)
    {
        CancelPrintButton.IsEnabled = false;   // until the next print
        PrintText.Text = "Cancelling…";
        _cancelPrint?.Invoke();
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
        } else if ((App.Settings.RestoreSession || Program.RestoreSession) && !Program.Independent) {
            var session = App.Settings.Session.Select(entry => entry.Path).ToArray();
            var selected = session.ElementAtOrDefault(App.Settings.SessionIndex);
            await OpenFilesAsync(session.Where(File.Exists));
            if (FindTab(selected) is { } tab) Tabs.SelectedItem = tab;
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

    private async Task OpenLinkedFileAsync(string path, string place)
    {
        await OpenFilesAsync(new[] { path });
        if (place.Length > 0 && string.Equals(CurrentTab?.FilePath, path, StringComparison.OrdinalIgnoreCase)) CurrentView?.JumpToLink(place);
    }

    private TabViewItem? FindTab(string? path) => AllTabs.FirstOrDefault(
        tab => string.Equals((tab.Content as DocumentTab)?.FilePath, path, StringComparison.OrdinalIgnoreCase));

    private async Task OpenFileAsync(string path)
    {
        var fullPath = Path.GetFullPath(path);
        if (FindTab(fullPath) is { } existing) {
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
            await Dialogs.Message(Root.XamlRoot, $"Waddle can't open {name}", error.Message);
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

    public static string[]? ReadLabels(PdfDocument document, int count)
    {
        var labels = new string[count];
        for (var i = 0; i < count; ++i) labels[i] = document.GetPageLabel(i);
        return PageLabels.Useful(labels);
    }

    private static async Task MeasureInBackgroundAsync(DocumentTab tab, bool sizes)
    {
        var document = tab.View.Document;
        var before = tab.Pages;
        var count = before.Length;
        try {
            var (pages, labels) = await Task.Run(() => {
                var bounds = sizes ? Measure(document, count) : null;
                return (bounds, ReadLabels(document, count));
            });
            if (tab.Pages != before) return;   // the file was reloaded meanwhile, and measured again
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
        content.RecentFilesChanged += UpdateRecentMenu;
        content.View.ToolRequested += SetTool;
        content.View.KeepsTextBoxOpen = KeepsTextBoxOpen;
        content.View.TextBoxChanged += () => {
            if (content == CurrentTab) UpdateTextTools();
        };
        content.View.FileRequested += (path, place) => _ = OpenLinkedFileAsync(path, place);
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
        var reading = Tabs.SelectedItem;
        if (content.HasUnsavedWork) Tabs.SelectedItem = tab;   // so the user sees what the prompt is about
        if (!await content.MaybeSaveAsync()) return;
        if (_presentation?.Source == content.View) _presentation.End();
        content.StoreState();
        _closedFiles.Push(content.FilePath);
        if ((TabViewItem)Tabs.SelectedItem == tab && Tabs.TabItems.Contains(reading)) Tabs.SelectedItem = reading;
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
        args.Cancel = true;
        if (!await ConfirmCloseAsync()) return;
        SaveSession();
        Close();   // doesn't raise Closing, so this can't ask again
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

    private void SaveSession()
    {
        StoreTabStates();
        StorePlacement();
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
        _presentation?.End();
        foreach (var tab in AllTabs.ToArray()) (tab.Content as DocumentTab)?.Dispose();
        Tabs.TabItems.Clear();
    }

    private void OnTabChanged(object sender, SelectionChangedEventArgs e)
    {
        if (CurrentView is { } view) {
            CurrentTab!.ApplySidebarWidth();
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

        foreach (var item in _documentItems) item.IsEnabled = view != null;
        foreach (var item in _pdfItems) item.IsEnabled = pdf;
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
        _presentButton.IsEnabled = view != null;
        if (_textToolsFor == (view, _tool)) return;   // this runs while scrolling
        _textToolsFor = (view, _tool);
        UpdateTextTools();
    }

    private void UpdateColorButton()
    {
        var box = CurrentView?.BoxStyle;
        _colorButton.Visibility = CurrentView?.IsPdf == true && (_tool.HasColor() || box != null) ? Visibility.Visible : Visibility.Collapsed;
        _colorSwatch.Background = new SolidColorBrush(DocumentView.ToColor(box?.Color ?? _tool.Color()));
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

    private static async Task<StorageFile[]> DroppedFilesAsync(DragEventArgs e)
    {
        var deferral = e.GetDeferral();
        try {
            return (await e.DataView.GetStorageItemsAsync()).OfType<StorageFile>().ToArray();
        } finally {
            deferral.Complete();
        }
    }

    private async void OnDrop(object sender, DragEventArgs e)
    {
        if (!e.DataView.Contains(StandardDataFormats.StorageItems)) return;
        StorageFile[] files;
        try {
            files = await DroppedFilesAsync(e);
        } catch (Exception error) {   // any error of the program the files come from
            await Dialogs.Message(Root.XamlRoot, "Waddle can't open what you dropped", error.Message);
            return;
        }
        await OpenFilesAsync(files.Select(file => file.Path).Where(path => path.Length > 0));
        // Such as a mail attachment, or a file inside a zip.
        foreach (var file in files.Where(file => file.Path.Length == 0))
            await Dialogs.Message(Root.XamlRoot, $"Waddle can't open {file.Name}", "It isn't saved in a folder yet. Save it first, then open that copy.");
    }
}
