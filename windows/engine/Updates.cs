using System.Diagnostics;
using System.Globalization;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Waddle.Engine;

// The update check and in-place install. The window side is app/Updater.cs. Everything here is
// free of WinUI so the tests can reach it, and only UpdateClient touches the network.

/// <summary>A release's version: MAJOR.MINOR.PATCH and nothing else.</summary>
public static class ReleaseVersion
{
    /// <summary>Only digits and dots parse. Null for anything else, such as a leading v or a pre-release suffix.</summary>
    public static Version? TryParse(string? text)
    {
        if (text?.Split('.') is not { Length: 3 } parts) return null;
        var numbers = new int[3];
        for (var i = 0; i < 3; ++i)
            if (!int.TryParse(parts[i], NumberStyles.None, CultureInfo.InvariantCulture, out numbers[i])) return null;
        return new Version(numbers[0], numbers[1], numbers[2]);
    }
}

/// <summary>One file attached to a release.</summary>
public sealed record ReleaseAsset(string Name, Uri Url, long Size);

/// <summary>The latest release, as the feed describes it.</summary>
/// <param name="Version">The tag without its leading v.</param>
/// <param name="Notes">The release notes, without the Downloads section.</param>
public sealed record ReleaseInfo(string Tag, string Version, Uri? PageUrl, string Notes, IReadOnlyList<ReleaseAsset> Assets)
{
    public ReleaseAsset? FindAsset(string name) => Assets.FirstOrDefault(asset => asset.Name == name);
}

public readonly record struct DownloadProgress(long Received, long Total);

/// <summary>A failed check or download, with a message the user can read.</summary>
public sealed class UpdateException : Exception
{
    public UpdateException(string message) : base(message) { }
    public UpdateException(string message, Exception inner) : base(message, inner) { }
}

/// <summary>Reading GitHub's latest-release feed, and deciding whether to offer what it says.</summary>
public static class UpdateFeed
{
    public const string DefaultUrl = "https://api.github.com/repos/moeMohammad/waddle/releases/latest";
    public const string ReleasesPage = "https://github.com/moeMohammad/waddle/releases/latest";
    /// <summary>Points the check at another feed, for trying it by hand. A file:// URL works.</summary>
    public const string FeedVariable = "WADDLE_UPDATE_FEED";
    public const string ChecksumsName = "SHA256SUMS";
    public static readonly TimeSpan CheckInterval = TimeSpan.FromHours(24);

    private const string DownloadsHeading = "## Downloads";

    /// <summary>The installer's name in a release, as .github/workflows/release.yml names it.</summary>
    public static string InstallerName(string version) => $"Waddle-{version}-windows-x64-setup.exe";

    /// <summary>The feed to use: the variable's value if it's a valid absolute URL, else GitHub.</summary>
    public static Uri ResolveFeed(string? variable) =>
        !string.IsNullOrWhiteSpace(variable) && Uri.TryCreate(variable.Trim(), UriKind.Absolute, out var uri) ? uri : new Uri(DefaultUrl);

