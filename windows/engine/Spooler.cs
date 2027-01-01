using System.Runtime.InteropServices;

namespace Waddle.Engine;

/// <summary>Takes a document out of the print queue. Windows' print dialog gives no way to cancel a job that has started.</summary>
public static unsafe partial class Spooler
{
    private const int EnumLocalAndConnected = 2 | 4;
    private const int DeleteJob = 5;
    private const int MaxJobs = 1000;

    [StructLayout(LayoutKind.Sequential)]
    private struct PrinterInfo4
    {
        public char* PrinterName;
        public char* ServerName;
        public uint Attributes;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct JobInfo1
    {
        public uint JobId;
        public char* PrinterName;
        public char* MachineName;
        public char* UserName;
        public char* Document;
        public char* DataType;
        public char* StatusText;
        public uint Status;
        public uint Priority;
        public uint Position;
        public uint TotalPages;
        public uint PagesPrinted;
        public fixed ushort Submitted[8];   // SYSTEMTIME, in UTC
    }

    [LibraryImport("winspool.drv", EntryPoint = "EnumPrintersW")]
    private static partial int EnumPrinters(int flags, IntPtr name, int level, byte* printers, int size, out int needed, out int count);

    [LibraryImport("winspool.drv", EntryPoint = "OpenPrinterW", StringMarshalling = StringMarshalling.Utf16)]
    private static partial int OpenPrinter(string name, out IntPtr printer, IntPtr defaults);

    [LibraryImport("winspool.drv", EntryPoint = "EnumJobsW")]
    private static partial int EnumJobs(IntPtr printer, int first, int count, int level, byte* jobs, int size, out int needed, out int returned);

    [LibraryImport("winspool.drv", EntryPoint = "SetJobW")]
    private static partial int SetJob(IntPtr printer, uint job, int level, IntPtr info, int command);

    [LibraryImport("winspool.drv")]
    private static partial int ClosePrinter(IntPtr printer);

    /// <summary>Deletes this user's jobs with that name that were sent since then. Slow, so run it on a worker.</summary>
    /// <returns>How many there were.</returns>
    public static int Delete(string document, DateTime sinceUtc)
    {
        var deleted = 0;
        foreach (var name in Printers()) {
            if (OpenPrinter(name, out var printer, 0) == 0) continue;
            try {
                foreach (var job in Jobs(printer, document, sinceUtc))
                    if (SetJob(printer, job, 0, 0, DeleteJob) != 0) ++deleted;
            } finally {
                _ = ClosePrinter(printer);
            }
        }
        return deleted;
    }

    private static List<string> Printers()
    {
        List<string> names = [];
        _ = EnumPrinters(EnumLocalAndConnected, 0, 4, null, 0, out var needed, out _);
        var buffer = new byte[Math.Max(needed, 1)];
        fixed (byte* p = buffer) {
            if (EnumPrinters(EnumLocalAndConnected, 0, 4, p, buffer.Length, out _, out var count) == 0) return names;
            for (var i = 0; i < count; ++i) names.Add(new string(((PrinterInfo4*)p)[i].PrinterName));
        }
        return names;
    }

    private static List<uint> Jobs(IntPtr printer, string document, DateTime sinceUtc)
    {
        List<uint> found = [];
        _ = EnumJobs(printer, 0, MaxJobs, 1, null, 0, out var needed, out _);
        if (needed == 0) return found;
        var buffer = new byte[needed];
        fixed (byte* p = buffer) {
            if (EnumJobs(printer, 0, MaxJobs, 1, p, buffer.Length, out _, out var count) == 0) return found;
            for (var i = 0; i < count; ++i) {
                ref var job = ref ((JobInfo1*)p)[i];
                var sent = new DateTime(job.Submitted[0], job.Submitted[1], job.Submitted[3], job.Submitted[4], job.Submitted[5], job.Submitted[6], DateTimeKind.Utc);
                var mine = new string(job.UserName).Equals(Environment.UserName, StringComparison.OrdinalIgnoreCase);
                if (mine && sent >= sinceUtc && new string(job.Document) == document) found.Add(job.JobId);
            }
        }
        return found;
    }
}
