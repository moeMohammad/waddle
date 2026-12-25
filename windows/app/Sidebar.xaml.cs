using System.ComponentModel;
using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Waddle.Engine;

namespace Waddle;

/// <summary>One page in the thumbnail list. Bound from XAML, so it has to be public.</summary>
public sealed class ThumbnailItem(int page, string label, double height) : INotifyPropertyChanged
{
    private ImageSource? _image;

    public event PropertyChangedEventHandler? PropertyChanged;

    public int Page { get; } = page;
    public string Label { get; } = label;
    public double ImageWidth => Sidebar.ThumbnailWidth;
    public double ImageHeight { get; } = height;

    public ImageSource? Image
    {
        get => _image;
        set {
            _image = value;
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Image)));
        }
    }

    /// <summary>Advanced when the last render asked for is no longer wanted: an edit made it stale, or
    /// the thumbnail scrolled away. The queue then skips it. Internal, because the XAML compiler would
    /// otherwise try to use its type.</summary>
    internal RenderGeneration Renders { get; } = new();
}

public sealed class AnnotationRow(ListedAnnotation item)
{
    internal ListedAnnotation Item { get; } = item;   // internal, or the XAML compiler tries to generate setters for it
    public string Heading { get; } = $"{AnnotationType.DisplayName(item.Info.Type)}, page {item.PageLabel}";
    public string Detail { get; } = AnnotationExport.Simplified(item.Info.Contents.Length > 0 ? item.Info.Contents : item.Info.Quoted);
}

public sealed class OutlineEntry(OutlineItem item)
{
    public OutlineItem Item { get; } = item;
    public override string ToString() => Item.Title;
}

public sealed class BookmarkEntry(int page, string label)
{
    public int Page { get; } = page;
    public override string ToString() => $"Page {label}";
}

public sealed partial class Sidebar : UserControl
{
    internal const double ThumbnailWidth = 170;
    private const double MaxThumbnailPixels = 4096;   // the height of a very tall page's image, which is then stretched

    private readonly HashSet<ThumbnailItem> _realized = [];
    private List<ThumbnailItem> _items = [];
    private DocumentTab _tab = null!;
    private bool _outlineLoaded;
    private bool _annotationsStale = true;
    private int _annotationLoads;

    public Sidebar()
    {
        InitializeComponent();
    }

    private DocumentView View => _tab.View;

    public void Attach(DocumentTab tab)
    {
        _tab = tab;
        ReloadPages();
        ReloadBookmarks();
    }

    /// <summary>The pages changed, as after a reload or once the big-document measuring ends.</summary>
    public void ReloadPages()
    {
        foreach (var item in _realized) item.Renders.Advance();
        _realized.Clear();
        var count = _tab.Pages.Length;
        _items = new List<ThumbnailItem>(count);
        for (var page = 0; page < count; ++page) {
            var bounds = _tab.Pages[page];
            _items.Add(new ThumbnailItem(page, _tab.PageLabel(page), ThumbnailWidth * bounds.Height / bounds.Width));
        }
        Thumbnails.ItemsSource = _items;
        _outlineLoaded = false;
        _annotationsStale = true;
        ShowSection();
    }

    public void SetCurrentPage(int page)
    {
        if (page < 0 || page >= _items.Count || Thumbnails.SelectedIndex == page) return;
        Thumbnails.SelectedIndex = page;
        if (Showing(PagesSection)) Thumbnails.ScrollIntoView(_items[page]);
    }

    /// <summary>A page's annotations changed. -1 means every page.</summary>
    public void OnAnnotationsChanged(int page)
    {
        foreach (var item in _realized.ToArray())
            if (page < 0 || item.Page == page) RequestThumbnail(item);
        _annotationsStale = true;
        if (Showing(NotesSection)) _ = LoadAnnotationsAsync();
    }

    private void OnSectionChanged(SelectorBar sender, SelectorBarSelectionChangedEventArgs args)
    {
        ShowSection();
        // The page may have changed while the list was hidden.
        if (Showing(PagesSection) && Thumbnails.SelectedItem is { } item) Thumbnails.ScrollIntoView(item);
    }

    private void ShowSection()
    {
        var pages = Showing(PagesSection);
        var outline = Showing(OutlineSection);
        var marks = Showing(MarksSection);
        var notes = Showing(NotesSection);

        Thumbnails.Visibility = Show(pages);
        NotesPanel.Visibility = Show(notes);
        Bookmarks.Visibility = Show(marks && Bookmarks.Items.Count > 0);
        NoBookmarks.Visibility = Show(marks && Bookmarks.Items.Count == 0);

        if (outline) _ = LoadOutlineAsync();
        else {
            Outline.Visibility = Visibility.Collapsed;
            NoOutline.Visibility = Visibility.Collapsed;
        }
        if (notes && _annotationsStale) _ = LoadAnnotationsAsync();
    }

    // Not IsSelected: it's stale while SelectionChanged runs, which left two sections showing.
    private bool Showing(SelectorBarItem section) => ReferenceEquals(Sections.SelectedItem, section);

    private static Visibility Show(bool on) => on ? Visibility.Visible : Visibility.Collapsed;

    // ---- Thumbnails ----------------------------------------------------------------------

