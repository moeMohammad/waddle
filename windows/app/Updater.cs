using System.ComponentModel;
using Waddle.Engine;
using Windows.System;

namespace Waddle;

/// <summary>
/// The update check and in-place install: when to check, the dialogs, and quitting for the
/// installer. The feed, checksums and helper script are in engine/Updates.cs. UI thread only.
/// </summary>
internal static class Updater
{
    private static readonly TimeSpan s_startupDelay = TimeSpan.FromSeconds(5);
    // Each run still checks only if the last successful check was a day ago, so a Waddle left
    // open for days notices a release within an hour of that day passing.
    private static readonly TimeSpan s_retryInterval = TimeSpan.FromHours(1);
    private static bool s_busy;

    public static string CurrentVersion => typeof(Updater).Assembly.GetName().Version?.ToString(3) ?? "0.0.0";

    /// <summary>
    /// A few seconds after startup, then every hour for as long as Waddle runs. Each run checks
    /// only if the setting is on and the last successful check was at least a day ago.
    /// </summary>
    public static async Task RunAutomaticChecksAsync()
    {
        await Task.Delay(s_startupDelay);
        while (true) {
            await CheckAutomaticallyAsync();
            await Task.Delay(s_retryInterval);
        }
    }

    /// <summary>
    /// Says nothing unless there's an update. The check time is recorded only after a successful
    /// check, and not when the prompt has to wait, so the next hourly run asks again.
    /// </summary>
    private static async Task CheckAutomaticallyAsync()
    {
        var settings = App.Settings;
        if (s_busy || !UpdateFeed.ShouldCheckAutomatically(settings.CheckForUpdates, settings.LastUpdateCheck, DateTime.UtcNow)) return;
        s_busy = true;
        try {
            ReleaseInfo release;
            try {
                release = await FetchAsync();
            } catch (Exception e) when (IsUpdateError(e)) {
                return;   // offline, or GitHub is busy: the next hourly run tries again
            }
            if (!UpdateFeed.ShouldOffer(release, CurrentVersion, settings.SkippedVersion, manual: false)) {
                RecordCheck();
                return;
            }
            // Not over a presentation, a full-screen window or another dialog.
            if (App.Current is not { CanPromptNow: true } app || app.NewestWindow is not { } window || window.DialogRoot == null) return;
            RecordCheck();
            await OfferAsync(window, release);
        } finally {
            s_busy = false;
        }
    }

    /// <summary>Help → Check for Updates…: reports being up to date and errors, and offers even a skipped version.</summary>
    public static async Task CheckNowAsync(MainWindow window)
    {
        if (s_busy) {
            window.ShowMessage("Already checking for updates");
            return;
        }
        s_busy = true;
        try {
            window.ShowMessage("Checking for updates…");
            ReleaseInfo release;
            try {
                release = await FetchAsync();
            } catch (Exception e) when (IsUpdateError(e)) {
                await Dialogs.Message(window.DialogRoot, "Couldn't check for updates", Describe(e));
                return;
            }
            RecordCheck();
            if (!UpdateFeed.ShouldOffer(release, CurrentVersion, App.Settings.SkippedVersion, manual: true)) {
                await Dialogs.Message(window.DialogRoot, "Check for Updates", $"You're using the latest version ({CurrentVersion}).");
                return;
            }
            await OfferAsync(window, release);
        } finally {
            s_busy = false;
        }
    }

    private static async Task<ReleaseInfo> FetchAsync()
    {
        using var client = new UpdateClient(CurrentVersion);
        return await client.FetchLatestAsync(CancellationToken.None);
    }

    private static void RecordCheck()
    {
        App.Settings.LastUpdateCheck = DateTime.UtcNow.Ticks;
        App.SaveSettings();
    }

    private static string? AppPath => Environment.ProcessPath;

