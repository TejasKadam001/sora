import Foundation
import Darwin
import CoreWLAN

/// An IPv4 or IPv6 address + port, always stored as IPv6 (IPv4 becomes ::ffff:a.b.c.d) so ONE dual-stack
/// socket reaches everything — including cable links that only have an IPv6 link-local address.
struct Endpoint: Hashable, CustomStringConvertible {
    var sa: sockaddr_in6

    init(_ sa6: sockaddr_in6) { sa = sa6 }
    init(v4: sockaddr_in) {
        var s = sockaddr_in6()
        s.sin6_len = UInt8(MemoryLayout<sockaddr_in6>.size); s.sin6_family = sa_family_t(AF_INET6); s.sin6_port = v4.sin_port
        var a = v4.sin_addr
        withUnsafeMutableBytes(of: &s.sin6_addr) { b in
            for i in 0..<10 { b[i] = 0 }; b[10] = 0xff; b[11] = 0xff
            withUnsafeBytes(of: &a) { x in for i in 0..<4 { b[12 + i] = x[i] } }
        }
        sa = s
    }
    init?(raw: UnsafeRawBufferPointer) {
        guard raw.count >= 2 else { return nil }
        let fam = raw[1]
        if fam == UInt8(AF_INET), raw.count >= MemoryLayout<sockaddr_in>.size { self.init(v4: raw.loadUnaligned(as: sockaddr_in.self)) }
        else if fam == UInt8(AF_INET6), raw.count >= MemoryLayout<sockaddr_in6>.size { self.init(raw.loadUnaligned(as: sockaddr_in6.self)) }
        else { return nil }
    }

    private var bytes: [UInt8] { withUnsafeBytes(of: sa.sin6_addr) { Array($0) } }
    var isV4: Bool { let b = bytes; return b[0..<10].allSatisfy { $0 == 0 } && b[10] == 0xff && b[11] == 0xff }
    var isLinkLocalV6: Bool { let b = bytes; return !isV4 && b[0] == 0xfe && (b[1] & 0xc0) == 0x80 }
    var port: UInt16 { UInt16(bigEndian: sa.sin6_port) }
    var scopeInterface: String? {
        guard sa.sin6_scope_id != 0 else { return nil }
        var n = [CChar](repeating: 0, count: Int(IF_NAMESIZE))
        return if_indextoname(sa.sin6_scope_id, &n) != nil ? String(cString: n) : nil
    }
    var ip: String {
        let b = bytes
        if isV4 { return "\(b[12]).\(b[13]).\(b[14]).\(b[15])" }
        var a = sa.sin6_addr; var s = [CChar](repeating: 0, count: Int(INET6_ADDRSTRLEN))
        inet_ntop(AF_INET6, &a, &s, socklen_t(INET6_ADDRSTRLEN))
        return String(cString: s) + (scopeInterface.map { "%" + $0 } ?? "")
    }
    var description: String { ip }
    static func == (a: Endpoint, b: Endpoint) -> Bool { a.ip == b.ip && a.port == b.port }
    func hash(into h: inout Hasher) { h.combine(ip); h.combine(port) }
}

struct NetInterface: Hashable { let name: String; let ip: String; let isWiFi: Bool
    var label: String { NetInterface.label(name, isWiFi: isWiFi) }
    static func label(_ name: String, isWiFi: Bool) -> String {
        isWiFi ? "Wi-Fi" : name.hasPrefix("bridge") ? "Thunderbolt cable" : "Cable (\(name))"
    }
}

final class UDPSocket {
    let fd: Int32

