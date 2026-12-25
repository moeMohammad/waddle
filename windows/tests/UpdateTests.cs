using System.Diagnostics;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Waddle.Engine;

namespace Waddle.Tests;

// The update check never reaches the network here: feeds are local strings or files, and
// downloads go through StubHandler.

public class UpdateFeedTests
{
    private const string GitHubShapedFeed = """
        {
          "url": "https://api.github.com/repos/moeMohammad/waddle/releases/1",
          "html_url": "https://github.com/moeMohammad/waddle/releases/tag/v0.3.0",
          "id": 1,
          "tag_name": "v0.3.0",
          "name": "Waddle 0.3.0",
          "draft": false,
          "prerelease": false,
          "body": "### Added\r\n\r\n- Update check\r\n- **Bold** item with `code`\r\n\r\n## Downloads\r\n\r\n| Platform | File |\r\n|---|---|\r\n",
          "assets": [
            {
              "name": "Waddle-0.3.0-windows-x64-setup.exe",
              "size": 98765432,
              "content_type": "application/x-msdownload",
              "browser_download_url": "https://github.com/moeMohammad/waddle/releases/download/v0.3.0/Waddle-0.3.0-windows-x64-setup.exe"
            },
            {
              "name": "SHA256SUMS",
              "size": 512,
              "browser_download_url": "https://github.com/moeMohammad/waddle/releases/download/v0.3.0/SHA256SUMS"
            },
            { "name": "broken, no url", "size": 1 }
          ]
        }
        """;

