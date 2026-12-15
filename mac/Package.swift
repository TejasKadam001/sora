// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "UniversalSyncCast",
    platforms: [.macOS(.v13)],
    targets: [
        .executableTarget(name: "usynccast", path: "Sources/usynccast")
    ],
    swiftLanguageModes: [.v5]
)
