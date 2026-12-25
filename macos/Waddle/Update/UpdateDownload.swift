import CryptoKit
import Foundation

/// Downloads one file to a fixed place. Cancel the task it runs in to stop it.
nonisolated enum FileDownload {
    /// `progress` gets the number of bytes received so far.
    static func run(_ request: URLRequest, in session: URLSession, to destination: URL,
                    progress: @escaping @MainActor @Sendable (Int64) -> Void) async throws {
        let (file, response) = try await session.download(for: request, delegate: DownloadProgress(progress))
        defer { try? FileManager.default.removeItem(at: file) }     // still there unless it was moved
        try Task.checkCancellation()        // cancelled just as the download finished
        try UpdateFeed.checkStatus(response)
        try FileManager.default.moveItem(at: file, to: destination)
    }
}

/// The async download doesn't call the delegate's `didWriteData`, so this observes the task instead.
private nonisolated final class DownloadProgress: NSObject, URLSessionTaskDelegate, @unchecked Sendable {
    private let progress: @MainActor @Sendable (Int64) -> Void
    private var observation: NSKeyValueObservation?

    init(_ progress: @escaping @MainActor @Sendable (Int64) -> Void) { self.progress = progress }

    func urlSession(_ session: URLSession, didCreateTask task: URLSessionTask) {
        observation = task.observe(\.countOfBytesReceived) { [progress] task, _ in
            let received = task.countOfBytesReceived
            Task { @MainActor in progress(received) }
        }
    }
}

/// Size and SHA-256 checks for a downloaded file.
nonisolated enum UpdateVerification {
    static func sha256Hex(of file: URL) throws -> String {
        let handle = try FileHandle(forReadingFrom: file)
        defer { try? handle.close() }
        var hasher = SHA256()
        while let chunk = try handle.read(upToCount: 1 << 20), !chunk.isEmpty {
            hasher.update(data: chunk)
        }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
    }

    /// Throws unless the file has exactly `size` bytes and the given SHA-256 (hex, any case).
    static func verify(_ file: URL, size: Int64, sha256: String) throws {
        let attributes = try FileManager.default.attributesOfItem(atPath: file.path)
        let actual = (attributes[.size] as? NSNumber)?.int64Value ?? -1
        guard actual == size else { throw UpdateError.sizeMismatch }
        guard try sha256Hex(of: file) == sha256.lowercased() else { throw UpdateError.checksumMismatch }
    }
}