    [Theory]
    [InlineData("1.2.3", 1, 2, 3)]
    [InlineData("0.10.0", 0, 10, 0)]
    [InlineData("12.0.7", 12, 0, 7)]
    public void VersionsParse(string text, int major, int minor, int patch)
    {
        Assert.Equal(new Version(major, minor, patch), ReleaseVersion.TryParse(text));
    }

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("1.2")]
    [InlineData("1.2.3.4")]
    [InlineData("1.2.3-beta")]
    [InlineData("1..3")]
    [InlineData("a.b.c")]
    [InlineData("-1.2.3")]
    [InlineData("+1.2.3")]
    [InlineData("1. 2.3")]
    [InlineData("v1.2.3")]
    [InlineData("vv1.2.3")]
    [InlineData(" 1.2.3")]
    public void BadVersionsDontParse(string? text)
    {
        Assert.Null(ReleaseVersion.TryParse(text));
    }

    [Theory]
    [InlineData("0.3.0", "0.2.0", true)]
    [InlineData("0.10.0", "0.9.9", true)]
    [InlineData("1.0.0", "0.99.99", true)]
    [InlineData("0.2.1", "0.2.0", true)]
    [InlineData("0.2.0", "0.2.0", false)]
    [InlineData("0.1.9", "0.2.0", false)]
    [InlineData("nightly", "0.2.0", false)]
    [InlineData("0.3.0-rc1", "0.2.0", false)]
    [InlineData("0.3.0", "dev", false)]
    public void OnlyStrictlyNewerVersionsAreNewer(string release, string current, bool newer)
    {
        Assert.Equal(newer, UpdateFeed.IsNewer(release, current));
    }

    [Fact]
    public void ParsesGitHubsFeed()
    {
        var release = UpdateFeed.Parse(GitHubShapedFeed);

        Assert.Equal("v0.3.0", release.Tag);
        Assert.Equal("0.3.0", release.Version);
        Assert.Equal(new Uri("https://github.com/moeMohammad/waddle/releases/tag/v0.3.0"), release.PageUrl);
        Assert.Equal("### Added\n\n- Update check\n- **Bold** item with `code`", release.Notes);
        Assert.Equal(2, release.Assets.Count);
        var installer = Assert.IsType<ReleaseAsset>(release.FindAsset(UpdateFeed.InstallerName("0.3.0")));
        Assert.Equal(98765432, installer.Size);
        Assert.Equal("https", installer.Url.Scheme);
        Assert.NotNull(release.FindAsset("SHA256SUMS"));
        Assert.Null(release.FindAsset("broken, no url"));
    }

    [Fact]
    public void InstallerNameMatchesTheReleaseWorkflow()
    {
        Assert.Equal("Waddle-1.4.2-windows-x64-setup.exe", UpdateFeed.InstallerName("1.4.2"));
    }

    [Fact]
    public void AFeedWithoutAssetsOrBodyStillParses()
    {
        var release = UpdateFeed.Parse("""{ "tag_name": "0.4.0", "body": null }""");
        Assert.Equal("0.4.0", release.Version);
        Assert.Equal("", release.Notes);
        Assert.Empty(release.Assets);
        Assert.Null(release.PageUrl);
    }

    [Theory]
    [InlineData("v0.4.0", "0.4.0")]
    [InlineData(" V12.0.7 ", "12.0.7")]
    public void TheVersionIsTheTagWithoutItsV(string tag, string version)
    {
        Assert.Equal(version, UpdateFeed.Parse($$"""{ "tag_name": "{{tag}}" }""").Version);
    }

    [Theory]
    [InlineData("{ this is not json")]
    [InlineData("[]")]
    [InlineData("""{ "name": "no tag" }""")]
    [InlineData("""{ "tag_name": 3 }""")]
    public void BadFeedsThrowUpdateException(string json)
    {
        Assert.Throws<UpdateException>(() => UpdateFeed.Parse(json));
    }

    [Fact]
    public void NotesStopAtTheDownloadsHeading()
    {
        Assert.Equal("### Fixed\n- A", UpdateFeed.ExtractNotes("\n### Fixed\n- A\n\n## Downloads\n- not this\n"));
        Assert.Equal("### Fixed\n- A", UpdateFeed.ExtractNotes("### Fixed\r\n- A\r\n## Downloads  \r\nmore"));
    }

    [Fact]
    public void NotesWithoutADownloadsHeadingAreKeptWhole()
    {
        Assert.Equal("Just text\n\n## Downloads and more", UpdateFeed.ExtractNotes("  Just text\n\n## Downloads and more\n"));
        Assert.Equal("", UpdateFeed.ExtractNotes(null));
        Assert.Equal("", UpdateFeed.ExtractNotes(""));
    }

    [Fact]
    public void NotesBecomePlainText()
    {
        var text = UpdateFeed.NotesAsPlainText("### Added\n\n- **Update** check\n  * nested `item`\nplain");
        Assert.Equal("Added\n\n• Update check\n  • nested item\nplain", text);
    }

    [Fact]
    public void AutomaticChecksRunOncePerDay()
    {
        var now = new DateTime(2026, 12, 17, 12, 0, 0, DateTimeKind.Utc);
        Assert.True(UpdateFeed.ShouldCheckAutomatically(true, 0, now));
        Assert.False(UpdateFeed.ShouldCheckAutomatically(false, 0, now));
        Assert.False(UpdateFeed.ShouldCheckAutomatically(true, now.AddHours(-23).Ticks, now));
        Assert.True(UpdateFeed.ShouldCheckAutomatically(true, now.AddHours(-24).Ticks, now));
        Assert.True(UpdateFeed.ShouldCheckAutomatically(true, now.AddDays(-30).Ticks, now));
        // The clock went back since the last check.
        Assert.True(UpdateFeed.ShouldCheckAutomatically(true, now.AddDays(2).Ticks, now));
    }

    [Fact]
    public void ASkippedVersionIsOfferedOnlyWhenAskedFor()
    {
        var release = new ReleaseInfo("v0.3.0", "0.3.0", null, "", []);
        Assert.True(UpdateFeed.ShouldOffer(release, "0.2.0", "", manual: false));
        Assert.False(UpdateFeed.ShouldOffer(release, "0.2.0", "0.3.0", manual: false));
        Assert.True(UpdateFeed.ShouldOffer(release, "0.2.0", "0.3.0", manual: true));
        // Skipping an older version doesn't hide a newer one.
        Assert.True(UpdateFeed.ShouldOffer(release, "0.2.0", "0.2.5", manual: false));
        Assert.False(UpdateFeed.ShouldOffer(release, "0.3.0", "", manual: true));
    }

    [Fact]
    public void TheFeedVariableOverridesGitHub()
    {
        Assert.Equal(new Uri(UpdateFeed.DefaultUrl), UpdateFeed.ResolveFeed(null));
        Assert.Equal(new Uri(UpdateFeed.DefaultUrl), UpdateFeed.ResolveFeed("  "));
        Assert.Equal(new Uri(UpdateFeed.DefaultUrl), UpdateFeed.ResolveFeed("not a url"));
        Assert.Equal(new Uri("file:///C:/feeds/latest.json"), UpdateFeed.ResolveFeed("file:///C:/feeds/latest.json"));
    }
}

