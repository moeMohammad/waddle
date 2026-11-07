using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;
using Windows.ApplicationModel.Activation;

namespace Waddle;

/// <summary>
/// Waddle is single-instance: a new launch hands its files to the running app and exits, so opening
/// a PDF from Explorer adds a tab. <c>--new-window</c> skips that, which also keeps test runs away
/// from a copy the user has open.
/// </summary>
public static partial class Program
{
    private const string InstanceKey = "io.github.moeMohammad.Waddle";
    private const string NewWindowFlag = "--new-window";

    public static bool Independent { get; private set; }

    [STAThread]
    private static void Main(string[] args)
    {
        WinRT.ComWrappersSupport.InitializeComWrappers();
        Independent = args.Contains(NewWindowFlag);

        if (!Independent) {
            var instance = AppInstance.FindOrRegisterForKey(InstanceKey);
            if (!instance.IsCurrent) {
                HandOver(instance);
                return;
            }
            instance.Activated += (_, activation) => App.Current?.OnFilesFromAnotherLaunch(FilesIn(activation));
        }

        Application.Start(parameters => {
            var context = new DispatcherQueueSynchronizationContext(DispatcherQueue.GetForCurrentThread());
            SynchronizationContext.SetSynchronizationContext(context);
            _ = new App(args.Where(arg => arg != NewWindowFlag).ToArray());
        });
    }

    private static void HandOver(AppInstance running)
    {
        // Lets the running app come to the front, which Windows otherwise refuses.
        AllowSetForegroundWindow((uint)running.ProcessId);
        var activation = AppInstance.GetCurrent().GetActivatedEventArgs();
        // On a worker, because waiting for this on an STA thread can deadlock.
        Task.Run(async () => await running.RedirectActivationToAsync(activation)).Wait();
    }

    private static string[] FilesIn(AppActivationArguments activation)
    {
        if (activation.Data is not ILaunchActivatedEventArgs launch || string.IsNullOrEmpty(launch.Arguments)) return [];
        return SplitCommandLine(launch.Arguments)
            .Where(arg => !arg.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) && arg != NewWindowFlag)
            .ToArray();
    }

    private static string[] SplitCommandLine(string commandLine)
    {
        var argv = CommandLineToArgvW(commandLine, out var count);
        if (argv == IntPtr.Zero) return [];
        try {
            var result = new string[count];
            for (var i = 0; i < count; ++i)
                result[i] = Marshal.PtrToStringUni(Marshal.ReadIntPtr(argv, i * IntPtr.Size)) ?? "";
            return result;
        } finally {
            LocalFree(argv);
        }
    }

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool AllowSetForegroundWindow(uint processId);

    [LibraryImport("shell32.dll", StringMarshalling = StringMarshalling.Utf16)]
    private static partial IntPtr CommandLineToArgvW(string commandLine, out int count);

    [LibraryImport("kernel32.dll")]
    private static partial IntPtr LocalFree(IntPtr memory);
}