    public static ReleaseInfo Parse(string json)
    {
        try {
            using var document = JsonDocument.Parse(json);
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object) throw new UpdateException("The update feed isn't a release.");
            var tag = GetString(root, "tag_name") ?? throw new UpdateException("The update feed has no version.");
            var version = tag.Trim();
            if (version.StartsWith('v') || version.StartsWith('V')) version = version[1..];
            var page = Uri.TryCreate(GetString(root, "html_url"), UriKind.Absolute, out var pageUrl) ? pageUrl : null;

            var assets = new List<ReleaseAsset>();
            if (root.TryGetProperty("assets", out var list) && list.ValueKind == JsonValueKind.Array) {
                foreach (var item in list.EnumerateArray()) {
                    if (item.ValueKind != JsonValueKind.Object) continue;
                    var name = GetString(item, "name");
                    if (name == null || !Uri.TryCreate(GetString(item, "browser_download_url"), UriKind.Absolute, out var url)) continue;
                    var size = item.TryGetProperty("size", out var sizeValue) && sizeValue.ValueKind == JsonValueKind.Number
                        && sizeValue.TryGetInt64(out var bytes) ? bytes : 0;
                    assets.Add(new ReleaseAsset(name, url, size));
                }
            }
            return new ReleaseInfo(tag, version, page, ExtractNotes(GetString(root, "body")), assets);
        } catch (JsonException e) {
            throw new UpdateException("The update feed isn't valid JSON.", e);
        }
    }

    private static string? GetString(JsonElement element, string name) =>
        element.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String ? value.GetString() : null;

    /// <summary>The body up to the line "## Downloads", which release.yml appends after the changes.</summary>
    public static string ExtractNotes(string? body)
    {
        if (string.IsNullOrEmpty(body)) return "";
        var lines = body.ReplaceLineEndings("\n").Split('\n');
        return string.Join("\n", lines.TakeWhile(line => line.TrimEnd() != DownloadsHeading)).Trim();
    }

    /// <summary>WinUI has no Markdown view, so headings lose their #s and list items get bullets.</summary>
    public static string NotesAsPlainText(string notes)
    {
        var lines = notes.Split('\n').Select(line => {
            var text = line.TrimStart();
            var indent = line[..(line.Length - text.Length)];
            if (text.StartsWith('#')) text = text.TrimStart('#').Trim();
            else if (text.StartsWith("- ") || text.StartsWith("* ")) text = "• " + text[2..];
            return (indent + text).Replace("**", "").Replace("`", "");
        });
        return string.Join("\n", lines);
    }

    /// <summary>Strictly newer. A version that doesn't parse is never newer.</summary>
    public static bool IsNewer(string releaseVersion, string currentVersion) =>
        ReleaseVersion.TryParse(releaseVersion) is { } release
        && ReleaseVersion.TryParse(currentVersion) is { } current
        && release > current;

    public static bool ShouldCheckAutomatically(bool enabled, long lastCheckTicks, DateTime nowUtc)
    {
        if (!enabled) return false;
        // Never checked, or the clock went back since.
        if (lastCheckTicks <= 0 || lastCheckTicks > nowUtc.Ticks) return true;
        return nowUtc.Ticks - lastCheckTicks >= CheckInterval.Ticks;
    }

    /// <summary>A skipped version is offered again only when the user asks for a check.</summary>
    public static bool ShouldOffer(ReleaseInfo release, string currentVersion, string? skippedVersion, bool manual) =>
        IsNewer(release.Version, currentVersion) && (manual || release.Version != skippedVersion);
}

/// <summary>The SHA256SUMS file: "&lt;64 hex digits&gt;  &lt;file name&gt;" per line, as sha256sum writes it.</summary>
public static class Sha256Sums
{
    /// <summary>File name to lower-case hex digest. Lines that aren't a checksum are skipped.</summary>
    public static IReadOnlyDictionary<string, string> Parse(string text)
    {
        var sums = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var raw in text.ReplaceLineEndings("\n").Split('\n')) {
            var line = raw.Trim();
            if (line.Length < 66 || !line.Take(64).All(char.IsAsciiHexDigit) || line[64] is not (' ' or '\t')) continue;
            var name = line[65..].TrimStart();
            if (name.StartsWith('*')) name = name[1..];   // sha256sum's binary mode
            if (name.Length > 0) sums.TryAdd(name, line[..64].ToLowerInvariant());
        }
        return sums;
    }

    public static string? Find(string text, string fileName) => Parse(text).GetValueOrDefault(fileName);
}

/// <summary>
/// Fetches the feed and downloads the installer over HTTPS, checking its size and SHA-256. It sends
/// only "Waddle/&lt;version&gt;" as the User-Agent. Tests pass their own feed and an in-process handler.
/// </summary>
public sealed class UpdateClient : IDisposable
{
    private const int MaxFeedBytes = 8 << 20;
    private const int BufferSize = 1 << 16;
    private const long ProgressStep = 256 << 10;
    // A connection that sends nothing for this long counts as failed. It's reset on every read,
    // so a slow but working download of the ~100 MB installer never times out.
    private static readonly TimeSpan s_stallTimeout = TimeSpan.FromSeconds(30);

    private readonly HttpClient _http;
    private readonly bool _allowInsecure;