public class Sha256SumsTests
{
    private const string Hash1 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    private const string Hash2 = "FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210";

    [Fact]
    public void ParsesSha256sumOutput()
    {
        var text = $"{Hash1}  Waddle-0.3.0-windows-x64-setup.exe\r\n{Hash2} *Waddle-0.3.0-x86_64.AppImage\n\nnot a checksum line\n{Hash1[..63]}  short.txt\n";
        var sums = Sha256Sums.Parse(text);

        Assert.Equal(2, sums.Count);
        Assert.Equal(Hash1, sums["Waddle-0.3.0-windows-x64-setup.exe"]);
        Assert.Equal(Hash2.ToLowerInvariant(), sums["Waddle-0.3.0-x86_64.AppImage"]);
    }

    [Fact]
    public void FindsOnlyTheExactName()
    {
        var text = $"{Hash1}  Waddle-0.3.0-windows-x64-setup.exe\n{Hash2}  Waddle-0.3.0-windows-x64.zip\n";
        Assert.Equal(Hash1, Sha256Sums.Find(text, "Waddle-0.3.0-windows-x64-setup.exe"));
        Assert.Null(Sha256Sums.Find(text, "waddle-0.3.0-windows-x64-setup.exe"));
        Assert.Null(Sha256Sums.Find(text, "Waddle-0.3.1-windows-x64-setup.exe"));
    }

    [Fact]
    public void RejectsNonHexDigests()
    {
        Assert.Empty(Sha256Sums.Parse(new string('g', 64) + "  file.exe"));
    }
}

public class UpdateClientTests : IDisposable
{
    private const string Version = "0.3.0";
    private const string CurrentVersion = "0.2.0";
    private const string InstallerUrl = "https://example.com/download/Waddle-0.3.0-windows-x64-setup.exe";
    private const string SumsUrl = "https://example.com/download/SHA256SUMS";

    private static readonly byte[] s_installer = Enumerable.Range(0, 300_000).Select(i => (byte)(i * 7 + i / 251)).ToArray();

    private readonly TempFolder _folder = new();
    private readonly StubHandler _handler = new();

    public void Dispose() => _folder.Dispose();

    private string DownloadFolder => Directory.CreateDirectory(Path.Combine(_folder.Path, "download")).FullName;

    private static string Sha256(byte[] bytes) => Convert.ToHexStringLower(SHA256.HashData(bytes));

    private static string SumsFor(string hash) =>
        $"{new string('a', 64)}  Waddle-0.3.0-windows-x64.zip\n{hash}  Waddle-0.3.0-windows-x64-setup.exe\n";

    private static ReleaseInfo Release(long size, string installerUrl = InstallerUrl, string sumsUrl = SumsUrl) =>
        new("v" + Version, Version, null, "", [
            new ReleaseAsset("Waddle-0.3.0-windows-x64-setup.exe", new Uri(installerUrl), size),
            new ReleaseAsset("SHA256SUMS", new Uri(sumsUrl), 200),
        ]);

    private UpdateClient Client() => new(CurrentVersion, new Uri(UpdateFeed.DefaultUrl), _handler);

    [Fact]
    public async Task DownloadsAndChecksTheInstaller()
    {
        _handler.Add(SumsUrl, Encoding.ASCII.GetBytes(SumsFor(Sha256(s_installer))));
        _handler.Add(InstallerUrl, s_installer);
        var progress = new ProgressRecorder();
        using var client = Client();

        var path = await client.DownloadInstallerAsync(Release(s_installer.Length), DownloadFolder, progress, CancellationToken.None);

        Assert.Equal(Path.Combine(DownloadFolder, "Waddle-0.3.0-windows-x64-setup.exe"), path);
        Assert.Equal(s_installer, File.ReadAllBytes(path));
        Assert.Equal(new DownloadProgress(s_installer.Length, s_installer.Length), progress.Reports[^1]);
        Assert.All(progress.Reports, report => Assert.Equal(s_installer.Length, report.Total));
    }

