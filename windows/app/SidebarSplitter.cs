using Microsoft.UI;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.System;

namespace Waddle;

/// <summary>The edge of the sidebar, which can be dragged to resize it. A double click gives it its usual width.</summary>
public sealed partial class SidebarSplitter : ContentControl
{
    private const double KeyStep = 16;

    private double _pressedAt;
    private double _widthBefore;

    public SidebarSplitter()
    {
        Width = 8;
        Margin = new Thickness(-4, 0, -4, 0);   // over the line between the sidebar and the page, without taking room
        IsTabStop = true;
        UseSystemFocusVisuals = true;
        HorizontalContentAlignment = HorizontalAlignment.Stretch;
        VerticalContentAlignment = VerticalAlignment.Stretch;
        Content = new Border { Background = new SolidColorBrush(Colors.Transparent) };   // or presses go through it
        ProtectedCursor = InputSystemCursor.Create(InputSystemCursorShape.SizeWestEast);
        AutomationProperties.SetName(this, "Sidebar width");
        PointerPressed += OnPressed;
        PointerMoved += OnMoved;
        PointerReleased += OnReleased;
        PointerCaptureLost += OnReleased;
        DoubleTapped += (_, _) => Resized?.Invoke(Engine.AppSettings.DefaultSidebarWidth, true);
        KeyDown += OnKeyDown;
    }

    /// <summary>The width the sidebar has now.</summary>
    public Func<double>? CurrentWidth { get; set; }

    /// <summary>A new width, and whether it is the final one. It can be out of bounds.</summary>
    public event Action<double, bool>? Resized;

    private bool IsDragging => PointerCaptures is { Count: > 0 };

    private void OnPressed(object sender, PointerRoutedEventArgs e)
    {
        if (!e.GetCurrentPoint(null).Properties.IsLeftButtonPressed || !CapturePointer(e.Pointer)) return;
        _pressedAt = e.GetCurrentPoint(null).Position.X;   // in the window, because this moves along
        _widthBefore = CurrentWidth?.Invoke() ?? 0;
        e.Handled = true;
    }

    private void OnMoved(object sender, PointerRoutedEventArgs e)
    {
        if (IsDragging) Resized?.Invoke(_widthBefore + e.GetCurrentPoint(null).Position.X - _pressedAt, false);
    }

    private void OnReleased(object sender, PointerRoutedEventArgs e)
    {
        ReleasePointerCaptures();
        if (CurrentWidth?.Invoke() is { } width && width != _widthBefore) Resized?.Invoke(width, true);
    }

    private void OnKeyDown(object sender, KeyRoutedEventArgs e)
    {
        var step = e.Key switch { VirtualKey.Left => -KeyStep, VirtualKey.Right => KeyStep, _ => 0 };
        if (step == 0) return;
        Resized?.Invoke((CurrentWidth?.Invoke() ?? 0) + step, true);
        e.Handled = true;
    }
}