    /// <param name="feed">Null means WADDLE_UPDATE_FEED, or GitHub if that isn't set.</param>
    /// <param name="handler">For tests. The client doesn't dispose it.</param>
    public UpdateClient(string currentVersion, Uri? feed = null, HttpMessageHandler? handler = null)
    {
        Feed = feed ?? UpdateFeed.ResolveFeed(Environment.GetEnvironmentVariable(UpdateFeed.FeedVariable));
        // Plain http and file:// only for a feed someone pointed us at on purpose.
        _allowInsecure = Feed.AbsoluteUri != new Uri(UpdateFeed.DefaultUrl).AbsoluteUri;
        _http = handler != null
            ? new HttpClient(handler, disposeHandler: false)
            : new HttpClient(new SocketsHttpHandler { UseCookies = false });
        _http.Timeout = Timeout.InfiniteTimeSpan;   // our own stall timeout instead, see s_stallTimeout
        _http.MaxResponseContentBufferSize = MaxFeedBytes;
        _http.DefaultRequestHeaders.TryAddWithoutValidation("User-Agent", $"Waddle/{currentVersion}");
    }

    public Uri Feed { get; }

    public void Dispose() => _http.Dispose();

    public async Task<ReleaseInfo> FetchLatestAsync(CancellationToken token) =>
        UpdateFeed.Parse(await ReadTextAsync(Feed, json: true, token));

    /// <summary>
    /// Downloads the release's Windows installer into <paramref name="folder"/> and checks it against
    /// the asset's size and the release's SHA256SUMS. On any failure the file is deleted and this throws.
    /// </summary>
    /// <returns>The installer's path.</returns>
    public async Task<string> DownloadInstallerAsync(ReleaseInfo release, string folder, IProgress<DownloadProgress>? progress, CancellationToken token)
    {
        // Only digits and dots, so the file name can't point outside the folder.
        if (ReleaseVersion.TryParse(release.Version) == null) throw new UpdateException($"“{release.Tag}” isn't a version Waddle understands.");
        var name = UpdateFeed.InstallerName(release.Version);
        var installer = release.FindAsset(name) ?? throw new UpdateException($"The release has no {name}.");
        if (installer.Size <= 0) throw new UpdateException($"The release doesn't give the size of {name}.");
        var sums = release.FindAsset(UpdateFeed.ChecksumsName)
            ?? throw new UpdateException("The release has no SHA256SUMS file to check the download against.");
        var expected = Sha256Sums.Find(await ReadTextAsync(sums.Url, json: false, token), name)
            ?? throw new UpdateException($"SHA256SUMS has no checksum for {name}.");

        var path = Path.Combine(folder, name);
        try {
            await DownloadFileAsync(installer, path, progress, token);
            string actual;
            await using (var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, BufferSize, useAsync: true))
                actual = Convert.ToHexStringLower(await SHA256.HashDataAsync(stream, token));
            if (actual != expected) throw new UpdateException("The download is damaged: its SHA-256 checksum doesn't match the release's SHA256SUMS.");
            return path;
        } catch {
            TryDelete(path);
            throw;
        }
    }

    private void CheckScheme(Uri uri)
    {
        if (uri.Scheme == Uri.UriSchemeHttps) return;
        if (_allowInsecure && (uri.Scheme == Uri.UriSchemeHttp || uri.IsFile)) return;
        throw new UpdateException($"Waddle only downloads updates over HTTPS, not from {uri.Scheme}:");
    }

    private async Task<string> ReadTextAsync(Uri uri, bool json, CancellationToken token)
    {
        CheckScheme(uri);
        if (uri.IsFile) return await File.ReadAllTextAsync(uri.LocalPath, token);
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
        timeout.CancelAfter(s_stallTimeout);
        using var request = new HttpRequestMessage(HttpMethod.Get, uri);
        if (json) request.Headers.Accept.ParseAdd("application/vnd.github+json");
        try {
            using var response = await _http.SendAsync(request, HttpCompletionOption.ResponseContentRead, timeout.Token);
            EnsureSuccess(response);
            return await response.Content.ReadAsStringAsync(timeout.Token);
        } catch (OperationCanceledException) when (!token.IsCancellationRequested) {
            throw new UpdateException("The connection timed out. Check that you're online and try again.");
        }
    }

    private async Task DownloadFileAsync(ReleaseAsset asset, string path, IProgress<DownloadProgress>? progress, CancellationToken token)
    {
        CheckScheme(asset.Url);
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
        timeout.CancelAfter(s_stallTimeout);
        HttpResponseMessage? response = null;
        Stream? source = null;
        try {
            if (asset.Url.IsFile) {
                source = new FileStream(asset.Url.LocalPath, FileMode.Open, FileAccess.Read, FileShare.Read, BufferSize, useAsync: true);
            } else {
                response = await _http.GetAsync(asset.Url, HttpCompletionOption.ResponseHeadersRead, timeout.Token);
                EnsureSuccess(response);
                source = await response.Content.ReadAsStreamAsync(timeout.Token);
            }
            await using var target = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None, BufferSize, useAsync: true);
            var buffer = new byte[BufferSize];
            long received = 0, reported = 0;
            progress?.Report(new DownloadProgress(0, asset.Size));
            while (true) {
                timeout.CancelAfter(s_stallTimeout);
                var read = await source.ReadAsync(buffer, timeout.Token);
                if (read == 0) break;
                received += read;
                if (received > asset.Size) throw SizeMismatch();
                await target.WriteAsync(buffer.AsMemory(0, read), timeout.Token);
                if (received - reported >= ProgressStep || received == asset.Size) {
                    reported = received;
                    progress?.Report(new DownloadProgress(received, asset.Size));
                }
            }
            if (received != asset.Size) throw SizeMismatch();
        } catch (OperationCanceledException) when (!token.IsCancellationRequested) {
            throw new UpdateException("The download stalled. Check that you're online and try again.");
        } finally {
            if (source != null) await source.DisposeAsync();
            response?.Dispose();
        }
    }

    private static UpdateException SizeMismatch() =>
        new("The download is damaged: its size doesn't match the release.");

    private static void EnsureSuccess(HttpResponseMessage response)
    {
        if (response.IsSuccessStatusCode) return;
        throw new UpdateException(response.StatusCode switch {
            HttpStatusCode.Forbidden or HttpStatusCode.TooManyRequests => "GitHub is limiting requests right now. Try again later.",
            HttpStatusCode.NotFound => "GitHub has no published release to update to.",
            _ => $"The server answered {(int)response.StatusCode} {response.ReasonPhrase}.",
        });
    }

    private static void TryDelete(string path)
    {
        try {
            File.Delete(path);
        } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
            // It's in a temp folder, which Updater also deletes.
        }
    }
}

