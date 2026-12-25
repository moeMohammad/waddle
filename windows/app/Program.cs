using System.Diagnostics;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;
using Waddle.Engine;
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
    public static bool RestoreSession { get; private set; }

    /// <summary>Set once the first window can open files. Files from another launch wait for it.</summary>
    internal static TaskCompletionSource<App> Ready { get; } = new();

    [STAThread]
    private static void Main(string[] args)
    {
        WinRT.ComWrappersSupport.InitializeComWrappers();
        Independent = args.Contains(NewWindowFlag);
        RestoreSession = args.Contains(UpdateInstall.RestoreSessionArgument);
        var files = FilesIn(args);

        if (!Independent) {
            var instance = AppInstance.FindOrRegisterForKey(InstanceKey);
            if (!instance.IsCurrent) {
                HandOver(instance, files);
                return;
            }
            instance.Activated += async (_, activation) => {
                var received = FilesIn(activation);
                (await Ready.Task).OnFilesFromAnotherLaunch(received);
            };
        }

        Application.Start(parameters => {
            var context = new DispatcherQueueSynchronizationContext(DispatcherQueue.GetForCurrentThread());
            SynchronizationContext.SetSynchronizationContext(context);
            _ = new App(files);
        });
    }

    private static void HandOver(AppInstance running, string[] files)
    {
        if (!files.All(Path.IsPathFullyQualified)) {
            // The running app gets the arguments as typed and has another working folder, so start again with full paths.
            using var again = Process.Start(Environment.ProcessPath!, files.Select(Path.GetFullPath));
            AllowSetForegroundWindow((uint)again.Id);
            return;
        }
        // Lets the running app come to the front, which Windows otherwise refuses.
        AllowSetForegroundWindow((uint)running.ProcessId);
        var activation = AppInstance.GetCurrent().GetActivatedEventArgs();
        // On a worker, because waiting for this on an STA thread can deadlock.
        Task.Run(async () => await running.RedirectActivationToAsync(activation)).Wait();
    }

    private static string[] FilesIn(IEnumerable<string> args) =>
        args.Where(arg => arg is not ("" or NewWindowFlag or UpdateInstall.RestoreSessionArgument)).ToArray();

    private static string[] FilesIn(AppActivationArguments activation)
    {
        if (activation.Data is not ILaunchActivatedEventArgs launch || string.IsNullOrEmpty(launch.Arguments)) return [];
        return FilesIn(SplitCommandLine(launch.Arguments).Skip(1));   // the first is the program, as it was typed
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
