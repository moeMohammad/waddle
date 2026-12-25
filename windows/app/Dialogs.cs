using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Windows.UI;

namespace Waddle;

public enum SavePromptResult
{
    Save,
    Discard,
    Cancel,
}

public enum OverwriteChoice
{
    Overwrite,
    SaveAs,
    Cancel,
}

public enum NoteEditResult
{
    Save,
    Delete,
    Cancel,
}

public enum UpdateChoice
{
    Install,
    OpenDownloadPage,
    Skip,
    Later,
}

/// <summary>
/// The app's dialogs. WinUI can only show one ContentDialog per window, so a second one while the
/// first is open would throw. Showing them through here queues them instead.
/// </summary>
internal static class Dialogs
{
    private static readonly SemaphoreSlim s_oneAtATime = new(1, 1);

    /// <summary>True while a dialog shown through here is open (or about to open).</summary>
    public static bool IsOpen => s_oneAtATime.CurrentCount == 0;

    private static async Task<ContentDialogResult> Show(ContentDialog dialog, XamlRoot root)
    {
        dialog.XamlRoot = root;
        dialog.DefaultButton = dialog.DefaultButton == ContentDialogButton.None ? ContentDialogButton.Primary : dialog.DefaultButton;
        await s_oneAtATime.WaitAsync();
        try {
            return await dialog.ShowAsync();
        } finally {
            s_oneAtATime.Release();
        }
    }

    public static async Task Message(XamlRoot root, string title, string message) =>
        await Show(new ContentDialog { Title = title, Content = message, CloseButtonText = "OK", DefaultButton = ContentDialogButton.Close }, root);

    public static async Task<bool> Confirm(XamlRoot root, string title, string message, string action) =>
        await Show(new ContentDialog {
            Title = title,
            Content = new TextBlock { Text = message, TextWrapping = TextWrapping.Wrap },
            PrimaryButtonText = action,
            CloseButtonText = "Cancel",
            DefaultButton = ContentDialogButton.Close,
        }, root) == ContentDialogResult.Primary;

    public static async Task<string?> Password(XamlRoot root, string message)
    {
        var box = new PasswordBox { PlaceholderText = "Password" };
        var content = new StackPanel { Spacing = 12 };
        content.Children.Add(new TextBlock { Text = message, TextWrapping = TextWrapping.Wrap });
        content.Children.Add(box);
        var result = await Show(new ContentDialog {
            Title = "Password required",
            Content = content,
            PrimaryButtonText = "Open",
            CloseButtonText = "Cancel",
        }, root);
        return result == ContentDialogResult.Primary ? box.Password : null;
    }

    public static async Task<string?> Text(XamlRoot root, string title, string label)
    {
        var box = new TextBox { Header = label };
        return await ShowForm(root, title, box) ? box.Text : null;
    }

    public static async Task<double?> Number(XamlRoot root, string title, string label, double value, double minimum, double maximum)
    {
        var box = new NumberBox {
            Header = label,
            Value = value,
            Minimum = minimum,
            Maximum = maximum,
            SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Inline,
            SmallChange = 1,
        };
        return await ShowForm(root, title, box) && !double.IsNaN(box.Value) ? box.Value : null;
    }

    public static async Task<string?> Color(XamlRoot root, string title, string hex)
    {
        var picker = new ColorPicker { IsAlphaEnabled = false, Color = DocumentView.ToColor(hex) };
        return await ShowForm(root, title, picker) ? ToHex(picker.Color) : null;
    }

    private static string ToHex(Color color) => $"#{color.R:X2}{color.G:X2}{color.B:X2}";

    public static async Task<(NoteEditResult Result, string Text)> EditNote(XamlRoot root, string title, string text, bool canDelete)
    {
        var box = new TextBox {
            Text = text,
            AcceptsReturn = true,
            TextWrapping = TextWrapping.Wrap,
            MinWidth = 360,
            MinHeight = 180,
        };
        var dialog = new ContentDialog {
            Title = title,
            Content = box,
            PrimaryButtonText = "Save",
            CloseButtonText = "Cancel",
        };
        if (canDelete) dialog.SecondaryButtonText = "Delete";
        var result = await Show(dialog, root);
        var edited = box.Text.ReplaceLineEndings("\n");   // as stored, so opening and saving changes nothing
        return result switch {
            ContentDialogResult.Primary => (NoteEditResult.Save, edited),
            ContentDialogResult.Secondary => (NoteEditResult.Delete, edited),
            _ => (NoteEditResult.Cancel, edited),
        };
    }

    public static async Task<SavePromptResult> UnsavedChanges(XamlRoot root, string name)
    {
        var result = await Show(new ContentDialog {
            Title = "Unsaved annotations",
            Content = new TextBlock { Text = $"“{name}” has unsaved annotations. Save them before closing?", TextWrapping = TextWrapping.Wrap },
            PrimaryButtonText = "Save",
            SecondaryButtonText = "Discard",
            CloseButtonText = "Cancel",
        }, root);
        return result switch {
            ContentDialogResult.Primary => SavePromptResult.Save,
            ContentDialogResult.Secondary => SavePromptResult.Discard,
            _ => SavePromptResult.Cancel,
        };
    }