    [Fact]
    public async Task AWrongChecksumDeletesTheDownload()
    {
        var damaged = (byte[])s_installer.Clone();
        damaged[1000] ^= 1;
        _handler.Add(SumsUrl, Encoding.ASCII.GetBytes(SumsFor(Sha256(s_installer))));
        _handler.Add(InstallerUrl, damaged);
        using var client = Client();

        var error = await Assert.ThrowsAsync<UpdateException>(
            () => client.DownloadInstallerAsync(Release(s_installer.Length), DownloadFolder, null, CancellationToken.None));
        Assert.Contains("SHA-256", error.Message);
        Assert.Empty(Directory.GetFiles(DownloadFolder));
    }

    [Theory]
    [InlineData(1)]
    [InlineData(-1)]
    public async Task AWrongSizeDeletesTheDownload(int sizeError)
    {
        _handler.Add(SumsUrl, Encoding.ASCII.GetBytes(SumsFor(Sha256(s_installer))));
        _handler.Add(InstallerUrl, s_installer);
        using var client = Client();

        await Assert.ThrowsAsync<UpdateException>(
            () => client.DownloadInstallerAsync(Release(s_installer.Length + sizeError), DownloadFolder, null, CancellationToken.None));
        Assert.Empty(Directory.GetFiles(DownloadFolder));
    }

    [Fact]
    public async Task NoChecksumLineMeansNoDownload()
    {
        _handler.Add(SumsUrl, Encoding.ASCII.GetBytes($"{new string('a', 64)}  something-else.exe\n"));
        _handler.Add(InstallerUrl, s_installer);
        using var client = Client();

        await Assert.ThrowsAsync<UpdateException>(
            () => client.DownloadInstallerAsync(Release(s_installer.Length), DownloadFolder, null, CancellationToken.None));
        Assert.DoesNotContain(InstallerUrl, _handler.Requested);
        Assert.Empty(Directory.GetFiles(DownloadFolder));
    }

    [Fact]
    public async Task AReleaseWithoutTheInstallerFails()
    {
        var release = new ReleaseInfo("v0.3.0", "0.3.0", null, "", [new ReleaseAsset("SHA256SUMS", new Uri(SumsUrl), 200)]);
        using var client = Client();

        await Assert.ThrowsAsync<UpdateException>(() => client.DownloadInstallerAsync(release, DownloadFolder, null, CancellationToken.None));
        Assert.Empty(_handler.Requested);
    }

    [Fact]
    public async Task AVersionWithPathCharactersIsRefused()
    {
        const string version = "../../x";
        var release = new ReleaseInfo("v" + version, version, null, "", [
            new ReleaseAsset(UpdateFeed.InstallerName(version), new Uri(InstallerUrl), s_installer.Length),
            new ReleaseAsset("SHA256SUMS", new Uri(SumsUrl), 200),
        ]);
        using var client = Client();

        await Assert.ThrowsAsync<UpdateException>(() => client.DownloadInstallerAsync(release, DownloadFolder, null, CancellationToken.None));
        Assert.Empty(_handler.Requested);
    }

    [Fact]
    public async Task GitHubsFeedOnlyDownloadsOverHttps()
    {
        using var client = Client();
        var release = Release(s_installer.Length, sumsUrl: "http://example.com/download/SHA256SUMS");

        await Assert.ThrowsAsync<UpdateException>(() => client.DownloadInstallerAsync(release, DownloadFolder, null, CancellationToken.None));
        Assert.Empty(_handler.Requested);
    }