    init(bindPort: UInt16?) throws {
        fd = socket(AF_INET6, SOCK_DGRAM, 0)
        guard fd >= 0 else { throw NSError(domain: "synccast", code: 1, userInfo: [NSLocalizedDescriptionKey: "socket() failed"]) }
        var zero: Int32 = 0, one: Int32 = 1
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, 4)                 // IPv4 + IPv6 on one socket
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, 4)
        var buf: Int32 = 1 << 20
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf, 4); setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buf, 4)
        var tv = timeval(tv_sec: 0, tv_usec: 250_000)                       // lets receive loops notice shutdown
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
        var svc: Int32 = Int32(NET_SERVICE_TYPE_VO)                          // Wi-Fi voice queue = least jitter
        setsockopt(fd, SOL_SOCKET, SO_NET_SERVICE_TYPE, &svc, 4)
        var a = sockaddr_in6()
        a.sin6_len = UInt8(MemoryLayout<sockaddr_in6>.size); a.sin6_family = sa_family_t(AF_INET6)
        a.sin6_port = (bindPort ?? 0).bigEndian; a.sin6_addr = in6addr_any
        let r = withUnsafePointer(to: &a) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(fd, $0, socklen_t(MemoryLayout<sockaddr_in6>.size)) } }
        guard r == 0 else {
            Darwin.close(fd)
            throw NSError(domain: "synccast", code: 2, userInfo: [NSLocalizedDescriptionKey: "Port \(bindPort ?? 0) is busy — is Sora already open?"])
        }
    }

    func close() { Darwin.close(fd) }

    func send(_ bytes: [UInt8], to e: Endpoint) {
        var s = e.sa
        bytes.withUnsafeBytes { p in
            withUnsafePointer(to: &s) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                _ = sendto(fd, p.baseAddress, p.count, 0, $0, socklen_t(MemoryLayout<sockaddr_in6>.size))
            } }
        }
    }

    /// Blocking receive (250 ms timeout). Returns nil on timeout/error.
    func recv(_ buf: inout [UInt8]) -> (n: Int, from: Endpoint)? {
        var st = sockaddr_storage(); var len = socklen_t(MemoryLayout<sockaddr_storage>.size)
        let n = buf.withUnsafeMutableBytes { p in
            withUnsafeMutablePointer(to: &st) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { recvfrom(fd, p.baseAddress, p.count, 0, $0, &len) } }
        }
        guard n >= 0 else { return nil }
        let e = withUnsafeBytes(of: &st) { Endpoint(raw: UnsafeRawBufferPointer(rebasing: $0[0..<Int(len)])) }
        return e.map { (n, $0) }
    }

    /// Every address a name resolves to (IPv4 and IPv6).
    static func resolve(_ host: String, port: UInt16) -> [Endpoint] {
        var hints = addrinfo(); hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_DGRAM
        var res: UnsafeMutablePointer<addrinfo>?
        guard getaddrinfo(host, String(port), &hints, &res) == 0 else { return [] }
        defer { freeaddrinfo(res) }
        var out = [Endpoint](); var p = res
        while let r = p {
            if let a = r.pointee.ai_addr, let e = Endpoint(raw: UnsafeRawBufferPointer(start: a, count: Int(r.pointee.ai_addrlen))) { out.append(e) }
            p = r.pointee.ai_next
        }
        return out
    }

    static var wifiName: String { CWWiFiClient.shared().interface()?.interfaceName ?? "en0" }

    /// Usable network links: Wi-Fi and any cable (Thunderbolt bridge, Ethernet/USB adapters).
    static func interfaces() -> [NetInterface] {
        let skip = ["lo", "awdl", "llw", "utun", "anpi", "ipsec", "gif", "stf", "ap"]
        let wifi = wifiName
        var v4 = [String: String](), v6 = [String: String](), order = [String]()
        var ifa: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&ifa) == 0 else { return [] }
        defer { freeifaddrs(ifa) }
        var p = ifa
        while let c = p {
            let i = c.pointee; p = i.ifa_next
            let name = String(cString: i.ifa_name)
            guard let sa = i.ifa_addr, (i.ifa_flags & UInt32(IFF_UP)) != 0, (i.ifa_flags & UInt32(IFF_LOOPBACK)) == 0,
                  !skip.contains(where: { name.hasPrefix($0) }),
                  let e = Endpoint(raw: UnsafeRawBufferPointer(start: sa, count: Int(sa.pointee.sa_len))) else { continue }
            if !order.contains(name) { order.append(name) }
            if e.isV4 { v4[name] = e.ip } else if e.isLinkLocalV6, v6[name] == nil { v6[name] = e.ip.components(separatedBy: "%")[0] + "%" + name }
        }
        return order.compactMap { n in (v4[n] ?? v6[n]).map { NetInterface(name: n, ip: $0, isWiFi: n == wifi) } }
    }

    /// Which of OUR links the OS uses to reach `e` (asks the routing table via connect + getsockname).
    static func link(to e: Endpoint) -> String {
        let wifi = wifiName
        if let s = e.scopeInterface { return NetInterface.label(s, isWiFi: s == wifi) }
        let fd = socket(AF_INET6, SOCK_DGRAM, 0); guard fd >= 0 else { return "?" }
        defer { Darwin.close(fd) }
        var zero: Int32 = 0; setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, 4)
        var s = e.sa
        let ok = withUnsafePointer(to: &s) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(fd, $0, socklen_t(MemoryLayout<sockaddr_in6>.size)) } }
        guard ok == 0 else { return "?" }
        var st = sockaddr_storage(); var len = socklen_t(MemoryLayout<sockaddr_storage>.size)
        _ = withUnsafeMutablePointer(to: &st) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { getsockname(fd, $0, &len) } }
        guard let local = withUnsafeBytes(of: &st, { Endpoint(raw: UnsafeRawBufferPointer(rebasing: $0[0..<Int(len)])) }) else { return "?" }
        if local.ip.hasPrefix("127.") || local.ip == "::1" { return "this Mac" }
        for i in interfaces() where i.ip == local.ip { return i.label }
        return "?"
    }
}
