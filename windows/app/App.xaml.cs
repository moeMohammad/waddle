using Microsoft.UI.Xaml;

namespace Waddle;

public partial class App : Application
{
    private MainWindow? _window;

    public App()
    {
        InitializeComponent();
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        // The first argument is the program itself.
        var files = Environment.GetCommandLineArgs().Skip(1).ToArray();
        _window = new MainWindow(files);
        _window.Activate();
    }
}