    [Fact]
    public async Task TheInstallerAlsoOnlyDownloadsOverHttps()
    {
        const string insecure = "http://example.com/download/Waddle-0.3.0-windows-x64-setup.exe";
        _handler.Add(SumsUrl, Encoding.ASCII.GetBytes(SumsFor(Sha256(s_installer))));
        _handler.Add(insecure, s_installer);
        using var client = Client();

        await Assert.ThrowsAsync<UpdateException>(
            () => client.DownloadInstallerAsync(Release(s_installer.Length, installerUrl: insecure), DownloadFolder, null, CancellationToken.None));
        Assert.Equal([SumsUrl], _handler.Requested);
    }

    [Fact]
    public async Task TheFeedRequestSendsOnlyTheVersion()
    {
        _handler.Add(UpdateFeed.DefaultUrl, Encoding.UTF8.GetBytes("""{ "tag_name": "v0.3.0" }"""));
        using var client = Client();

        var release = await client.FetchLatestAsync(CancellationToken.None);

        Assert.Equal("0.3.0", release.Version);
        var request = Assert.Single(_handler.Requests);
        Assert.Equal(UpdateFeed.DefaultUrl, request.Url);
        Assert.Equal("Waddle/0.2.0", request.Headers["User-Agent"]);
        Assert.Equal("application/vnd.github+json", request.Headers["Accept"]);
        Assert.Equal(["Accept", "User-Agent"], request.Headers.Keys.Order(StringComparer.Ordinal).ToList());
    }

    [Fact]
    public async Task AnHttpErrorBecomesAnUpdateException()
    {
        using var client = Client();   // the stub answers 404 for anything it doesn't know
        var error = await Assert.ThrowsAsync<UpdateException>(() => client.FetchLatestAsync(CancellationToken.None));
        Assert.Contains("no published release", error.Message);
    }

    [Fact]
    public async Task ALocalFeedAndFilesWorkForManualTesting()
    {
        var installer = _folder.Write("setup.exe", s_installer);
        var sums = _folder.Write("SHA256SUMS", Encoding.ASCII.GetBytes(SumsFor(Sha256(s_installer))));
        var feed = _folder.Write("latest.json", JsonSerializer.SerializeToUtf8Bytes(new {
            tag_name = "v0.3.0",
            html_url = "https://example.com/release",
            body = "### Added\n- Things\n\n## Downloads\n",
            assets = new object[] {
                new { name = "Waddle-0.3.0-windows-x64-setup.exe", size = s_installer.Length, browser_download_url = new Uri(installer).AbsoluteUri },
                new { name = "SHA256SUMS", size = 200, browser_download_url = new Uri(sums).AbsoluteUri },
            },
        }));
        using var client = new UpdateClient(CurrentVersion, new Uri(feed));

        var release = await client.FetchLatestAsync(CancellationToken.None);
        var path = await client.DownloadInstallerAsync(release, DownloadFolder, null, CancellationToken.None);

        Assert.Equal("### Added\n- Things", release.Notes);
        Assert.Equal(s_installer, File.ReadAllBytes(path));
    }

    [Fact]
    public async Task CancellingStopsTheDownload()
    {
        _handler.Add(SumsUrl, Encoding.ASCII.GetBytes(SumsFor(Sha256(s_installer))));
        _handler.Add(InstallerUrl, s_installer);
        using var cancel = new CancellationTokenSource();
        var progress = new ProgressRecorder(cancel.Cancel);
        using var client = Client();

        await Assert.ThrowsAnyAsync<OperationCanceledException>(
            () => client.DownloadInstallerAsync(Release(s_installer.Length), DownloadFolder, progress, cancel.Token));
        Assert.Contains(InstallerUrl, _handler.Requested);
        Assert.Single(progress.Reports);   // it stopped there, and didn't read the rest first
        Assert.Empty(Directory.GetFiles(DownloadFolder));
    }

    private sealed class ProgressRecorder(Action? onReport = null) : IProgress<DownloadProgress>
    {
        public List<DownloadProgress> Reports { get; } = [];

        public void Report(DownloadProgress value)
        {
            Reports.Add(value);
            onReport?.Invoke();
        }
    }
}

public class UpdateInstallTests : IDisposable
{
    private readonly TempFolder _folder = new();

    public void Dispose() => _folder.Dispose();

    private static ReleaseInfo Release(params string[] assets) =>
        new("v0.3.0", "0.3.0", null, "", assets.Select(name => new ReleaseAsset(name, new Uri("https://example.com/" + name), 10)).ToList());