/// <summary>
/// Installing over a running copy. Windows can't replace a running .exe, and waddle.iss has
/// CloseApplications=no, so a hidden PowerShell waits for Waddle to exit, runs the installer
/// silently, deletes the download, then starts the installed Waddle again and reports a failure.
/// </summary>
public static class UpdateInstall
{
    /// <summary>Inno Setup's uninstaller. Only the installer puts it next to Waddle.exe.</summary>
    public const string UninstallerName = "unins000.exe";
    public const string NotInstalledReason = "This copy wasn't installed with the Windows installer, so it can't update itself.";
    public const string NoInstallerReason = "This release has no Windows installer, so Waddle can't update itself.";
    /// <summary>Tells the relaunched Waddle to bring the tabs back whatever the preference says. Later
    /// versions must keep accepting it, because this version's helper starts them.</summary>
    public const string RestoreSessionArgument = "--restore-session";
    /// <summary>/SILENT shows only a progress window. Per-user, so no UAC prompt.</summary>
    public const string InstallerArguments = "/SILENT /SUPPRESSMSGBOXES /NORESTART";

    public static bool IsInstallerInstall(string? appDirectory) =>
        !string.IsNullOrEmpty(appDirectory) && File.Exists(Path.Combine(appDirectory, UninstallerName));

    /// <summary>Why this copy can't install <paramref name="release"/> itself, or null if it can.</summary>
    public static string? CannotInstallReason(string? appDirectory, ReleaseInfo release)
    {
        if (!IsInstallerInstall(appDirectory)) return NotInstalledReason;
        if (release.FindAsset(UpdateFeed.InstallerName(release.Version)) == null || release.FindAsset(UpdateFeed.ChecksumsName) == null)
            return NoInstallerReason;
        return null;
    }