    private void OnThumbnailContainerChanging(ListViewBase sender, ContainerContentChangingEventArgs args)
    {
        if (args.Item is not ThumbnailItem item) return;
        if (args.InRecycleQueue) {
            // Off screen again, so give the memory back.
            _realized.Remove(item);
            item.Renders.Advance();
            item.Image = null;
            return;
        }
        _realized.Add(item);
        if (item.Image == null) RequestThumbnail(item);
    }

    private void RequestThumbnail(ThumbnailItem item)
    {
        item.Renders.Advance();
        var request = item.Renders.Value;
        var document = View.Document;
        var bounds = _tab.Pages[item.Page];
        var scale = Math.Min(ThumbnailWidth * (XamlRoot?.RasterizationScale ?? 1) / bounds.Width, MaxThumbnailPixels / bounds.Height);
        var render = new RenderRequest(document.Uid, item.Page, bounds, scale, 0, false);
        RenderQueue.Shared.Enqueue(document, render, RenderPriority.Nearby, item.Renders,
            image => DispatcherQueue.TryEnqueue(() => {
                if (image != null && item.Renders.Value == request) item.Image = ToBitmap(image);
            }),
            () => { });
    }

    private static WriteableBitmap ToBitmap(RenderedImage image)
    {
        var bitmap = new WriteableBitmap(image.Width, image.Height);
        using (var stream = bitmap.PixelBuffer.AsStream()) stream.Write(image.Pixels);
        bitmap.Invalidate();
        return bitmap;
    }

    private void OnThumbnailClick(object sender, ItemClickEventArgs e)
    {
        if (e.ClickedItem is ThumbnailItem item) View.JumpToPage(item.Page);
    }

    // ---- Outline -------------------------------------------------------------------------

    private async Task LoadOutlineAsync()
    {
        if (!_outlineLoaded) {
            var document = View.Document;
            OutlineItem[] items;
            try {
                items = await Task.Run(document.GetOutline);
            } catch (Exception e) when (e is EngineException or ObjectDisposedException) {
                items = [];
            }
            _outlineLoaded = true;
            Outline.RootNodes.Clear();
            foreach (var item in items) Outline.RootNodes.Add(ToNode(item));
        }
        if (!Showing(OutlineSection)) return;
        Outline.Visibility = Show(Outline.RootNodes.Count > 0);
        NoOutline.Visibility = Show(Outline.RootNodes.Count == 0);
    }

    private static TreeViewNode ToNode(OutlineItem item)
    {
        var node = new TreeViewNode { Content = new OutlineEntry(item) };
        foreach (var child in item.Children) node.Children.Add(ToNode(child));
        return node;
    }

    private void OnOutlineInvoked(TreeView sender, TreeViewItemInvokedEventArgs args)
    {
        if (args.InvokedItem is not TreeViewNode { Content: OutlineEntry entry } || entry.Item.Page < 0) return;
        View.JumpToLocation(entry.Item.Page, entry.Item.X ?? float.NaN, entry.Item.Y ?? float.NaN);
    }

    // ---- Bookmarks -----------------------------------------------------------------------

    public void ReloadBookmarks()
    {
        Bookmarks.ItemsSource = _tab.Bookmarks.Select(page => new BookmarkEntry(page, _tab.PageLabel(page))).ToList();
        ShowSection();
    }

    private void OnBookmarkClick(object sender, ItemClickEventArgs e)
    {
        if (e.ClickedItem is BookmarkEntry entry) View.JumpToPage(entry.Page);
    }

    // ---- Annotations ---------------------------------------------------------------------

    private async Task LoadAnnotationsAsync()
    {
        _annotationsStale = false;
        var load = ++_annotationLoads;
        var items = await _tab.ListAnnotationsAsync();
        if (load != _annotationLoads) return;   // a later change is being read
        Annotations.ItemsSource = items.Select(item => new AnnotationRow(item)).ToList();
        ExportButton.IsEnabled = items.Count > 0;
    }

    private void OnAnnotationClick(object sender, ItemClickEventArgs e)
    {
        if (e.ClickedItem is not AnnotationRow row) return;
        var index = CurrentIndex(row);
        if (index >= 0) View.RevealAnnotation(row.Item.Page, index, row.Item.Info.Rect);
    }

    /// <summary>
    /// The row's annotation by its contents, or -1 if it's gone. The list is read again in the background, so
    /// until that ends an earlier change on the page can have moved the index.
    /// </summary>
    private int CurrentIndex(AnnotationRow row)
    {
        var wanted = row.Item.Info with { Quoted = "" };
        try {
            var found = Array.Find(View.Document.GetAnnotations(row.Item.Page), item => item with { Index = wanted.Index } == wanted);
            return found?.Index ?? -1;
        } catch (EngineException) {
            return -1;   // the page is gone
        }
    }

    private void OnAnnotationRightTapped(object sender, Microsoft.UI.Xaml.Input.RightTappedRoutedEventArgs e)
    {
        if ((e.OriginalSource as FrameworkElement)?.DataContext is not AnnotationRow row) return;
        var delete = new MenuFlyoutItem { Text = "Delete" };
        delete.Click += (_, _) => {
            var index = CurrentIndex(row);
            if (index >= 0) View.DeleteAnnotation(row.Item.Page, index);
        };
        var menu = new MenuFlyout();
        menu.Items.Add(delete);
        menu.ShowAt(Annotations, e.GetPosition(Annotations));
    }

    private void OnExport(object sender, RoutedEventArgs e) => _ = _tab.ExportAnnotationsAsync();
}