    [Fact]
    public void OnlyAnInstallerInstallCanUpdateItself()
    {
        var release = Release("Waddle-0.3.0-windows-x64-setup.exe", "SHA256SUMS");
        Assert.False(UpdateInstall.IsInstallerInstall(_folder.Path));
        Assert.Equal(UpdateInstall.NotInstalledReason, UpdateInstall.CannotInstallReason(_folder.Path, release));
        Assert.Equal(UpdateInstall.NotInstalledReason, UpdateInstall.CannotInstallReason(null, release));

        _folder.Write("unins000.exe", [0]);
        Assert.True(UpdateInstall.IsInstallerInstall(_folder.Path));
        Assert.Null(UpdateInstall.CannotInstallReason(_folder.Path, release));
    }

    [Fact]
    public void AReleaseWithoutAnInstallerOrChecksumsCantBeInstalled()
    {
        _folder.Write("unins000.exe", [0]);
        Assert.Equal(UpdateInstall.NoInstallerReason, UpdateInstall.CannotInstallReason(_folder.Path, Release("SHA256SUMS")));
        Assert.Equal(UpdateInstall.NoInstallerReason,
            UpdateInstall.CannotInstallReason(_folder.Path, Release("Waddle-0.3.0-windows-x64-setup.exe")));
    }

    [Theory]
    [InlineData(@"C:\Program Files\Waddle", @"'C:\Program Files\Waddle'")]
    [InlineData(@"C:\Users\O'Brien\$env:x `n", @"'C:\Users\O''Brien\$env:x `n'")]
    [InlineData("C:\\Users\\Ann\u2019s", "'C:\\Users\\Ann\u2019\u2019s'")]
    [InlineData("", "''")]
    public void PowerShellQuotingIsLiteral(string text, string quoted)
    {
        Assert.Equal(quoted, UpdateInstall.QuotePowerShell(text));
    }

    [Fact]
    public void TheHelperWaitsThenInstallsThenRelaunches()
    {
        var script = UpdateInstall.HelperScript(
            @"C:\Temp\waddle-update-1\Waddle-0.3.0-windows-x64-setup.exe",
            @"C:\Users\O'Brien\AppData\Local\Programs\Waddle\Waddle.exe",
            4242,
            @"C:\Temp\waddle-update-1");

        Assert.Contains(@"$app = 'C:\Users\O''Brien\AppData\Local\Programs\Waddle\Waddle.exe'", script);
        Assert.Contains(@"$setup = 'C:\Temp\waddle-update-1\Waddle-0.3.0-windows-x64-setup.exe'", script);
        Assert.Contains("Get-Process -Name 'Waddle'", script);
        Assert.Contains("$_.Id -eq 4242", script);
        Assert.Contains("'/SILENT /SUPPRESSMSGBOXES /NORESTART'", script);
        var wait = script.IndexOf("Wait-Process", StringComparison.Ordinal);
        var install = script.IndexOf("$installer.WaitForExit()", StringComparison.Ordinal);
        var relaunch = script.IndexOf("$relaunch.FileName = $app", StringComparison.Ordinal);
        Assert.True(wait >= 0 && wait < install && install < relaunch);
    }

    [Fact]
    public void TheHelperSaysNothingWhenTheInstallerSucceeds()
    {
        Assert.Null(RunHelper("@echo %*> \"%~dp0..\\arguments\" & exit 0"));
        Assert.Equal(UpdateInstall.InstallerArguments, File.ReadAllText(Path.Combine(HelperFolder, "arguments")).Trim());
    }

    [Fact]
    public void TheHelperReportsAnInstallerThatFails()
    {
        Assert.StartsWith("The update wasn't installed. The installer ended with code 5.", RunHelper("@exit 5"));
    }

    [Fact]
    public void TheHelperReportsAnInstallerThatCantStart()
    {
        var message = RunHelper(installer: null);
        Assert.StartsWith("The update wasn't installed. ", message);
        Assert.DoesNotContain("ended with code", message);
    }

    // A name with characters that PowerShell treats specially.
    private string HelperFolder => Path.Combine(_folder.Path, "O'Brien [1]");