    private static async Task OfferAsync(MainWindow window, ReleaseInfo release)
    {
        var reason = UpdateInstall.CannotInstallReason(Path.GetDirectoryName(AppPath), release);
        var notes = UpdateFeed.NotesAsPlainText(release.Notes);
        switch (await Dialogs.UpdateAvailable(window.DialogRoot, release.Version, CurrentVersion, notes, reason)) {
            case UpdateChoice.Install:
                await InstallAsync(window, release);
                break;
            case UpdateChoice.OpenDownloadPage:
                await Launcher.LaunchUriAsync(DownloadPage(release));
                break;
            case UpdateChoice.Skip:
                App.Settings.SkippedVersion = release.Version;
                App.SaveSettings();
                break;
            case UpdateChoice.Later:
                break;
        }
    }

    /// <summary>The release's page, if the feed gave an HTTPS one, so a feed can't make us launch anything else.</summary>
    private static Uri DownloadPage(ReleaseInfo release) =>
        release.PageUrl is { Scheme: "https" } page ? page : new Uri(UpdateFeed.ReleasesPage);

    /// <summary>
    /// Download and check the installer, go through the usual unsaved-annotations prompts, then
    /// start the helper that installs once Waddle has exited, and quit. Cancelling anywhere
    /// deletes the download and leaves Waddle running.
    /// </summary>
    private static async Task InstallAsync(MainWindow window, ReleaseInfo release)
    {
        var root = window.DialogRoot;
        var appPath = AppPath;
        if (appPath == null) return;
        string folder;
        try {
            folder = Directory.CreateTempSubdirectory("waddle-update-").FullName;
        } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
            await Dialogs.Message(root, "Waddle couldn't download the update", e.Message);
            return;
        }

        // Not disposed: the dialog may still call Cancel on it after this method returns.
        var cancel = new CancellationTokenSource();
        var progressDialog = Dialogs.Progress(root, "Downloading Update", $"Downloading Waddle {release.Version}…", cancel.Cancel);
        string setup;
        try {
            using var client = new UpdateClient(CurrentVersion);
            var progress = new Progress<DownloadProgress>(p => progressDialog.Report(p.Received, p.Total));
            setup = await client.DownloadInstallerAsync(release, folder, progress, cancel.Token);
        } catch (OperationCanceledException) when (cancel.IsCancellationRequested) {
            progressDialog.Finish();
            DeleteFolder(folder);
            return;
        } catch (Exception e) when (IsUpdateError(e)) {
            progressDialog.Finish();
            DeleteFolder(folder);
            await Dialogs.Message(root, "Waddle couldn't download the update", Describe(e));
            return;
        }
        progressDialog.Finish();
        if (cancel.IsCancellationRequested) {   // Cancel pressed just as the download finished
            DeleteFolder(folder);
            return;
        }

        if (App.Current is not { } app || !await app.PrepareToQuitAsync(window)) {
            DeleteFolder(folder);
            window.ShowMessage("Update cancelled");
            return;
        }
        try {
            UpdateInstall.StartHelper(setup, appPath, folder);
        } catch (Exception e) when (e is Win32Exception or InvalidOperationException or IOException) {
            DeleteFolder(folder);
            await Dialogs.Message(root, "Waddle couldn't start the installer", e.Message);
            return;
        }
        app.QuitConfirmed();
    }

    private static bool IsUpdateError(Exception e) =>
        e is UpdateException or HttpRequestException or IOException or UnauthorizedAccessException
            or OperationCanceledException or InvalidOperationException or NotSupportedException;

    private static string Describe(Exception e) => e switch {
        UpdateException => e.Message,
        HttpRequestException => $"Waddle couldn't reach GitHub. {e.Message}",
        OperationCanceledException => "The connection timed out. Check that you're online and try again.",
        _ => e.Message,
    };

    private static void DeleteFolder(string folder)
    {
        try {
            Directory.Delete(folder, recursive: true);
        } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
            // A leftover file in %TEMP% does no harm.
        }
    }
}