    /// <summary>
    /// A PowerShell single-quoted string. Inside one only quotes are special, and PowerShell also
    /// takes the typographic ones (‘ ’ ‚ ‛) as quotes, so each is doubled.
    /// </summary>
    public static string QuotePowerShell(string text)
    {
        var quoted = new StringBuilder(text.Length + 2).Append('\'');
        foreach (var c in text) {
            if (c is '\'' or '\u2018' or '\u2019' or '\u201A' or '\u201B') quoted.Append(c);
            quoted.Append(c);
        }
        return quoted.Append('\'').ToString();
    }

    /// <summary>
    /// The helper's script. It waits for every Waddle running from <paramref name="appPath"/> (this
    /// one, plus any --new-window copy), because the installer can't replace Waddle.exe before.
    /// Looking only at processes with Waddle's name means a reused process id can't keep it waiting.
    /// The installer's own [Run] entry is skipped in silent installs, so the helper relaunches.
    /// </summary>
    public static string HelperScript(string setupPath, string appPath, int processId, string cleanupFolder)
    {
        var processName = Path.GetFileNameWithoutExtension(appPath);
        return string.Join("\n",
            $"$app = {QuotePowerShell(appPath)}",
            $"$setup = {QuotePowerShell(setupPath)}",
            $"$folder = {QuotePowerShell(cleanupFolder)}",
            $"Get-Process -Name {QuotePowerShell(processName)} -ErrorAction SilentlyContinue |",
            $"    Where-Object {{ $_.Id -eq {processId.ToString(CultureInfo.InvariantCulture)} -or $_.Path -eq $app }} |",
            "    Wait-Process -ErrorAction SilentlyContinue",
            // .NET rather than Start-Process, which reads [ and ] in a path as wildcards.
            "try {",
            "    $info = New-Object System.Diagnostics.ProcessStartInfo",
            "    $info.FileName = $setup",
            $"    $info.Arguments = {QuotePowerShell(InstallerArguments)}",
            "    $info.UseShellExecute = $false",
            "    $installer = [System.Diagnostics.Process]::Start($info)",
            "    $installer.WaitForExit()",
            // Code 5 counts too: it's Cancel, but also what Setup answers itself when a file is in use.
            "    if ($installer.ExitCode -ne 0) { $failure = \"The installer ended with code $($installer.ExitCode).\" }",
            "} catch { $failure = $_.Exception.GetBaseException().Message }",
            "Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue",
            // Relaunch even if the install failed, so the user gets Waddle back either way.
            "$relaunch = New-Object System.Diagnostics.ProcessStartInfo",
            "$relaunch.FileName = $app",
            $"$relaunch.Arguments = {QuotePowerShell(RestoreSessionArgument)}",
            "$relaunch.UseShellExecute = $true",
            "$waddle = [System.Diagnostics.Process]::Start($relaunch)",
            // Last, because it waits for the user. 48 is the warning icon and 4096 keeps it on top, but a
            // window that opens later still covers it, so Waddle's gets up to 10 seconds to open first.
            "if ($failure) {",
            "    [void]$waddle.WaitForInputIdle(10000)",
            "    $text = \"The update wasn't installed. $failure`n`nTo try again, choose Help > Check for Updates.\"",
            "    [void](New-Object -ComObject WScript.Shell).Popup($text, 0, 'Waddle', 48 + 4096)",
            "}");
    }

    /// <summary>
    /// Windows PowerShell from System32 (never from PATH), hidden. The script goes as -EncodedCommand,
    /// so no path in it has to survive command-line quoting.
    /// </summary>
    public static ProcessStartInfo HelperStartInfo(string script)
    {
        var info = new ProcessStartInfo {
            FileName = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe"),
            UseShellExecute = false,
            CreateNoWindow = true,
            // Not the install folder, which the installer is about to write to.
            WorkingDirectory = Path.GetTempPath(),
        };
        foreach (var argument in new[] { "-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-EncodedCommand",
                     Convert.ToBase64String(Encoding.Unicode.GetBytes(script)) })
            info.ArgumentList.Add(argument);
        return info;
    }

    /// <summary>Starts the helper. The caller then quits, which is what the helper waits for.</summary>
    public static void StartHelper(string setupPath, string appPath, string cleanupFolder)
    {
        using var process = Process.Start(HelperStartInfo(HelperScript(setupPath, appPath, Environment.ProcessId, cleanupFolder)))
            ?? throw new InvalidOperationException("PowerShell didn't start.");
    }
}
