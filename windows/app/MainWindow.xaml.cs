using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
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

    private static readonly string[] s_fileTypes = [".pdf", ".epub", ".xps", ".cbz", ".fb2"];

    private readonly string[] _initialFiles;
    private readonly SemaphoreSlim _openLock = new(1, 1);   // only one dialog can show at a time
    private readonly List<ToggleMenuFlyoutItem> _toggles = [];
    private ToggleMenuFlyoutItem _twoPageItem = null!;
    private ToggleMenuFlyoutItem _darkItem = null!;

    public MainWindow(string[] initialFiles)
    {
        _initialFiles = initialFiles;
        InitializeComponent();
        AppWindow.SetIcon(Path.Combine(AppContext.BaseDirectory, "Assets", "waddle.ico"));
        BuildMenus();
        Closed += (_, _) => CloseAllTabs();
        UpdateState();
    }

    private DocumentView? CurrentView => (Tabs.SelectedItem as TabViewItem)?.Content as DocumentView;

    private void BuildMenus()
    {
        var file = AddMenu("File");
        AddItem(file, "Open…", VirtualKey.O, VirtualKeyModifiers.Control, () => _ = PickFilesAsync());
        AddItem(file, "Close Tab", VirtualKey.W, VirtualKeyModifiers.Control, () => {
            if (Tabs.SelectedItem is TabViewItem tab) CloseTab(tab);
        });
        file.Items.Add(new MenuFlyoutSeparator());
        AddItem(file, "Quit", VirtualKey.Q, VirtualKeyModifiers.Control, Close);

        var view = AddMenu("View");
        AddViewItem(view, "Zoom In", EqualsKey, VirtualKeyModifiers.Control, v => v.ZoomIn());
        AddViewItem(view, "Zoom Out", MinusKey, VirtualKeyModifiers.Control, v => v.ZoomOut());
        AddViewItem(view, "Actual Size", VirtualKey.Number0, VirtualKeyModifiers.Control, v => v.ZoomToActualSize());
        AddViewItem(view, "Fit Width", VirtualKey.Number1, VirtualKeyModifiers.Control, v => v.FitWidth());
        AddViewItem(view, "Fit Page", VirtualKey.Number2, VirtualKeyModifiers.Control, v => v.FitPage());
        _twoPageItem = AddToggle(view, "Two Pages", VirtualKey.Number3, VirtualKeyModifiers.Control, (v, on) => v.SetTwoPage(on));
        view.Items.Add(new MenuFlyoutSeparator());
        AddViewItem(view, "Rotate Right", VirtualKey.R, VirtualKeyModifiers.Control, v => v.Rotate(90));
        AddViewItem(view, "Rotate Left", VirtualKey.R, VirtualKeyModifiers.Control | VirtualKeyModifiers.Shift, v => v.Rotate(-90));
        view.Items.Add(new MenuFlyoutSeparator());
        _darkItem = AddToggle(view, "Dark Pages", VirtualKey.D, VirtualKeyModifiers.Control, (v, on) => v.SetDarkPages(on));
        AddItem(view, "Full Screen", VirtualKey.F11, VirtualKeyModifiers.None, ToggleFullScreen);

        var go = AddMenu("Go");
        AddViewItem(go, "First Page", VirtualKey.Home, VirtualKeyModifiers.Control, v => v.GoToFirstPage());
        AddViewItem(go, "Last Page", VirtualKey.End, VirtualKeyModifiers.Control, v => v.GoToLastPage());
        go.Items.Add(new MenuFlyoutSeparator());
        AddItem(go, "Next Tab", VirtualKey.Tab, VirtualKeyModifiers.Control, () => CycleTab(1));
        AddItem(go, "Previous Tab", VirtualKey.Tab, VirtualKeyModifiers.Control | VirtualKeyModifiers.Shift, () => CycleTab(-1));
    }

    private MenuBarItem AddMenu(string title)
    {
        var menu = new MenuBarItem { Title = title };
        Menu.Items.Add(menu);
        return menu;
    }

    private static void AddItem(MenuBarItem menu, string text, VirtualKey key, VirtualKeyModifiers modifiers, Action action)
    {
        var item = new MenuFlyoutItem { Text = text };
        item.KeyboardAccelerators.Add(new KeyboardAccelerator { Key = key, Modifiers = modifiers });
        item.Click += (_, _) => action();
        menu.Items.Add(item);
    }

    private void AddViewItem(MenuBarItem menu, string text, VirtualKey key, VirtualKeyModifiers modifiers, Action<DocumentView> action) =>
        AddItem(menu, text, key, modifiers, () => {
            if (CurrentView is { } view) action(view);
        });

    private ToggleMenuFlyoutItem AddToggle(MenuBarItem menu, string text, VirtualKey key, VirtualKeyModifiers modifiers,
                                           Action<DocumentView, bool> action)
    {
        var item = new ToggleMenuFlyoutItem { Text = text };
        item.KeyboardAccelerators.Add(new KeyboardAccelerator { Key = key, Modifiers = modifiers });
        item.Click += (_, _) => {
            if (CurrentView is { } view) action(view, item.IsChecked);
        };
        menu.Items.Add(item);
        _toggles.Add(item);
        return item;
    }

    private void ToggleFullScreen() =>
        AppWindow.SetPresenter(AppWindow.Presenter.Kind == AppWindowPresenterKind.FullScreen
            ? AppWindowPresenterKind.Default
            : AppWindowPresenterKind.FullScreen);

    private void CycleTab(int step)
    {
        var count = Tabs.TabItems.Count;
        if (count > 1) Tabs.SelectedIndex = (Tabs.SelectedIndex + step + count) % count;
    }

    private async void OnRootLoaded(object sender, RoutedEventArgs e)
    {
        if (_initialFiles.Length > 0) await OpenFilesAsync(_initialFiles);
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
        var existing = Tabs.TabItems.OfType<TabViewItem>().FirstOrDefault(
            tab => string.Equals((tab.Content as DocumentView)?.FilePath, fullPath, StringComparison.OrdinalIgnoreCase));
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
            var pages = await Task.Run(() => FirstMeasure(opened));
            AddTab(document, pages, name);
        } catch (EngineException error) {
            document?.Dispose();
            await ShowErrorAsync($"Waddle can't open {name}", error.Message);
        }
    }

    private async Task<bool> UnlockAsync(PdfDocument document, string name)
    {
        if (!document.NeedsPassword) return true;
        var message = $"{name} is protected by a password.";
        while (true) {
            var password = await AskPasswordAsync(message);
            if (password == null) return false;
            if (await Task.Run(() => document.Authenticate(password))) return true;
            message = "That password isn't right. Try again.";
        }
    }

    /// <summary>
    /// Big documents start with every page the size of the first, and <see cref="MeasureAllAsync"/>
    /// corrects that afterwards, because measuring each page can take seconds.
    /// </summary>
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

    private static PageBounds[] Measure(PdfDocument document, int count)
    {
        var pages = new PageBounds[count];
        for (var i = 0; i < count; ++i) pages[i] = document.GetPageBounds(i);
        return pages;
    }

    private static async Task MeasureAllAsync(PdfDocument document, DocumentView view, int count)
    {
        try {
            view.UpdatePageSizes(await Task.Run(() => Measure(document, count)));
        } catch (ObjectDisposedException) {
            // The tab was closed first, so nobody needs the sizes.
        }
    }

    private void AddTab(PdfDocument document, PageBounds[] pages, string name)
    {
        var view = new DocumentView(document, pages);
        view.StateChanged += () => {
            if (view == CurrentView) UpdateState();
        };
        var tab = new TabViewItem {
            Header = new TextBlock { Text = name, VerticalAlignment = VerticalAlignment.Center },
            Content = view,
            IconSource = new SymbolIconSource { Symbol = Symbol.Document },
            // TabViewItem centres its content by default, which would shrink the view to nothing.
            HorizontalContentAlignment = HorizontalAlignment.Stretch,
            VerticalContentAlignment = VerticalAlignment.Stretch,
        };
        ToolTipService.SetToolTip(tab, document.Path);
        Tabs.TabItems.Add(tab);
        Tabs.SelectedItem = tab;
        view.Focus(FocusState.Programmatic);
        if (pages.Length > BackgroundMeasureThreshold) _ = MeasureAllAsync(document, view, pages.Length);
    }

    private void OnTabCloseRequested(TabView sender, TabViewTabCloseRequestedEventArgs args) => CloseTab(args.Tab);

    private void CloseTab(TabViewItem tab)
    {
        Tabs.TabItems.Remove(tab);
        (tab.Content as DocumentView)?.Dispose();
        UpdateState();
    }

    private void CloseAllTabs()
    {
        foreach (var tab in Tabs.TabItems.OfType<TabViewItem>().ToArray()) (tab.Content as DocumentView)?.Dispose();
        Tabs.TabItems.Clear();
    }

    private void OnTabChanged(object sender, SelectionChangedEventArgs e)
    {
        UpdateState();
        CurrentView?.Focus(FocusState.Programmatic);
    }

    private void UpdateState()
    {
        var view = CurrentView;
        Title = view != null ? $"{Path.GetFileName(view.FilePath)} - Waddle" : "Waddle";
        EmptyHint.Visibility = Tabs.TabItems.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        PageText.Text = view != null ? $"Page {view.CurrentPage + 1} of {view.PageCount}" : "";
        ZoomText.Text = view != null ? $"{view.Zoom:P0}" : "";
        foreach (var toggle in _toggles) toggle.IsEnabled = view != null;
        _twoPageItem.IsChecked = view?.TwoPage ?? false;
        _darkItem.IsChecked = view?.DarkPages ?? false;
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

    private async Task<string?> AskPasswordAsync(string message)
    {
        var box = new PasswordBox { PlaceholderText = "Password" };
        var content = new StackPanel { Spacing = 12 };
        content.Children.Add(new TextBlock { Text = message, TextWrapping = TextWrapping.Wrap });
        content.Children.Add(box);
        var dialog = new ContentDialog {
            Title = "Password required",
            Content = content,
            PrimaryButtonText = "Open",
            CloseButtonText = "Cancel",
            DefaultButton = ContentDialogButton.Primary,
            XamlRoot = Root.XamlRoot,
        };
        return await dialog.ShowAsync() == ContentDialogResult.Primary ? box.Password : null;
    }

    private async Task ShowErrorAsync(string title, string message)
    {
        var dialog = new ContentDialog {
            Title = title,
            Content = message,
            CloseButtonText = "OK",
            XamlRoot = Root.XamlRoot,
        };
        await dialog.ShowAsync();
    }
}
