import CryptoKit
import Foundation

/// Downloads one file to a fixed place, reporting progress on the main actor. Cancellable.
/// URLSession calls the delegate methods on its own queue, so this class is nonisolated and
/// guards its state with a lock.
nonisolated final class FileDownload: NSObject, URLSessionDownloadDelegate, @unchecked Sendable {
    private let destination: URL
    private let progress: @MainActor @Sendable (Int64) -> Void
    private let lock = NSLock()
    private var continuation: CheckedContinuation<Void, any Error>?
    private var task: URLSessionDownloadTask?
    private var fileError: (any Error)?
    private var cancelled = false

    /// `progress` gets the number of bytes written so far.
    init(to destination: URL, progress: @escaping @MainActor @Sendable (Int64) -> Void) {
        self.destination = destination
        self.progress = progress
        super.init()
    }

    /// Returns once the whole file is at `destination`. Throws `UpdateError.cancelled` after `cancel()`.
    func run(_ request: URLRequest) async throws {
        let session = URLSession(configuration: .ephemeral, delegate: self, delegateQueue: nil)
        defer { session.finishTasksAndInvalidate() }     // the session retains its delegate until then
        try await withCheckedThrowingContinuation { (c: CheckedContinuation<Void, any Error>) in
            let task = session.downloadTask(with: request)
            let alreadyCancelled = lock.withLock {
                continuation = c
                self.task = task
                return cancelled
            }
            task.resume()
            if alreadyCancelled { task.cancel() }
        }
    }

    func cancel() {
        let task = lock.withLock {
            cancelled = true
            return self.task
        }
        task?.cancel()
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask, didWriteData bytesWritten: Int64,
                    totalBytesWritten: Int64, totalBytesExpectedToWrite: Int64) {
        let progress = self.progress
        Task { @MainActor in progress(totalBytesWritten) }
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask,
                    didFinishDownloadingTo location: URL) {
        // The temporary file is deleted when this returns, so move it now.
        var error: (any Error)?
        if let http = downloadTask.response as? HTTPURLResponse, !(200..<300).contains(http.statusCode) {
            error = UpdateError.server(http.statusCode)
        } else {
            do {
                try? FileManager.default.removeItem(at: destination)
                try FileManager.default.moveItem(at: location, to: destination)
            } catch let moveError {
                error = moveError
            }
        }
        lock.withLock { fileError = error }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: (any Error)?) {
        let (c, wasCancelled, fileError) = lock.withLock {
            let c = continuation
            continuation = nil
            return (c, cancelled, self.fileError)
        }
        if wasCancelled || (error as? URLError)?.code == .cancelled {
            try? FileManager.default.removeItem(at: destination)
            c?.resume(throwing: UpdateError.cancelled)
        } else if let error = error ?? fileError {
            try? FileManager.default.removeItem(at: destination)
            c?.resume(throwing: error)
        } else {
            c?.resume()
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
    /// Deletes the file when it doesn't match.
    static func verify(_ file: URL, size: Int64, sha256: String) throws {
        do {
            let attributes = try FileManager.default.attributesOfItem(atPath: file.path)
            let actual = (attributes[.size] as? NSNumber)?.int64Value ?? -1
            guard actual == size else { throw UpdateError.sizeMismatch }
            guard try sha256Hex(of: file) == sha256.lowercased() else { throw UpdateError.checksumMismatch }
        } catch {
            try? FileManager.default.removeItem(at: file)
            throw error
        }
    }
}