    /// <summary>
    /// Runs the real helper with batch files in place of the installer (null for a missing one) and of
    /// Waddle, checks that it deletes the download and relaunches, and returns the message it shows.
    /// The stand-in for Waddle has another name, so the helper doesn't wait for a copy that's in use.
    /// </summary>
    private string? RunHelper(string? installer)
    {
        var download = Directory.CreateDirectory(Path.Combine(HelperFolder, "download")).FullName;
        var setup = Path.Combine(download, "setup.cmd");
        if (installer != null) File.WriteAllText(setup, installer);
        var app = Path.Combine(HelperFolder, "waddle-test-app.cmd");
        File.WriteAllText(app, "@mkdir \"%~dp0relaunched %~1\" & exit");
        var relaunched = Path.Combine(HelperFolder, "relaunched " + UpdateInstall.RestoreSessionArgument);
        var message = Path.Combine(HelperFolder, "message");

        // Writes the message to a file instead of showing it. It waits for the relaunch, as a user might.
        var popup = $$"""
            function New-Object($TypeName, $ComObject) {
                if (-not $ComObject) { return Microsoft.PowerShell.Utility\New-Object $TypeName }
                [pscustomobject]@{} | Add-Member -PassThru ScriptMethod Popup {
                    while (-not (Test-Path -LiteralPath {{UpdateInstall.QuotePowerShell(relaunched)}})) { Start-Sleep -Milliseconds 50 }
                    [System.IO.File]::WriteAllText({{UpdateInstall.QuotePowerShell(message)}}, $args[0])
                }
            }

            """;
        var script = UpdateInstall.HelperScript(setup, app, int.MaxValue, download);
        using var helper = Process.Start(UpdateInstall.HelperStartInfo(popup + script))!;
        if (!helper.WaitForExit(TimeSpan.FromMinutes(1))) {
            helper.Kill(entireProcessTree: true);
            Assert.Fail("The helper didn't finish.");
        }

        Assert.True(SpinWait.SpinUntil(() => Directory.Exists(relaunched), TimeSpan.FromMinutes(1)));
        Assert.False(Directory.Exists(download));
        return File.Exists(message) ? File.ReadAllText(message) : null;
    }

    [Fact]
    public void TheHelperRunsHiddenWithAnEncodedScript()
    {
        const string script = "$app = 'C:\\a \"b\"'\nWrite-Output $app";
        var info = UpdateInstall.HelperStartInfo(script);

        Assert.EndsWith(@"WindowsPowerShell\v1.0\powershell.exe", info.FileName, StringComparison.OrdinalIgnoreCase);
        Assert.True(Path.IsPathRooted(info.FileName));
        Assert.False(info.UseShellExecute);
        Assert.True(info.CreateNoWindow);
        var arguments = info.ArgumentList.ToList();
        Assert.Contains("-NoProfile", arguments);
        var encoded = arguments.IndexOf("-EncodedCommand");
        Assert.True(encoded >= 0 && encoded == arguments.Count - 2);
        Assert.Equal(script, Encoding.Unicode.GetString(Convert.FromBase64String(arguments[^1])));
    }
}

/// <summary>Answers from a table of URLs, and 404 for the rest. Records what was asked for.</summary>
internal sealed class StubHandler : HttpMessageHandler
{
    private readonly Dictionary<string, byte[]> _responses = [];

    public sealed record Request(string Url, Dictionary<string, string> Headers);

    public List<Request> Requests { get; } = [];
    public IEnumerable<string> Requested => Requests.Select(request => request.Url);

    public void Add(string url, byte[] body) => _responses[new Uri(url).AbsoluteUri] = body;

    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
    {
        cancellationToken.ThrowIfCancellationRequested();
        var url = request.RequestUri!.AbsoluteUri;
        Requests.Add(new Request(url, request.Headers.ToDictionary(header => header.Key, header => string.Join(", ", header.Value))));
        var response = _responses.TryGetValue(url, out var body)
            ? new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent(body) }
            : new HttpResponseMessage(HttpStatusCode.NotFound);
        return Task.FromResult(response);
    }
}
