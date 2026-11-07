using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Waddle.Engine;
using Windows.UI;

namespace Waddle;

public enum SavePromptResult
{
    Save,
    Discard,
    Cancel,
}

public enum NoteEditResult
{
    Save,
    Delete,
    Cancel,
}

/// <summary>
/// The app's dialogs. WinUI can only show one ContentDialog per window, so a second one while the
/// first is open would throw. Showing them through here queues them instead.
/// </summary>
internal static class Dialogs
{
    private static readonly SemaphoreSlim s_oneAtATime = new(1, 1);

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

    public static async Task Error(XamlRoot root, string title, string message) =>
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
        var result = await Show(new ContentDialog {
            Title = title,
            Content = box,
            PrimaryButtonText = "OK",
            CloseButtonText = "Cancel",
        }, root);
        return result == ContentDialogResult.Primary ? box.Text : null;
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
        var result = await Show(new ContentDialog {
            Title = title,
            Content = box,
            PrimaryButtonText = "OK",
            CloseButtonText = "Cancel",
        }, root);
        return result == ContentDialogResult.Primary && !double.IsNaN(box.Value) ? box.Value : null;
    }

    public static async Task<string?> Color(XamlRoot root, string title, string hex)
    {
        var color = RgbColor.Parse(hex);
        var picker = new ColorPicker {
            IsAlphaEnabled = false,
            Color = Windows.UI.Color.FromArgb(255, (byte)(color.R * 255), (byte)(color.G * 255), (byte)(color.B * 255)),
        };
        var result = await Show(new ContentDialog {
            Title = title,
            Content = picker,
            PrimaryButtonText = "OK",
            CloseButtonText = "Cancel",
        }, root);
        return result == ContentDialogResult.Primary ? ToHex(picker.Color) : null;
    }

    private static string ToHex(Color color) => $"#{color.R:X2}{color.G:X2}{color.B:X2}";

    /// <returns>The new text, or null if nothing should change.</returns>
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

    public static async Task ShowPanel(XamlRoot root, string title, UIElement content, string closeText = "Close") =>
        await Show(new ContentDialog { Title = title, Content = content, CloseButtonText = closeText, DefaultButton = ContentDialogButton.Close }, root);

    public static async Task<bool> ShowForm(XamlRoot root, string title, UIElement content) =>
        await Show(new ContentDialog {
            Title = title,
            Content = content,
            PrimaryButtonText = "OK",
            CloseButtonText = "Cancel",
        }, root) == ContentDialogResult.Primary;
}
