using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Waddle.Engine;
using Windows.System;
using Windows.UI.Core;

namespace Waddle;

public sealed partial class SearchBar : UserControl
{
    private static readonly TimeSpan s_typingDelay = TimeSpan.FromMilliseconds(250);

    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _typing;
    private DocumentView _view = null!;

    public SearchBar()
    {
        InitializeComponent();
        _typing = DispatcherQueue.CreateTimer();
        _typing.Interval = s_typingDelay;
        _typing.IsRepeating = false;
        _typing.Tick += (_, _) => StartSearch();
        MatchCase.IsChecked = App.Settings.SearchMatchCase;
        WholeWord.IsChecked = App.Settings.SearchWholeWord;
    }

    public event Action? Closed;

    public void Attach(DocumentView view)
    {
        _view = view;
        view.Search.ResultsChanged += UpdateCount;
    }

    public void Open()
    {
        Visibility = Visibility.Visible;
        Input.Focus(FocusState.Programmatic);
        Input.SelectAll();
    }

    public void Close()
    {
        _typing.Stop();
        Visibility = Visibility.Collapsed;
        _view.Search.Clear();
        Closed?.Invoke();
    }

    /// <summary>The document was reloaded, so the matches are for pages that may have changed or gone. The view stays where it is.</summary>
    public void Repeat()
    {
        if (Visibility == Visibility.Visible) StartSearch(showFirst: false);
    }

    public void Next()
    {
        if (_view.Search.Needle == Input.Text) _view.Search.Next();
        else StartSearch();
    }

    public void Previous()
    {
        if (_view.Search.Needle == Input.Text) _view.Search.Previous();
        else StartSearch();
    }

    private void StartSearch(bool showFirst = true)
    {
        _typing.Stop();
        var options = new SearchOptions(MatchCase.IsChecked == true, WholeWord.IsChecked == true);
        _view.Search.Start(Input.Text, _view.CurrentPage, options, showFirst);
    }

    private void UpdateCount()
    {
        var search = _view.Search;
        var found = search.Matches.Count;
        var suffix = search.Running ? "…" : "";
        if (search.Needle.Length == 0) Count.Text = "";
        else if (found == 0) Count.Text = search.Running ? "Searching…" : "No matches";
        else Count.Text = $"{search.CurrentIndex + 1} of {found}{suffix}";
    }

    private void OnTextChanged(object sender, TextChangedEventArgs e)
    {
        _typing.Stop();
        if (Visibility == Visibility.Visible) _typing.Start();   // this can arrive after Escape closed the bar
    }

    // The text box would change the case of the selected text.
    private void OnInputPreviewKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key != VirtualKey.F3 || !IsShiftDown) return;
        Previous();
        e.Handled = true;
    }

    private static bool IsShiftDown =>
        InputKeyboardSource.GetKeyStateForCurrentThread(VirtualKey.Shift).HasFlag(CoreVirtualKeyStates.Down);

    private void OnInputKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == VirtualKey.Enter) {
            if (IsShiftDown) Previous();
            else Next();
            e.Handled = true;
        } else if (e.Key == VirtualKey.Escape) {
            Close();
            e.Handled = true;
        }
    }

    private void OnOptionChanged(object sender, RoutedEventArgs e)
    {
        App.Settings.SearchMatchCase = MatchCase.IsChecked == true;
        App.Settings.SearchWholeWord = WholeWord.IsChecked == true;
        StartSearch();
    }

    private void OnNext(object sender, RoutedEventArgs e) => Next();
    private void OnPrevious(object sender, RoutedEventArgs e) => Previous();
    private void OnClose(object sender, RoutedEventArgs e) => Close();
}
