// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "M4Dashboard",
    platforms: [
        .macOS(.v14)
    ],
    dependencies: [
        .package(url: "https://github.com/OskarGroth/ZeroKit.git", from: "2.0.1")
    ],
    targets: [
        .executableTarget(
            name: "M4Dashboard",
            dependencies: [
                .product(name: "ZeroKitCore", package: "ZeroKit"),
                .product(name: "ZeroKitMac", package: "ZeroKit"),
                .product(name: "ZeroKitUI", package: "ZeroKit")
            ],
            resources: [.copy("Island.html")],
            linkerSettings: [
                .linkedFramework("AppKit"),
                .linkedFramework("IOKit"),
                .linkedFramework("Metal"),
                .linkedFramework("QuartzCore")
            ]
        )
    ]
)
