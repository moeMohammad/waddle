using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;

namespace Waddle;

/// <summary>The small bar next to a highlight, underline or strike-out that was clicked: other colours, and a button to remove it.</summary>
public sealed partial class MarkupBar : UserControl
{
    private const double DotSize = 16;

    // The same as in the Linux app.
    private static readonly (string Color, string Name)[] s_colors = [
        ("#FFEB3B", "Yellow"), ("#A5E65A", "Green"), ("#7FDBFF", "Blue"), ("#FF9EC4", "Pink"), ("#FFB74D", "Orange"), ("#E53935", "Red"),
    ];

    public MarkupBar()
    {
        InitializeComponent();
        foreach (var (color, name) in s_colors) {
            var dot = new Ellipse {
                Width = DotSize, Height = DotSize,
                Fill = new SolidColorBrush(DocumentView.ToColor(color)),
                Stroke = new SolidColorBrush(Windows.UI.Color.FromArgb(110, 128, 128, 128)),
            };
            var button = new ToggleButton {
                Content = dot, Tag = color, Padding = new Thickness(6), BorderThickness = new Thickness(0),
                Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent), AllowFocusOnInteraction = false, IsTabStop = false,
            };
            AutomationProperties.SetName(button, name);
            ToolTipService.SetToolTip(button, name);
            button.Click += (_, _) => ColorChosen?.Invoke(color);
            Colors.Children.Add(button);
        }
    }

    public event Action<string>? ColorChosen;

    public event Action? RemoveClicked;

    /// <param name="removeText">Such as "Remove Highlight".</param>
    public void Show(string removeText, string color)
    {
        RemoveLabel.Text = removeText;
        AutomationProperties.SetName(RemoveButton, removeText);
        ToolTipService.SetToolTip(RemoveButton, removeText + " (Delete)");
        foreach (var button in Colors.Children.OfType<ToggleButton>())
            button.IsChecked = string.Equals((string)button.Tag, color, StringComparison.OrdinalIgnoreCase);
    }

    private void OnRemove(object sender, RoutedEventArgs e) => RemoveClicked?.Invoke();
}