    public static async Task<OverwriteChoice> ChangedOnDisk(XamlRoot root, string name)
    {
        var result = await Show(new ContentDialog {
            Title = "The file has changed",
            Content = new TextBlock {
                Text = $"Another program has changed “{name}” since Waddle opened it. Overwriting it replaces that version with this one.",
                TextWrapping = TextWrapping.Wrap,
            },
            PrimaryButtonText = "Overwrite",
            SecondaryButtonText = "Save As…",
            CloseButtonText = "Cancel",
            DefaultButton = ContentDialogButton.Close,
        }, root);
        return result switch {
            ContentDialogResult.Primary => OverwriteChoice.Overwrite,
            ContentDialogResult.Secondary => OverwriteChoice.SaveAs,
            _ => OverwriteChoice.Cancel,
        };
    }

    /// <param name="cannotInstallReason">Null if this copy can update itself. Otherwise the dialog
    /// offers the download page instead, and says why.</param>
    public static async Task<UpdateChoice> UpdateAvailable(XamlRoot root, string version, string currentVersion, string notes, string? cannotInstallReason)
    {
        var content = new StackPanel { Spacing = 12, MinWidth = 420, MaxWidth = 560 };
        content.Children.Add(new TextBlock { Text = $"Waddle {version} is available. You have {currentVersion}.", TextWrapping = TextWrapping.Wrap });
        if (cannotInstallReason != null) {
            content.Children.Add(new TextBlock {
                Text = cannotInstallReason,
                TextWrapping = TextWrapping.Wrap,
                Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"],
            });
        }
        if (notes.Length > 0) {
            content.Children.Add(new ScrollViewer {
                MaxHeight = 320,
                Content = new TextBlock { Text = notes, TextWrapping = TextWrapping.Wrap, IsTextSelectionEnabled = true },
            });
        }
        var result = await Show(new ContentDialog {
            Title = "Update Available",
            Content = content,
            PrimaryButtonText = cannotInstallReason == null ? "Install and Restart" : "Open Download Page",
            SecondaryButtonText = "Skip This Version",
            CloseButtonText = "Later",
        }, root);
        return result switch {
            ContentDialogResult.Primary => cannotInstallReason == null ? UpdateChoice.Install : UpdateChoice.OpenDownloadPage,
            ContentDialogResult.Secondary => UpdateChoice.Skip,
            _ => UpdateChoice.Later,
        };
    }

    /// <summary>
    /// Shows a progress dialog with a Cancel button and returns at once. <paramref name="cancelled"/>
    /// runs, perhaps twice, if the user closes it; <see cref="ProgressDialog.Finish"/> closes it without that.
    /// </summary>
    public static ProgressDialog Progress(XamlRoot root, string title, string message, Action cancelled)
    {
        var progress = new ProgressDialog(title, message);
        // At once, not when the dialog has gone: the work could finish in between.
        progress.Dialog.Closing += (_, _) => {
            if (!progress.IsFinished) cancelled();
        };
        _ = RunProgressAsync(progress, root, cancelled);
        return progress;
    }

    private static async Task RunProgressAsync(ProgressDialog progress, XamlRoot root, Action cancelled)
    {
        await Show(progress.Dialog, root);
        if (!progress.IsFinished) cancelled();   // its window closed, which doesn't raise Closing
    }

    public static async Task ShowPanel(XamlRoot root, string title, UIElement content) =>
        await Show(new ContentDialog { Title = title, Content = content, CloseButtonText = "Close", DefaultButton = ContentDialogButton.Close }, root);

    public static async Task<bool> ShowForm(XamlRoot root, string title, UIElement content) =>
        await Show(new ContentDialog {
            Title = title,
            Content = content,
            PrimaryButtonText = "OK",
            CloseButtonText = "Cancel",
        }, root) == ContentDialogResult.Primary;
}

/// <summary>A dialog with a progress bar and a Cancel button. See <see cref="Dialogs.Progress"/>.</summary>
internal sealed class ProgressDialog
{
    private const double BytesPerMegabyte = 1024 * 1024;

    private readonly ProgressBar _bar = new() { Minimum = 0, Maximum = 1, IsIndeterminate = true };
    private readonly TextBlock _detail = new();

    public ProgressDialog(string title, string message)
    {
        var panel = new StackPanel { Spacing = 12, MinWidth = 360 };
        panel.Children.Add(new TextBlock { Text = message, TextWrapping = TextWrapping.Wrap });
        panel.Children.Add(_bar);
        panel.Children.Add(_detail);
        Dialog = new ContentDialog { Title = title, Content = panel, CloseButtonText = "Cancel", DefaultButton = ContentDialogButton.Close };
        // Finish may come while the dialog still waits behind another one.
        Dialog.Opened += (_, _) => {
            if (IsFinished) Dialog.Hide();
        };
    }

    public ContentDialog Dialog { get; }
    public bool IsFinished { get; private set; }

    public void Report(long done, long total)
    {
        _bar.IsIndeterminate = false;
        _bar.Value = (double)done / total;
        _detail.Text = $"{done / BytesPerMegabyte:F1} MB of {total / BytesPerMegabyte:F1} MB";
    }

    public void Finish()
    {
        IsFinished = true;
        Dialog.Hide();
    }
}
