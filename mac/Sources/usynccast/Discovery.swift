import Foundation

struct Found: Identifiable, Hashable { let id: String; let name: String; let hostName: String; let endpoints: [Endpoint]; let port: UInt16 }

/// Bonjour: the host announces itself on every link (Wi-Fi AND cable); the other Mac just taps the name. (Main thread only.)
final class Discovery: NSObject, NetServiceBrowserDelegate, NetServiceDelegate {
    private let browser = NetServiceBrowser()
    private var pub: NetService?
    private var resolving = [NetService]()
    private var found = [String: Found]()
    private(set) var ownName = ""
    var onChange: (([Found]) -> Void)?
    static let type = "_synccast._udp."

    func startBrowsing() { browser.delegate = self; browser.includesPeerToPeer = false; browser.searchForServices(ofType: Discovery.type, inDomain: "local.") }
    func stopBrowsing() { browser.stop(); resolving.forEach { $0.stop() }; resolving = []; found = [:]; onChange?([]) }

    func publish(name: String, port: UInt16) {
        ownName = name
        pub = NetService(domain: "local.", type: Discovery.type, name: name, port: Int32(port))
        pub?.publish()
    }
    func unpublish() { pub?.stop(); pub = nil; ownName = "" }

    func netServiceBrowser(_ b: NetServiceBrowser, didFind s: NetService, moreComing: Bool) {
        guard s.name != ownName else { return }
        s.delegate = self; resolving.append(s); s.resolve(withTimeout: 5)
    }
    func netServiceBrowser(_ b: NetServiceBrowser, didRemove s: NetService, moreComing: Bool) {
        found.removeValue(forKey: s.name); resolving.removeAll { $0.name == s.name }; notify()
    }
    func netServiceDidResolveAddress(_ s: NetService) {
        guard s.port > 0 else { return }
        let eps = (s.addresses ?? []).compactMap { d in d.withUnsafeBytes { Endpoint(raw: $0) } }
        let old = found[s.name]?.endpoints ?? []
        found[s.name] = Found(id: s.name, name: s.name, hostName: s.hostName ?? "", endpoints: Array(Set(old + eps)), port: UInt16(s.port))
        notify()
    }
    private func notify() { onChange?(found.values.sorted { $0.name < $1.name }) }
}
