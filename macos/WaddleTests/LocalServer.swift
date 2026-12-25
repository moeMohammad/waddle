import Foundation
import Network

/// A tiny HTTP server on this Mac's loopback address, so tests can download without the network.
nonisolated final class LocalServer: Sendable {
    static let body = Data((0..<2_000_000).map { UInt8(truncatingIfNeeded: $0 / 7) })

    private let listener: NWListener
    private let queue = DispatchQueue(label: "LocalServer")

    static func start() async throws -> LocalServer {
        let server = try LocalServer()
        while server.listener.port == nil || server.listener.port == .any { try await Task.sleep(for: .milliseconds(5)) }
        return server
    }

    private init() throws {
        let parameters = NWParameters.tcp
        parameters.requiredLocalEndpoint = .hostPort(host: .ipv4(.loopback), port: .any)
        listener = try NWListener(using: parameters)
        listener.newConnectionHandler = { [queue] connection in
            connection.start(queue: queue)
            connection.receive(minimumIncompleteLength: 1, maximumLength: 65536) { data, _, _, _ in
                let path = String(decoding: data ?? Data(), as: UTF8.self).split(separator: " ").dropFirst().first ?? ""
                Self.answer(String(path), on: connection, queue: queue)
            }
        }
        listener.start(queue: queue)
    }

    deinit { listener.cancel() }

    /// `slow` sends the body in pieces, `endless` stops halfway, `cut` hangs up halfway, and
    /// `missing` is a 404 with a body.
    func url(_ path: String) -> URL { URL(string: "http://127.0.0.1:\(listener.port!.rawValue)/\(path)")! }

    private static func answer(_ path: String, on connection: NWConnection, queue: DispatchQueue) {
        let status = path == "/missing" ? "404 Not Found" : "200 OK"
        let head = "HTTP/1.1 \(status)\r\nContent-Length: \(body.count)\r\nConnection: close\r\n\r\n"
        connection.send(content: Data(head.utf8), completion: .idempotent)
        let whole = path == "/slow" || path == "/missing"
        let pieces = whole ? 10 : 5
        for i in 0..<pieces {
            queue.asyncAfter(deadline: .now() + .milliseconds(i * 40)) {
                let hangUp = i == pieces - 1 && path != "/endless"
                connection.send(content: body[i * body.count / 10..<(i + 1) * body.count / 10],
                                completion: .contentProcessed { _ in if hangUp { connection.cancel() } })
            }
        }
    }
}
