using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Waddle.Engine;

/// <summary>How a file was last being read.</summary>
public sealed class FileState
{
    public int Page { get; set; }
    public ZoomMode ZoomMode { get; set; } = ZoomMode.FitWidth;
    public double Zoom { get; set; } = 1;
    public int Rotation { get; set; }
    public bool TwoPage { get; set; }
    public bool SidebarVisible { get; set; } = true;
    public List<int> Bookmarks { get; set; } = [];
    public long LastUsed { get; set; }
}

public sealed class SessionEntry
{
    public string Path { get; set; } = "";
}

/// <summary>The annotation tools' options. Colours are #RRGGBB, with the Linux app's defaults.</summary>
public sealed class ToolDefaults
{
    public string HighlightColor { get; set; } = "#FFEB3B";
    public string UnderlineColor { get; set; } = "#2196F3";
    public string StrikeOutColor { get; set; } = "#E53935";
    public string NoteColor { get; set; } = "#FFD54F";
    public string TextColor { get; set; } = "#000000";
    public string PenColor { get; set; } = "#E53935";
    public double PenWidth { get; set; } = 2;
    public double FontSize { get; set; } = TextStyle.DefaultSize;
    public string TextFont { get; set; } = Engine.TextStyle.Helvetica;

    /// <summary>For new text boxes.</summary>
    [JsonIgnore]
    public TextStyle TextStyle
    {
        get => new(TextFont, FontSize, TextColor);
        set => (TextFont, FontSize, TextColor) = (value.Font, value.Size, value.Color);
    }
}

/// <summary>
/// Everything that persists, as one JSON file in %LOCALAPPDATA%\Waddle. WADDLE_CONFIG_DIR moves it,
/// which keeps test runs away from the user's real settings. Use it from the UI thread only.
/// </summary>
public sealed class AppSettings
{
    private const int MaxRecentFiles = 20;
    private const int MaxRememberedFiles = 500;
    private const int ReadAttempts = 10;
    private const int ReadRetryMs = 100;
    private const string ConfigDirectoryVariable = "WADDLE_CONFIG_DIR";

    private static readonly JsonSerializerOptions s_jsonOptions = new() { WriteIndented = true, RespectNullableAnnotations = true };

    public const double DefaultSidebarWidth = 250;
    public const double MinSidebarWidth = 200;
    public const double MaxSidebarWidth = 600;

    public const int DefaultWheelSpeed = 100;
    public const int MinWheelSpeed = 25;
    public const int MaxWheelSpeed = 300;

    private bool _couldntRead;
    private int _wheelSpeedPercent = DefaultWheelSpeed;

    public bool RestoreSession { get; set; } = true;
    public bool OpenInNewWindow { get; set; }
    public string PresentationScreen { get; set; } = "";
    public bool DarkPages { get; set; }
    public bool SearchMatchCase { get; set; }
    public bool SearchWholeWord { get; set; }
    /// <summary>Check GitHub for a newer release once a day. Preferences has the checkbox.</summary>
    public bool CheckForUpdates { get; set; } = true;
    /// <summary>When the last check succeeded, in UTC ticks. 0 means never.</summary>
    public long LastUpdateCheck { get; set; }
    /// <summary>A version the user chose to skip. Only a manual check offers it again.</summary>
    public string SkippedVersion { get; set; } = "";
    /// <summary>Where the main window was. Null until it has been closed once.</summary>
    public WindowPlacement? Window { get; set; }
    /// <summary>In DIPs, for every tab.</summary>
    public double SidebarWidth { get; set; } = DefaultSidebarWidth;
    /// <summary>How far the pages move per notch of the mouse wheel.</summary>
    public int WheelSpeedPercent
    {
        get => _wheelSpeedPercent;
        set => _wheelSpeedPercent = Math.Clamp(value, MinWheelSpeed, MaxWheelSpeed);
    }
    public ToolDefaults Tools { get; set; } = new();
    public List<string> RecentFiles { get; set; } = [];
    public List<SessionEntry> Session { get; set; } = [];
    public int SessionIndex { get; set; }
    public Dictionary<string, FileState> Files { get; set; } = [];

    /// <summary>WADDLE_CONFIG_DIR, or null when these are the user's real settings.</summary>
    public static string? TestDirectory =>
        Environment.GetEnvironmentVariable(ConfigDirectoryVariable) is { Length: > 0 } directory ? directory : null;

    public static string DefaultPath => Path.Combine(
        TestDirectory ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Waddle"),
        "settings.json");

    /// <summary>
    /// Damaged or missing settings give the defaults, so they can never stop the app starting. A damaged
    /// file is kept as settings.json.damaged, because the next save would overwrite it. If the file stays
    /// unreadable, because another program has it open, this run can't save.
    /// </summary>
    /// <param name="wait">For tests. Replaces the pause between two attempts.</param>
    public static AppSettings Load(string path, Action? wait = null)
    {
        for (var attempt = 1; ; ++attempt) {
            try {
                return Read(path);
            } catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException) {
                return new AppSettings();
            } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
                if (attempt == ReadAttempts) return new AppSettings { _couldntRead = true };
                if (wait != null) wait();
                else Thread.Sleep(ReadRetryMs);
            }
        }
    }

    private static AppSettings Read(string path)
    {
        try {
            return JsonSerializer.Deserialize<AppSettings>(File.ReadAllText(path), s_jsonOptions) ?? new AppSettings();
        } catch (JsonException) {
            File.Move(path, path + ".damaged", overwrite: true);
            return new AppSettings();
        }
    }

    /// <summary>Goes through a temp file, so a crash can't leave half a settings file.</summary>
    /// <exception cref="IOException">Also if <see cref="Load"/> couldn't read the file, so that it isn't lost.</exception>
    public void Save(string path)
    {
        if (_couldntRead) throw new IOException("They couldn't be read when Waddle started. Restart it to use them again.");
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var temp = path + ".tmp";
        File.WriteAllText(temp, JsonSerializer.Serialize(this, s_jsonOptions));
        File.Move(temp, path, overwrite: true);
    }

    private static string Key(string path) =>
        Convert.ToHexString(SHA1.HashData(Encoding.UTF8.GetBytes(path.ToLowerInvariant())));

    public FileState? GetFileState(string path) => Files.GetValueOrDefault(Key(path));

    /// <summary>The file's state, created if this is the first time it's been seen.</summary>
    public FileState FileStateFor(string path)
    {
        var key = Key(path);
        if (!Files.TryGetValue(key, out var state)) {
            state = new FileState();
            Files[key] = state;
        }
        state.LastUsed = DateTime.UtcNow.Ticks;
        while (Files.Count > MaxRememberedFiles) {
            var oldest = Files.MinBy(entry => entry.Value.LastUsed).Key;
            Files.Remove(oldest);
        }
        return state;
    }

    public static List<int> ToggledBookmark(List<int> bookmarks, int page)
    {
        var result = new List<int>(bookmarks);
        if (!result.Remove(page)) result.Add(page);
        result.Sort();
        return result;
    }

    public void AddRecentFile(string path)
    {
        RecentFiles.RemoveAll(file => string.Equals(file, path, StringComparison.OrdinalIgnoreCase));
        RecentFiles.Insert(0, path);
        if (RecentFiles.Count > MaxRecentFiles) RecentFiles.RemoveRange(MaxRecentFiles, RecentFiles.Count - MaxRecentFiles);
    }
}
