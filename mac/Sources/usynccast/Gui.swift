import SwiftUI
import AppKit
import CoreImage.CIFilterBuiltins

// MARK: - Look: misty sky-blue world, deep navy cards, blurred photographic art, light serif headlines, pill buttons.

extension Color {
    init(hex: UInt32) { self.init(red: Double((hex >> 16) & 255) / 255, green: Double((hex >> 8) & 255) / 255, blue: Double(hex & 255) / 255) }
}
enum T {
    static let navy = Color(hex: 0x16324F), card = Color(hex: 0x0E1217)
    static let dim = Color.white.opacity(0.62)
    static let blueGrad = LinearGradient(colors: [Color(hex: 0x8FC0DC), Color(hex: 0x3D6593)], startPoint: .topLeading, endPoint: .bottomTrailing)
    static func sans(_ s: CGFloat, _ w: Font.Weight = .regular) -> Font { .system(size: s, weight: w) }
    static func serif(_ s: CGFloat) -> Font { .system(size: s, weight: .light, design: .serif) }
    static func healthWord(_ h: Int?) -> String { guard let h else { return "Waiting" }; return h >= 90 ? "Tight" : h >= 70 ? "Good" : "Rough" }
}

private struct WideKey: EnvironmentKey { static let defaultValue = false }
extension EnvironmentValues { var isWide: Bool { get { self[WideKey.self] } set { self[WideKey.self] = newValue } } }

let grainImage: NSImage = {
    let f = CIFilter.randomGenerator()
    guard let noise = f.outputImage?.cropped(to: CGRect(x: 0, y: 0, width: 300, height: 220)) else { return NSImage() }
    let g = CIFilter.colorControls(); g.inputImage = noise; g.saturation = 0; g.contrast = 1.6
    guard let out = g.outputImage, let cg = CIContext().createCGImage(out, from: CGRect(x: 0, y: 0, width: 300, height: 220)) else { return NSImage() }
    return NSImage(cgImage: cg, size: NSSize(width: 300, height: 220))
}()

/// Fine film grain: one pixel of noise per device pixel on a Retina screen.
let fineGrain: NSImage = {
    let f = CIFilter.randomGenerator()
    let r = CGRect(x: 0, y: 0, width: 256, height: 256)
    guard let noise = f.outputImage?.cropped(to: r) else { return NSImage() }
    let g = CIFilter.colorControls(); g.inputImage = noise; g.saturation = 0; g.contrast = 1.8
    guard let out = g.outputImage, let cg = CIContext().createCGImage(out, from: r) else { return NSImage() }
    return NSImage(cgImage: cg, size: NSSize(width: 128, height: 128))
}()

struct GrainLayer: View {
    var opacity: Double = 0.09
    var body: some View {
        Image(nsImage: fineGrain).resizable(resizingMode: .tile).opacity(opacity).allowsHitTesting(false).drawingGroup()
    }
}

// MARK: - Generated art: soft, blurred, photograph-like pictures (a figure in mist), different per seed.

struct SeededRandom {
    var state: UInt64
    init(_ seed: Int) { state = UInt64(truncatingIfNeeded: seed &* 2654435761 &+ 88172645463325252) }
    mutating func next() -> Double {
        state = state &* 6364136223846793005 &+ 1442695040888963407
        return Double((state >> 33) & 0xFFFFFF) / Double(0xFFFFFF)
    }
}

struct Blob { var w: CGFloat, h: CGFloat, x: CGFloat, y: CGFloat, rot: Double, color: Int, blur: CGFloat }

struct ArtRaw: View {
    let seed: Int, width: CGFloat, height: CGFloat
    var dot = true
    var body: some View {
        let kind = seed % 3
        let base: [Color] = kind == 0 ? [Color(hex: 0x9CC6DE), Color(hex: 0x3F6E9B), Color(hex: 0x0E2238)]
                          : kind == 1 ? [Color(hex: 0xDCE7EE), Color(hex: 0xA6BFCF), Color(hex: 0x5C7D94)]
                          : [Color(hex: 0x2E5576), Color(hex: 0x10263A), Color(hex: 0x02070C)]
        let palette: [Color] = kind == 0 ? [Color(hex: 0x050C14), .white, Color(hex: 0x1D4670), Color(hex: 0xBFE0F2)]
                             : kind == 1 ? [.white, Color(hex: 0x30495E), Color(hex: 0xEAF2F6), Color(hex: 0x7F9DB3)]
                             : [Color(hex: 0x4FB4E6), Color(hex: 0x1C5DA8), Color(hex: 0x000000), Color(hex: 0xA6DDF5)]
        let blobs = makeBlobs()
        var figRnd = SeededRandom(seed + 5)
        let figX = width * CGFloat(figRnd.next() * 0.3 - 0.15)
        ZStack {
            LinearGradient(colors: base, startPoint: .top, endPoint: .bottom)
            ForEach(0..<blobs.count, id: \.self) { i in
                Ellipse().fill(palette[blobs[i].color % palette.count].opacity(0.55)).frame(width: blobs[i].w, height: blobs[i].h)
                    .rotationEffect(.degrees(blobs[i].rot)).offset(x: blobs[i].x, y: blobs[i].y).blur(radius: blobs[i].blur)
            }
            Capsule().fill(Color.black.opacity(kind == 1 ? 0.35 : 0.6)).frame(width: width * 0.30, height: height * 0.8)
                .offset(x: figX, y: height * 0.15).blur(radius: 20)
            if dot {
                Circle().fill(palette[(seed + 1) % palette.count].opacity(0.7)).frame(width: width * 0.16, height: width * 0.16)
                    .offset(x: width * 0.04, y: -height * 0.22).blur(radius: 14)
            }
        }.frame(width: width, height: height).clipped()
    }
    private func makeBlobs() -> [Blob] {
        var rnd = SeededRandom(seed + 11)
        var out: [Blob] = []
        for i in 0..<7 {
            let w = CGFloat(0.3 + rnd.next() * 0.6) * width, h = CGFloat(0.3 + rnd.next() * 0.6) * height
            let x = CGFloat(rnd.next() - 0.5) * width * 0.9, y = CGFloat(rnd.next() - 0.5) * height * 0.9
            out.append(Blob(w: w, h: h, x: x, y: y, rot: rnd.next() * 180, color: i, blur: CGFloat(24 + rnd.next() * 26)))
        }
        return out
    }
}

@MainActor enum ArtCache {
    static var store: [String: NSImage] = [:]
    static func image(_ seed: Int, _ size: CGSize) -> NSImage {
        let key = "\(seed)-\(Int(size.width))x\(Int(size.height))"
        if let i = store[key] { return i }
        let r = ImageRenderer(content: ArtRaw(seed: seed, width: size.width, height: size.height))
        r.scale = 2
        let img = r.nsImage ?? NSImage()
        store[key] = img
        return img
    }
}

struct Art: View {
    let seed: Int; let size: CGSize
    var body: some View {
        ZStack {
            Image(nsImage: ArtCache.image(seed, size)).resizable().scaledToFill()
        }.frame(width: size.width, height: size.height).clipped()
    }
}

/// The status card's backdrop: the soft blue-grey cloud look, with fine rings instead of a bright dot.
/// It brightens and turns bluer when a device is connected.
struct StatusArt: View {
    var connected: Bool
    var body: some View {
        GeometryReader { geo in
            ZStack {
                ArtRaw(seed: 0, width: geo.size.width, height: geo.size.height, dot: false)
                // connected: a cool blue wash and a little more light
                LinearGradient(colors: [Color(hex: 0x4FB4E6), Color(hex: 0x1C5DA8)], startPoint: .topTrailing, endPoint: .bottomLeading)
                    .blendMode(.softLight).opacity(connected ? 0.75 : 0)
                Color(hex: 0x9FD4F2).opacity(connected ? 0.12 : 0)
                TimelineView(.animation(minimumInterval: 1.0 / 24)) { tl in
                    let t = tl.date.timeIntervalSinceReferenceDate
                    Canvas { ctx, size in
                        let c = CGPoint(x: size.width * 0.54, y: size.height * 0.30)
                        for i in 0..<9 {
                            let breathe = sin(t * 0.5 + Double(i) * 0.35) * 3
                            let r = 26 + CGFloat(i) * 22 + CGFloat(breathe)
                            let rect = CGRect(x: c.x - r, y: c.y - r, width: r * 2, height: r * 2)
                            let a = 0.34 * pow(1 - Double(i) / 9, 1.4)
                            ctx.stroke(Path(ellipseIn: rect), with: .color(.white.opacity(a)), lineWidth: i == 0 ? 1.4 : 0.8)
                        }
                        var core = Path(ellipseIn: CGRect(x: c.x - 3, y: c.y - 3, width: 6, height: 6))
                        ctx.fill(core, with: .color(.white.opacity(0.5))); core = Path()
                    }
                }
                GrainLayer(opacity: 0.12)
            }
        }
        .animation(.easeInOut(duration: 1.6), value: connected)
        .clipped()
    }
}

/// A "memory card": art with a tag on top and a title in the lower corner.
struct ArtCard<Content: View>: View {
    let seed: Int, base: CGFloat; let content: Content
    var status: Bool? = nil     // non-nil: use the animated status backdrop (true = connected)
    @Environment(\.isWide) private var wide
    init(seed: Int, height: CGFloat, status: Bool? = nil, @ViewBuilder content: () -> Content) { self.seed = seed; self.base = height; self.status = status; self.content = content() }
    var body: some View {
        let height = base * (wide ? 2.0 : 1.4)
        Color.clear.frame(maxWidth: .infinity).frame(height: height)
            .overlay(Group {
                if let s = status { StatusArt(connected: s) } else { Art(seed: seed, size: CGSize(width: 760, height: height)) }
            })
            .overlay(LinearGradient(colors: [.clear, Color.black.opacity(0.45)], startPoint: .center, endPoint: .bottom))
            .overlay(alignment: .topLeading) { content.padding(20) }
            .clipShape(RoundedRectangle(cornerRadius: 24, style: .continuous))
            .modifier(Rise())
    }
}

struct Cols<L: View, Rt: View>: View {
    let left: L, right: Rt
    @Environment(\.isWide) private var wide
    init(@ViewBuilder left: () -> L, @ViewBuilder right: () -> Rt) { self.left = left(); self.right = right() }
    var body: some View {
        if wide {
            HStack(alignment: .top, spacing: 16) {
                VStack(alignment: .leading, spacing: 16) { left }.frame(maxWidth: .infinity, alignment: .top)
                VStack(alignment: .leading, spacing: 16) { right }.frame(maxWidth: .infinity, alignment: .top)
            }
        } else {
            VStack(alignment: .leading, spacing: 16) { left; right }
        }
    }
}

struct Backdrop: View {
    var body: some View {
        ZStack {
            Color.black
            RadialGradient(colors: [Color(hex: 0x1B3550).opacity(0.55), .clear], center: UnitPoint(x: 0.5, y: -0.05), startRadius: 0, endRadius: 520)
            RadialGradient(colors: [Color(hex: 0x16324F).opacity(0.35), .clear], center: UnitPoint(x: 0.9, y: 1.05), startRadius: 0, endRadius: 460)
            GrainLayer(opacity: 0.10)
        }.ignoresSafeArea()
    }
}

// MARK: - Motion

extension Animation { static let snap = Animation.spring(response: 0.38, dampingFraction: 0.82) }

/// A soft ring that expands and fades while sharing is on.
struct PulseRing: View {
    var circle = false
    @State private var go = false
    var body: some View {
        Group {
            if circle { Circle().stroke(Color.white.opacity(0.6), lineWidth: 2) } else { Capsule().stroke(Color.white.opacity(0.6), lineWidth: 2) }
        }
        .scaleEffect(go ? 1.18 : 1).opacity(go ? 0 : 0.9)
        .animation(.easeOut(duration: 1.5).repeatForever(autoreverses: false), value: go)
        .onAppear { go = true }
        .allowsHitTesting(false)
    }
}
extension View {
    func sharingGlow(_ on: Bool, circle: Bool = false) -> some View {
        background(Group { if on { PulseRing(circle: circle) } })
    }
}

/// Cards drift up and fade in when they first appear.
struct Rise: ViewModifier {
    @State private var shown = false
    func body(content: Content) -> some View {
        content.opacity(shown ? 1 : 0).offset(y: shown ? 0 : 14)
            .onAppear { withAnimation(.easeOut(duration: 0.45)) { shown = true } }
    }
}

// MARK: - Controls

enum PillKind { case white, ghost, blue, black }
struct PillStyle: ButtonStyle {
    var kind: PillKind = .white, small = false, wide = false, big = false
    init(kind: PillKind = .white, small: Bool = false, wide: Bool = false, big: Bool = false) { self.kind = kind; self.small = small; self.wide = wide; self.big = big }
    init(filled: Bool, small: Bool = false) { self.kind = filled ? .white : .ghost; self.small = small }
    func makeBody(configuration c: Configuration) -> some View { PillBody(c: c, kind: kind, small: small, wide: wide, big: big) }
    struct PillBody: View {
        let c: ButtonStyleConfiguration; let kind: PillKind, small: Bool, wide: Bool, big: Bool
        @Environment(\.isEnabled) private var enabled
        @State private var hover = false
        var body: some View {
            let fg: Color = kind == .white ? T.navy : .white
            let lab = c.label.font(T.sans(small ? 11 : (big ? 16 : 13), .medium)).lineLimit(1)
                .padding(.horizontal, small ? 12 : 20).padding(.vertical, small ? 6 : (big ? 18 : 11)).foregroundStyle(fg)
            Group {
                if wide { lab.frame(maxWidth: .infinity) } else { lab.fixedSize() }
            }
            .background(back).overlay(Capsule().stroke(kind == .ghost ? Color.white.opacity(0.5) : Color.clear, lineWidth: 1))
            .opacity(enabled ? (c.isPressed ? 0.8 : 1) : 0.35)
            .scaleEffect(c.isPressed ? 0.95 : (hover && enabled ? 1.03 : 1))
            .animation(.easeOut(duration: 0.14), value: c.isPressed)
            .animation(.easeOut(duration: 0.18), value: hover)
            .onHover { hover = $0 }
        }
        @ViewBuilder private var back: some View {
            switch kind {
            case .white: Capsule().fill(Color.white)
            case .ghost: Capsule().fill(Color.white.opacity(0.06))
            case .blue: Capsule().fill(T.blueGrad)
            case .black: Capsule().fill(Color.black)
            }
        }
    }
}
struct ChipStyle: ButtonStyle {
    var selected: Bool
    func makeBody(configuration c: Configuration) -> some View {
        c.label.font(T.sans(11, .medium)).lineLimit(1).fixedSize().padding(.horizontal, 12).padding(.vertical, 6)
            .foregroundStyle(selected ? T.navy : Color.white.opacity(0.9))
            .background(Capsule().fill(selected ? Color.white : Color.white.opacity(0.06)))
            .overlay(Capsule().stroke(selected ? Color.white : Color.white.opacity(0.4), lineWidth: 1))
            .opacity(c.isPressed ? 0.8 : 1)
            .scaleEffect(c.isPressed ? 0.94 : 1)
            .animation(.easeOut(duration: 0.14), value: c.isPressed)
            .animation(.easeOut(duration: 0.2), value: selected)
    }
}
struct Chip: View {
    let title: String; let selected: Bool; let action: () -> Void
    var body: some View { Button(title, action: action).buttonStyle(ChipStyle(selected: selected)) }
}
/// The outlined "MEMORY CARD" label.
struct Tag: View {
    let text: String
    var body: some View {
        Text(text.uppercased()).font(T.sans(10, .medium)).tracking(0.6).foregroundStyle(.white.opacity(0.95))
            .padding(.horizontal, 11).padding(.vertical, 5)
            .background(Capsule().fill(Color.white.opacity(0.08))).overlay(Capsule().stroke(Color.white.opacity(0.6), lineWidth: 1))
    }
}
struct CardMod: ViewModifier {
    func body(content: Content) -> some View {
        content.padding(20).frame(maxWidth: .infinity, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: 24, style: .continuous).fill(T.card.opacity(0.94)))
            .overlay(RoundedRectangle(cornerRadius: 24, style: .continuous).stroke(Color.white.opacity(0.10), lineWidth: 1))
            .modifier(Rise())
    }
}
struct BlueCardMod: ViewModifier {
    func body(content: Content) -> some View {
        content.padding(20).frame(maxWidth: .infinity, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: 24, style: .continuous).fill(T.blueGrad))
            .overlay(RoundedRectangle(cornerRadius: 24, style: .continuous).stroke(Color.white.opacity(0.25), lineWidth: 1))
            .modifier(Rise())
    }
}
extension View {
    func card() -> some View { modifier(CardMod()) }
    func blueCard() -> some View { modifier(BlueCardMod()) }
}

struct Title: View { let text: String
    var body: some View { Text(text).font(T.serif(22)).foregroundStyle(.white) }
}
struct Caption: View {
    let text: String
    var body: some View {
        Text(text).font(T.sans(12)).lineSpacing(4).foregroundStyle(T.dim)
            .frame(maxWidth: .infinity, alignment: .leading).fixedSize(horizontal: false, vertical: true)
    }
}
struct Hairline: View { var body: some View { Rectangle().fill(Color.white.opacity(0.10)).frame(height: 1) } }
struct LinkPill: View {
    let text: String; var strong = false
    var body: some View {
        Text("#" + text.uppercased().replacingOccurrences(of: "-", with: "")).font(T.sans(10, .medium)).foregroundStyle(.white)
            .padding(.horizontal, 10).padding(.vertical, 4).background(Capsule().fill(Color.white.opacity(strong ? 0.28 : 0.14)))
            .overlay(Capsule().stroke(Color.white.opacity(0.45), lineWidth: 1))
    }
}
struct Field: View {
    let placeholder: String; @Binding var text: String; var mono = false; var center = false; var onSubmit: () -> Void = {}
    var body: some View {
        TextField("", text: $text, prompt: Text(placeholder).foregroundColor(Color.white.opacity(0.4)))
            .textFieldStyle(.plain).font(mono ? T.serif(22) : T.sans(15)).tracking(mono && !text.isEmpty ? 8 : 0)
            .multilineTextAlignment(center ? .center : .leading).foregroundStyle(.white)
            .padding(.horizontal, 22).padding(.vertical, 14)
            .background(Capsule().fill(Color.white.opacity(0.07))).overlay(Capsule().stroke(Color.white.opacity(0.35), lineWidth: 1))
            .onSubmit(onSubmit)
    }
}
struct MinimalSlider: View {
    @Binding var value: Double
    var body: some View {
        GeometryReader { g in
            let w = g.size.width, t = max(0, min(1, value / 100))
            ZStack(alignment: .leading) {
                Capsule().fill(Color.white.opacity(0.25)).frame(height: 4)
                Capsule().fill(Color.white).frame(width: max(4, w * t), height: 4)
                Circle().fill(Color.white).frame(width: 18, height: 18).shadow(color: .black.opacity(0.25), radius: 4, y: 1).offset(x: min(max(0, w * t - 9), w - 18))
            }
            .frame(height: 26).contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0).onChanged { v in value = Double(max(0, min(1, v.location.x / w))) * 100 })
        }.frame(height: 26)
    }
}
struct MinimalToggle: View {
    @Binding var on: Bool
    var body: some View {
        Button { on.toggle() } label: {
            Capsule().fill(on ? Color.white : Color.white.opacity(0.2)).frame(width: 42, height: 24)
                .overlay(Circle().fill(on ? T.navy : Color.white).frame(width: 18, height: 18).offset(x: on ? 9 : -9))
                .animation(.easeOut(duration: 0.15), value: on)
        }.buttonStyle(.plain)
    }
}

/// A four-point star that turns, pulses and twinkles, with a soft halo.
struct Sparkle: View {
    var size: CGFloat = 22
    @State private var go = false
    var body: some View {
        ZStack {
            Circle().fill(RadialGradient(colors: [Color.white.opacity(0.30), Color.white.opacity(0.10), .clear], center: .center, startRadius: 0, endRadius: size * 1.5))
                .frame(width: size * 3, height: size * 3).scaleEffect(go ? 1.15 : 0.7).opacity(go ? 0.9 : 0.3)
            Image(systemName: "sparkle").font(.system(size: size, weight: .medium)).foregroundStyle(.white)
                .scaleEffect(go ? 1.2 : 0.82).rotationEffect(.degrees(go ? 90 : 0)).opacity(go ? 1 : 0.7)
        }
        .frame(width: size * 3, height: size * 1.6)
        .animation(.easeInOut(duration: 2.4).repeatForever(autoreverses: true), value: go)
        .onAppear { go = true }
    }
}

/// The Sora logo (white lotus), loaded from the app bundle.
let logoImage: NSImage? = Bundle.main.url(forResource: "logo", withExtension: "png").flatMap { NSImage(contentsOf: $0) }
struct Flower: View {
    var size: CGFloat = 28
    var animate = true
    @State private var breathe = false
    var body: some View {
        if let img = logoImage {
            Image(nsImage: img).resizable().interpolation(.high).scaledToFit().frame(width: size, height: size)
                .scaleEffect(breathe ? 1.05 : 0.97).rotationEffect(.degrees(breathe ? 3 : -3))
                .animation(.easeInOut(duration: 3.2).repeatForever(autoreverses: true), value: breathe)
                .onAppear { if animate { breathe = true } }
        } else {
            Circle().stroke(Color.white, lineWidth: 2).frame(width: size * 0.8, height: size * 0.8).frame(width: size, height: size)
        }
    }
}

/// Logo and name. Both draw themselves in, then a light shimmer passes over the name. No ring.
struct LogoLockup: View {
    var size: CGFloat = 46
    var fontSize: CGFloat = 34
    var vertical = false
    @State private var drawn = false
    @State private var sweep = false
    private var name: some View {
        HStack(spacing: 0) {
            ForEach(Array("Sora".enumerated()), id: \.offset) { i, ch in
                Text(String(ch)).font(T.serif(fontSize)).foregroundStyle(.white)
                    .opacity(drawn ? 1 : 0).offset(y: drawn ? 0 : 12)
                    .animation(.easeOut(duration: 0.7).delay(0.3 + Double(i) * 0.1), value: drawn)
            }
        }.tracking(2)
    }
    private var mark: some View {
        Flower(size: size)
            .scaleEffect(drawn ? 1 : 0.4).rotationEffect(.degrees(drawn ? 0 : -140)).opacity(drawn ? 1 : 0)
            .animation(.spring(response: 0.9, dampingFraction: 0.65), value: drawn)
    }
    private var shimmeredName: some View {
        name.overlay(
            GeometryReader { geo in
                LinearGradient(colors: [.clear, Color.white.opacity(0.9), .clear], startPoint: .leading, endPoint: .trailing)
                    .frame(width: geo.size.width * 0.5)
                    .offset(x: sweep ? geo.size.width : -geo.size.width * 0.5)
                    .animation(.easeInOut(duration: 3.4).repeatForever(autoreverses: false), value: sweep)
            }.mask(name).blendMode(.plusLighter).allowsHitTesting(false)
        )
    }
    var body: some View {
        Group {
            if vertical { VStack(spacing: size * 0.25) { mark; shimmeredName } }
            else { HStack(spacing: size * 0.28) { mark; shimmeredName } }
        }
        .onAppear {
            drawn = true
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.4) { sweep = true }
        }
    }
}

/// Fades and lifts into place after a delay.
struct Appear: ViewModifier {
    var delay: Double
    @State private var shown = false
    func body(content: Content) -> some View {
        content.opacity(shown ? 1 : 0).offset(y: shown ? 0 : 16)
            .onAppear { withAnimation(.easeOut(duration: 0.8).delay(delay)) { shown = true } }
    }
}
extension View { func appear(_ delay: Double) -> some View { modifier(Appear(delay: delay)) } }

/// First launch: a welcome screen, then a screen to choose the name everyone else will see.
struct Onboarding: View {
    @ObservedObject var c: Controller
    @State private var step = 0
    @State private var name = ""
    @State private var glow = false
    private var trimmed: String { name.trimmingCharacters(in: .whitespacesAndNewlines) }
    var body: some View {
        ZStack {
            LinearGradient(colors: [Color(hex: 0x040B14), Color(hex: 0x0D2640), Color(hex: 0x2A5580)], startPoint: .top, endPoint: .bottom)
            RadialGradient(colors: [Color(hex: 0xD6E8F5).opacity(glow ? 0.95 : 0.7), .clear], center: UnitPoint(x: 0.5, y: 1.08), startRadius: 0, endRadius: 520)
            GrainLayer(opacity: 0.12).blendMode(.overlay)
            GrainLayer(opacity: 0.05)
            ZStack {
                if step == 0 { welcome.transition(.asymmetric(insertion: .opacity, removal: .move(edge: .leading).combined(with: .opacity))) }
                else { setup.transition(.asymmetric(insertion: .move(edge: .trailing).combined(with: .opacity), removal: .opacity)) }
            }
        }
        .onAppear { withAnimation(.easeInOut(duration: 4).repeatForever(autoreverses: true)) { glow = true } }
    }

    private var welcome: some View {
        VStack(spacing: 0) {
            Spacer(minLength: 30)
            VStack(spacing: 16) {
                Text("Your music, in perfect sync, everywhere").font(T.serif(34)).multilineTextAlignment(.center).foregroundStyle(.white).fixedSize(horizontal: false, vertical: true)
                Text("One song, every speaker, all at the same moment.").font(T.sans(14)).multilineTextAlignment(.center).foregroundStyle(.white.opacity(0.75))
            }.appear(0.3)
            Spacer()
            LogoLockup(size: 84, fontSize: 40, vertical: true)
            Spacer()
            Button("Get started") { withAnimation(.snap) { step = 1 } }.buttonStyle(PillStyle(kind: .black, wide: true, big: true)).appear(1.2)
            Text("Sound is more than a speaker").font(T.sans(13)).foregroundStyle(Color(hex: 0x16324F)).padding(.top, 18).appear(1.4)
        }.padding(.horizontal, 28).padding(.vertical, 36).frame(maxWidth: 520)
    }

    private var setup: some View {
        VStack(spacing: 0) {
            HStack {
                Button { withAnimation(.snap) { step = 0 } } label: {
                    HStack(spacing: 6) { Image(systemName: "chevron.left").font(.system(size: 12, weight: .semibold)); Text("Back").font(T.sans(14)) }.foregroundStyle(.white.opacity(0.85))
                }.buttonStyle(.plain)
                Spacer()
            }
            Spacer()
            VStack(spacing: 16) {
                Flower(size: 52)
                Text("What should we call you?").font(T.serif(34)).multilineTextAlignment(.center).foregroundStyle(.white)
                Text("This name is shown to everyone you connect with.").font(T.sans(14)).multilineTextAlignment(.center).foregroundStyle(.white.opacity(0.75))
            }.appear(0.1)
            Field(placeholder: Profile.deviceName, text: $name, center: true, onSubmit: { if !trimmed.isEmpty { go() } }).padding(.top, 34).appear(0.3)
            Spacer()
            Button("Continue") { go() }.buttonStyle(PillStyle(kind: .black, wide: true, big: true)).disabled(trimmed.isEmpty).appear(0.5)
            Text("You can change it any time in Settings.").font(T.sans(13)).foregroundStyle(Color(hex: 0x16324F)).padding(.top, 18).appear(0.6)
        }.padding(.horizontal, 28).padding(.vertical, 36).frame(maxWidth: 520)
    }
    private func go() { withAnimation(.easeInOut(duration: 0.6)) { c.finishOnboarding(trimmed) } }
}

func qrImage(_ text: String) -> NSImage {
    let f = CIFilter.qrCodeGenerator(); f.message = Data(text.utf8); f.correctionLevel = "M"
    guard let out = f.outputImage?.transformed(by: CGAffineTransform(scaleX: 8, y: 8)),
          let cg = CIContext().createCGImage(out, from: out.extent) else { return NSImage() }
    return NSImage(cgImage: cg, size: NSSize(width: out.extent.width, height: out.extent.height))
}

// MARK: - App shell

final class AppDelegate: NSObject, NSApplicationDelegate {
    func applicationShouldTerminateAfterLastWindowClosed(_ app: NSApplication) -> Bool { false }   // keeps playing from the menu bar
}

struct UniversalSyncCastApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) var delegate
    @ObservedObject private var c = Controller.shared
    var body: some Scene {
        WindowGroup("Sora", id: "main") { ContentView(c: c) }.defaultSize(width: 410, height: 880)
        MenuBarExtra { MiniPlayer(c: c) } label: { Image(systemName: "waveform") }.menuBarExtraStyle(.window)
    }
}

struct NavBar: View {
    @ObservedObject var c: Controller
    @Namespace private var ns
    private func icon(_ t: AppTab) -> String {
        switch t { case .play: return "play.circle"; case .speakers: return "hifispeaker"; case .listen: return "antenna.radiowaves.left.and.right"; case .settings: return "slider.horizontal.3" }
    }
    var body: some View {
        HStack(spacing: 12) {
            HStack(spacing: 2) {
                ForEach(AppTab.allCases) { t in
                    let on = c.tab == t
                    HStack(spacing: 8) {
                        Image(systemName: icon(t)).font(.system(size: 14, weight: .medium))
                        if on { Text(t.rawValue).font(T.sans(12, .medium)).lineLimit(1).transition(.opacity.combined(with: .scale(scale: 0.8, anchor: .leading))) }
                    }
                    .foregroundStyle(on ? Color.white : Color.white.opacity(0.55))
                    .frame(maxWidth: on ? .infinity : 62).frame(height: 44)
                    .background { if on { Capsule().fill(Color.white.opacity(0.14)).matchedGeometryEffect(id: "navSel", in: ns) } }
                    .contentShape(Rectangle())
                    .onTapGesture { withAnimation(.snap) { c.tab = t } }
                }
            }.padding(5).frame(maxWidth: .infinity).background(Capsule().fill(Color(hex: 0x0A0F15)))
            if c.mode == .host {
                Button { withAnimation(.snap) { c.toggleLive() } } label: {
                    Image(systemName: c.isMirroring ? "stop.fill" : "waveform").font(.system(size: 14, weight: .semibold)).foregroundStyle(T.navy)
                        .frame(width: 54, height: 54).background(Circle().fill(Color.white))
                        .scaleEffect(c.isMirroring ? 1.06 : 1)
                }.buttonStyle(.plain).sharingGlow(c.isMirroring, circle: true)
            }
        }
    }
}

func tabIcon(_ t: AppTab) -> String {
    switch t { case .play: return "play.circle"; case .speakers: return "hifispeaker"; case .listen: return "antenna.radiowaves.left.and.right"; case .settings: return "slider.horizontal.3" }
}

/// Large-screen navigation: a rail on the left with the logo, pages and the main action.
struct Sidebar: View {
    @ObservedObject var c: Controller
    @Namespace private var ns
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            LogoLockup(size: 46, fontSize: 32).padding(.leading, 2).padding(.top, 4).padding(.bottom, 46)
            ForEach(AppTab.allCases) { t in
                let on = c.tab == t
                Button { withAnimation(.snap) { c.tab = t } } label: {
                    HStack(spacing: 12) {
                        Image(systemName: tabIcon(t)).font(.system(size: 14, weight: .medium)).frame(width: 20)
                        Text(t.rawValue).font(T.sans(14, .medium))
                        Spacer()
                    }
                    .foregroundStyle(on ? Color.white : Color.white.opacity(0.55))
                    .padding(.horizontal, 16).padding(.vertical, 12)
                    .background { if on { Capsule().fill(Color.white.opacity(0.14)).overlay(Capsule().stroke(Color.white.opacity(0.25), lineWidth: 1)).matchedGeometryEffect(id: "sideSel", in: ns) } }
                    .contentShape(Capsule())
                }.buttonStyle(.plain)
            }
            Spacer()
            if c.mode == .host {
                Text("JOIN CODE").font(T.sans(10, .medium)).tracking(1.2).foregroundStyle(T.dim).padding(.leading, 6)
                Text(c.requirePin ? c.pin : "Open").font(.system(size: 34, weight: .ultraLight, design: .serif)).foregroundStyle(.white).padding(.leading, 6).padding(.bottom, 12)
                Button(c.isMirroring ? "Stop sharing" : "Start sharing") { withAnimation(.snap) { c.toggleLive() } }.buttonStyle(PillStyle(kind: .blue, wide: true)).sharingGlow(c.isMirroring)
            }
        }
        .padding(18).frame(width: 220).frame(maxHeight: .infinity)
        .background(RoundedRectangle(cornerRadius: 28, style: .continuous).fill(T.card))
        .overlay(RoundedRectangle(cornerRadius: 28, style: .continuous).stroke(Color.white.opacity(0.10), lineWidth: 1))
    }
}

/// Large-screen right column: always-visible health, speakers and master volume, so the screen is never empty.
struct RightRail: View {
    @ObservedObject var c: Controller
    var body: some View {
        let others = c.devices.filter { !$0.isLocal }
        ScrollView(showsIndicators: false) {
            VStack(alignment: .leading, spacing: 16) {
                ArtCard(seed: 4, height: 150) {
                    VStack(alignment: .leading) {
                        Tag(text: c.mode == .join ? "Listening" : "Sync health")
                        Spacer()
                        HStack(alignment: .lastTextBaseline) {
                            Text(T.healthWord(c.mode == .join ? (c.stats.connected ? c.stats.health : nil) : c.health)).font(T.serif(34)).foregroundStyle(.white)
                            Spacer()
                            Text(c.mode == .join ? (c.stats.connected ? "\(c.stats.health)" : "--") : (c.health.map(String.init) ?? "--")).font(T.serif(34)).foregroundStyle(.white.opacity(0.9))
                        }
                    }
                }
                VStack(alignment: .leading, spacing: 14) {
                    Title(text: "Volume")
                    HStack(spacing: 14) {
                        MinimalSlider(value: Binding(get: { Double(c.master) }, set: { c.master = Int($0) }))
                        Text("\(c.master)").font(T.sans(13, .medium)).foregroundStyle(.white).frame(width: 28, alignment: .trailing)
                    }
                    Button(c.muteAll ? "Muted" : "Mute all") { c.muteAll.toggle() }.buttonStyle(PillStyle(filled: c.muteAll, small: true))
                }.card()
                VStack(alignment: .leading, spacing: 12) {
                    Title(text: "Speakers")
                    if others.isEmpty { Caption(text: "None connected yet. Share the join code and they appear here.") }
                    ForEach(others) { d in
                        HStack(spacing: 10) {
                            Circle().fill(Color.white.opacity(d.s.mute ? 0.25 : 1)).frame(width: 7, height: 7)
                            Text(d.name).font(T.sans(13, .medium)).foregroundStyle(.white).lineLimit(1)
                            Spacer()
                            if let s = d.status { Text("\(s.health)").font(T.sans(12)).foregroundStyle(T.dim) }
                        }.padding(.vertical, 4)
                    }
                }.card()
                ArtCard(seed: 1, height: 110) {
                    VStack(alignment: .leading) {
                        Tag(text: "Join code")
                        Spacer()
                        Text(c.requirePin ? c.pin : "Open").font(.system(size: 40, weight: .ultraLight, design: .serif)).foregroundStyle(.white)
                    }
                }
                VStack(alignment: .leading, spacing: 10) {
                    Title(text: "Shortcuts")
                    Caption(text: "Control + Option + Up or Down changes volume anywhere. Control + Option + M mutes.")
                }.card()
            }
        }
    }
}

struct ContentView: View {
    @ObservedObject var c: Controller
    var body: some View {
        GeometryReader { g in
            let wide = g.size.width >= 900, rail = g.size.width >= 1300
            Group {
                if !c.onboarded { Onboarding(c: c).transition(.opacity) }
                else if wide { desktop(rail: rail) } else { phone }
            }
            .environment(\.isWide, wide)
            .frame(width: g.size.width, height: g.size.height)
        }
        .frame(minWidth: 340, minHeight: 600)
        .background(Backdrop())
        .overlay(GrainLayer(opacity: 0.035).ignoresSafeArea())
        .preferredColorScheme(.dark)
        .overlay(alignment: .top) {
            if let t = c.toast {
                HStack(spacing: 8) { Image(systemName: "waveform").font(.system(size: 12, weight: .medium)); Text(t).font(T.sans(13, .medium)) }
                    .foregroundStyle(.white).padding(.horizontal, 16).padding(.vertical, 10)
                    .background(Capsule().fill(.ultraThinMaterial)).overlay(Capsule().stroke(Color.white.opacity(0.25), lineWidth: 0.6))
                    .padding(.top, 14).transition(.move(edge: .top).combined(with: .opacity))
            }
        }
        .onAppear { c.refreshApps() }
    }

    @ViewBuilder private var page: some View {
        switch c.tab {
        case .play: PlayView(c: c)
        case .speakers: SpeakersView(c: c)
        case .listen: ListenView(c: c)
        case .settings: SettingsView(c: c)
        }
    }

    private var messageBar: some View {
        Group {
            if let m = c.message {
                HStack(alignment: .top) {
                    Text(m).font(T.sans(12)).foregroundStyle(.white).lineSpacing(4).fixedSize(horizontal: false, vertical: true)
                    Spacer()
                    Button { c.message = nil } label: { Image(systemName: "xmark").font(.system(size: 10, weight: .bold)).foregroundStyle(.white) }.buttonStyle(.plain)
                }.padding(.horizontal, 18).padding(.vertical, 12).background(RoundedRectangle(cornerRadius: 18).fill(Color(hex: 0x1A2028)))
            }
        }
    }

    private var phone: some View {
        phoneBody.frame(maxWidth: 520).frame(maxWidth: .infinity)
    }
    private var phoneBody: some View {
        ZStack(alignment: .bottom) {
            ScrollView(showsIndicators: false) {
                VStack(alignment: .leading, spacing: 16) { page }.id(c.tab).transition(.opacity.combined(with: .offset(y: 16))).padding(.horizontal, 16).padding(.top, 104).padding(.bottom, 100)
            }
            // The name floats over the page. Content slides under it and softly blurs and fades out.
            VStack(spacing: 0) {
                ZStack(alignment: .topLeading) {
                    Rectangle().fill(.ultraThinMaterial)
                        .mask(LinearGradient(stops: [.init(color: .black, location: 0), .init(color: .black, location: 0.55), .init(color: .clear, location: 1)], startPoint: .top, endPoint: .bottom))
                    LinearGradient(colors: [Color.black.opacity(0.85), Color.black.opacity(0.55), .clear], startPoint: .top, endPoint: .bottom)
                    LogoLockup(size: 44, fontSize: 31).padding(.horizontal, 24).padding(.top, 26)
                }.frame(height: 118)
                Spacer()
            }.allowsHitTesting(false)
            VStack(spacing: 10) { messageBar; NavBar(c: c) }.padding(.horizontal, 16).padding(.bottom, 14)
        }
    }

    private func desktop(rail: Bool) -> some View {
        HStack(alignment: .top, spacing: 16) {
            Sidebar(c: c)
            VStack(spacing: 10) {
                ScrollView(showsIndicators: false) {
                    VStack(alignment: .leading, spacing: 16) {
                        VStack(alignment: .leading, spacing: 4) {
                            Text(c.tab.rawValue).font(T.serif(40)).foregroundStyle(.white)
                            Text(c.mode == .join ? "Listening mode" : "Host mode").font(T.sans(13)).foregroundStyle(T.dim)
                        }.padding(.bottom, 6)
                        VStack(alignment: .leading, spacing: 16) { page }.id(c.tab).transition(.opacity.combined(with: .offset(y: 16)))
                    }.padding(.bottom, 20)
                }
                messageBar
            }.frame(maxWidth: .infinity)
            if rail { RightRail(c: c).frame(width: 300) }
        }.padding(16)
    }
}

/// Live output level: a thin bar that follows the sound.
struct LevelBar: View {
    @ObservedObject var c: Controller
    var body: some View {
        TimelineView(.animation(minimumInterval: 1.0 / 30)) { _ in
            let v = CGFloat(min(1, sqrt(Double(c.level()))))     // square root, so quiet sound still shows
            GeometryReader { geo in
                ZStack(alignment: .leading) {
                    Capsule().fill(Color.white.opacity(0.18))
                    Capsule().fill(LinearGradient(colors: [Color.white.opacity(0.55), .white], startPoint: .leading, endPoint: .trailing))
                        .frame(width: max(4, geo.size.width * v))
                }
            }
        }.frame(height: 4).accessibilityLabel("Output level")
    }
}

/// Small pill saying which sample size is playing.
struct BitTag: View {
    var bits: Int
    var body: some View {
        if bits > 0 {
            Text("\(bits)-bit").font(T.sans(11, .semibold)).foregroundStyle(.white).padding(.horizontal, 9).padding(.vertical, 3)
                .background(Capsule().fill(Color.white.opacity(bits == 24 ? 0.28 : 0.14))).overlay(Capsule().stroke(Color.white.opacity(0.35), lineWidth: 0.6))
        }
    }
}

/// "Now playing" line, shown on every device.
struct NowPlayingLine: View {
    var text: String
    var body: some View {
        if !text.isEmpty {
            HStack(spacing: 6) {
                Image(systemName: "music.note").font(.system(size: 11, weight: .medium))
                Text(text).font(T.sans(13)).lineLimit(1)
            }.foregroundStyle(.white.opacity(0.9)).transition(.opacity)
        }
    }
}

// MARK: - Play

struct PlayView: View {
    @ObservedObject var c: Controller
    @State private var linkText = ""
    @State private var showLink = false
    var body: some View {
        let speakers = c.devices.filter { !$0.isLocal }.count
        Cols(left: {
        ArtCard(seed: 0, height: 230, status: speakers > 0) {
            VStack(alignment: .leading) {
                HStack { Tag(text: "Sync health"); Spacer(); BitTag(bits: c.active ? ((c.q24 && c.active24) ? 24 : 16) : 0); Text("Delay \(Int(c.bufferMs)) ms").font(T.sans(14)).foregroundStyle(.white.opacity(0.85)) }
                Spacer()
                HStack(alignment: .bottom) {
                    VStack(alignment: .leading, spacing: 8) {
                        Text(T.healthWord(c.health)).font(T.serif(38)).foregroundStyle(.white)
                        Text("\(speakers) speaker\(speakers == 1 ? "" : "s") plus this Mac").font(T.sans(14)).foregroundStyle(.white.opacity(0.85))
                        NowPlayingLine(text: c.nowTitle)
                    }
                    Spacer()
                    HStack(alignment: .lastTextBaseline, spacing: 6) {
                        Text(c.health.map(String.init) ?? "--").font(T.serif(44)).foregroundStyle(.white)
                        Text("/ 100").font(T.sans(13)).foregroundStyle(.white.opacity(0.75))
                    }
                }
                LevelBar(c: c).padding(.top, 14)
            }
        }
        live
        }, right: {
        songs
        })
    }

    private var liveHeadline: String {
        c.liveKind == .system ? "Send everything this Mac plays to every speaker at once."
        : c.liveKind == .app ? "Send one app, and keep the rest of this Mac to yourself."
        : "Send what comes into this Mac's audio input."
    }

    private var live: some View {
        VStack(alignment: .leading, spacing: 16) {
            VStack(spacing: 12) {
                Sparkle()
                Text("Your sound, everywhere").font(T.sans(13)).foregroundStyle(T.dim)
                Text(liveHeadline).font(T.sans(18)).tracking(-0.3).multilineTextAlignment(.center).foregroundStyle(.white).fixedSize(horizontal: false, vertical: true)
            }.frame(maxWidth: .infinity)
            HStack(spacing: 8) {
                Spacer()
                ForEach(LiveKind.allCases) { k in Chip(title: k.rawValue, selected: c.liveKind == k) { c.liveKind = k; if k == .app { c.refreshApps() } }.disabled(c.isMirroring) }
                Spacer()
            }
            if c.liveKind == .app {
                HStack(spacing: 10) {
                    Spacer()
                    Picker("", selection: $c.appPid) { ForEach(c.apps) { Text($0.name).tag($0.id) } }.labelsHidden().frame(maxWidth: 240).disabled(c.isMirroring)
                    Button("Refresh") { c.refreshApps() }.buttonStyle(PillStyle(kind: .ghost, small: true)).disabled(c.isMirroring)
                    Spacer()
                }
            }
            Button(c.isMirroring ? "Stop sharing" : "Start sharing") { withAnimation(.snap) { c.toggleLive() } }.buttonStyle(PillStyle(kind: .blue, wide: true)).sharingGlow(c.isMirroring)
            if c.isMirroring {
                Text(c.mirrorHearing ? "Sharing now. Every speaker plays it together with this Mac." : "Nothing is playing yet. If it stays silent, allow Sora in Privacy & Security.")
                    .font(T.sans(13)).foregroundStyle(T.dim).multilineTextAlignment(.center).frame(maxWidth: .infinity)
            }
        }.card()
    }

    private var emptyQueue: some View {
        Color.clear.frame(maxWidth: .infinity).frame(height: 110)
            .overlay(Art(seed: 2, size: CGSize(width: 760, height: 110)))
            .overlay(LinearGradient(colors: [.clear, .black.opacity(0.5)], startPoint: .center, endPoint: .bottom))
            .overlay(alignment: .bottomLeading) {
                VStack(alignment: .leading, spacing: 4) {
                    Text("Nothing queued").font(T.serif(19)).foregroundStyle(.white)
                    Text("Drop songs here, or press Add songs.").font(T.sans(12)).foregroundStyle(.white.opacity(0.8))
                }.padding(16)
            }
            .clipShape(RoundedRectangle(cornerRadius: 20, style: .continuous))
    }

    private func songCard(_ i: Int, _ url: URL) -> some View {
        ZStack(alignment: .topLeading) {
            Art(seed: i + 3, size: CGSize(width: 124, height: 164))
            LinearGradient(colors: [.clear, .black.opacity(0.55)], startPoint: .center, endPoint: .bottom)
            VStack(alignment: .leading) {
                HStack {
                    Tag(text: c.current == i ? "Playing" : "Song")
                    Spacer()
                    Button { c.remove(at: IndexSet(integer: i)) } label: { Image(systemName: "xmark").font(.system(size: 10, weight: .bold)).foregroundStyle(.white.opacity(0.85)) }.buttonStyle(.plain)
                }
                Spacer()
                Text(url.deletingPathExtension().lastPathComponent).font(T.sans(14, .medium)).foregroundStyle(.white).lineLimit(3)
            }.padding(12)
        }
        .frame(width: 124, height: 164).clipShape(RoundedRectangle(cornerRadius: 20, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 20, style: .continuous).stroke(Color.white.opacity(c.current == i ? 0.9 : 0), lineWidth: 2))
        .onTapGesture(count: 2) { c.play(from: i) }
    }

    private var songs: some View {
        VStack(alignment: .leading, spacing: 16) {
            HStack { Title(text: "Songs"); Spacer(); if !c.queue.isEmpty { Text("\(c.queue.count)").font(T.sans(14)).foregroundStyle(T.dim) } }
            if c.queue.isEmpty {
                emptyQueue
            } else {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 12) {
                        ForEach(Array(c.queue.enumerated()), id: \.offset) { i, url in songCard(i, url) }
                    }
                }
            }
            if showLink {
                HStack(spacing: 10) {
                    Field(placeholder: "https://... link to an audio file", text: $linkText)
                    Button("Add") { c.addLink(linkText); linkText = ""; showLink = false }.buttonStyle(PillStyle(small: true)).disabled(linkText.isEmpty)
                }
            }
            HStack(spacing: 10) {
                Button("Add songs") { c.addSongs() }.buttonStyle(PillStyle(kind: .ghost, small: true))
                Button("Add link") { showLink.toggle() }.buttonStyle(PillStyle(kind: .ghost, small: true))
                Button("Clear") { c.stopSongs(); c.queue = [] }.buttonStyle(PillStyle(kind: .ghost, small: true)).disabled(c.queue.isEmpty)
            }
            HStack(spacing: 10) {
                Button(c.isPlaying ? "Stop" : "Play songs") { c.togglePlay() }.buttonStyle(PillStyle(wide: true)).disabled(c.queue.isEmpty).keyboardShortcut(.space, modifiers: [])
                Button("Skip") { c.next() }.buttonStyle(PillStyle(kind: .ghost)).disabled(!c.isPlaying)
            }
        }
        .card().dropDestination(for: URL.self) { urls, _ in c.add(urls); return true }
    }
}

// MARK: - Speakers

struct SpeakersView: View {
    @ObservedObject var c: Controller
    var body: some View {
        Cols(left: {
        share
        VStack(alignment: .leading, spacing: 16) {
            HStack {
                Title(text: "All speakers")
                Spacer()
                Button(c.muteAll ? "Muted" : "Mute all") { c.muteAll.toggle() }.buttonStyle(PillStyle(filled: c.muteAll, small: true))
            }
            HStack(spacing: 18) {
                MinimalSlider(value: Binding(get: { Double(c.master) }, set: { c.master = Int($0) }))
                Text("\(c.master)").font(T.sans(15, .medium)).foregroundStyle(.white).frame(width: 34, alignment: .trailing)
            }
            Caption(text: "Control + Option + Up or Down changes volume anywhere on this Mac. Control + Option + M mutes.")
        }.card()
        zones
        }, right: {
        ForEach(c.devices) { d in DeviceCard(c: c, d: d) }
        if c.devices.count == 1 {
            Text("No other speakers yet. Open Sora on another device and join with the code above.")
                .font(T.sans(13)).lineSpacing(5).foregroundStyle(.white).padding(.horizontal, 8)
        }
        })
    }

    private var share: some View {
        ArtCard(seed: 1, height: 170) {
            HStack(alignment: .top) {
                VStack(alignment: .leading, spacing: 14) {
                    Tag(text: "Join code")
                    Spacer()
                    if c.requirePin { Text(c.pin).font(.system(size: 52, weight: .ultraLight, design: .serif)).foregroundStyle(.white) }
                    else { Text("Open").font(T.serif(40)).foregroundStyle(.white) }
                    Text(c.requirePin ? "Type it on the other device, or scan the picture." : "Anyone on this network can join.").font(T.sans(13)).foregroundStyle(.white.opacity(0.85))
                    HStack(spacing: 10) {
                        Button(c.requirePin ? "Code off" : "Code on") { c.requirePin.toggle() }.buttonStyle(PillStyle(kind: .ghost, small: true))
                        if c.requirePin { Button("New code") { c.newPin() }.buttonStyle(PillStyle(kind: .ghost, small: true)) }
                    }
                }
                Spacer(minLength: 12)
                Image(nsImage: qrImage(c.shareLink)).interpolation(.none).resizable().frame(width: 92, height: 92)
                    .padding(10).background(RoundedRectangle(cornerRadius: 20).fill(Color.white))
            }
        }
    }

    private var zones: some View {
        VStack(alignment: .leading, spacing: 16) {
            Title(text: "Zones")
            Caption(text: "Group speakers into rooms. Each zone plays songs, live audio, or whichever is running.")
            VStack(spacing: 0) {
                ForEach(0..<3, id: \.self) { i in
                    VStack(spacing: 0) {
                        HStack(spacing: 10) {
                            TextField("", text: Binding(get: { c.zones[i].name }, set: { v in c.editZone(i) { $0.name = String(v.prefix(14)) } }), prompt: Text("Zone"))
                                .textFieldStyle(.plain).font(T.sans(16)).foregroundStyle(.white).frame(maxWidth: 150)
                            Spacer()
                            ForEach(ZoneSource.allCases, id: \.self) { s in
                                Chip(title: s == .auto ? "Auto" : s == .songs ? "Songs" : "Live", selected: c.zones[i].source == s) { c.editZone(i) { $0.source = s } }
                            }
                        }.padding(.vertical, 10)
                        if i < 2 { Hairline() }
                    }
                }
            }
        }.card()
    }
}

struct DeviceCard: View {
    @ObservedObject var c: Controller
    let d: DeviceRow
    @State private var tune = false
    private var channelNames: [String] { ["Stereo", "Left", "Right", "Mono"] }
    var body: some View {
        VStack(alignment: .leading, spacing: 20) {
            HStack(spacing: 16) {
                ZStack {
                    LinearGradient(colors: [Color(hex: 0x6F9CC0), Color(hex: 0x1B3552)], startPoint: .top, endPoint: .bottom)
                    Flower(size: 32, animate: false)
                }.frame(width: 56, height: 56).clipShape(RoundedRectangle(cornerRadius: 18, style: .continuous))
                VStack(alignment: .leading, spacing: 8) {
                    Text(d.name).font(T.serif(20)).foregroundStyle(.white).lineLimit(1)
                    HStack(spacing: 6) {
                        if let s = d.status, !s.link.isEmpty { LinkPill(text: s.link, strong: s.link != "Wi-Fi") }
                        LinkPill(text: c.zones[min(2, max(0, d.s.zone))].name)
                        if let s = d.status { LinkPill(text: "Health \(s.health)") }
                    }
                }
                Spacer(minLength: 0)
            }
            HStack(spacing: 8) {
                ForEach(0..<3, id: \.self) { i in Chip(title: String(c.zones[i].name.prefix(9)), selected: d.s.zone == i) { c.edit(d.id) { $0.zone = i } } }
            }
            HStack(spacing: 18) {
                MinimalSlider(value: Binding(get: { Double(d.s.volume) }, set: { v in c.edit(d.id) { $0.volume = Int(v) } }))
                Text("\(d.s.volume)").font(T.sans(15, .medium)).foregroundStyle(.white).frame(width: 34, alignment: .trailing)
            }
            HStack(spacing: 10) {
                Button(d.s.mute ? "Muted" : "Mute") { c.edit(d.id) { $0.mute.toggle() } }.buttonStyle(PillStyle(filled: d.s.mute, small: true))
                Button(tune ? "Less" : "Tune") { tune.toggle() }.buttonStyle(PillStyle(kind: .ghost, small: true))
            }
            if tune { tuning }
        }.blueCard()
    }

    private var tuning: some View {
        VStack(alignment: .leading, spacing: 20) {
            Rectangle().fill(Color.white.opacity(0.25)).frame(height: 1)
            tuneRow("Channel") {
                ForEach(0..<4, id: \.self) { i in Chip(title: channelNames[i], selected: d.s.channel == i) { c.edit(d.id) { $0.channel = i } } }
            }
            tuneRow("Offset") {
                Button("Earlier") { c.nudge(d.id, -2) }.buttonStyle(PillStyle(kind: .ghost, small: true))
                Text(String(format: "%+.0f ms", d.s.trimMs)).font(T.sans(14, .medium)).foregroundStyle(.white).frame(width: 62)
                Button("Later") { c.nudge(d.id, 2) }.buttonStyle(PillStyle(kind: .ghost, small: true))
            }
            tuneRow("Bluetooth") {
                Button("-10") { c.edit(d.id) { $0.extraMs = max(0, $0.extraMs - 10) } }.buttonStyle(PillStyle(kind: .ghost, small: true))
                Text("\(d.s.extraMs) ms").font(T.sans(14, .medium)).foregroundStyle(.white).frame(width: 62)
                Button("+10") { c.edit(d.id) { $0.extraMs = min(2000, $0.extraMs + 10) } }.buttonStyle(PillStyle(kind: .ghost, small: true))
            }
            if let s = d.status {
                Text(String(format: "Network %.1f ms, speaker %.0f ms, lost %d, late %d", s.rttMaxMs, s.latencyMs, s.lost, s.late)).font(T.sans(13)).foregroundStyle(.white.opacity(0.8))
            }
        }
    }
    private func tuneRow<Content: View>(_ title: String, @ViewBuilder _ content: () -> Content) -> some View {
        HStack(spacing: 10) {
            Text(title).font(T.sans(13)).foregroundStyle(.white.opacity(0.8)).frame(width: 84, alignment: .leading)
            content()
            Spacer(minLength: 0)
        }
    }
}

// MARK: - Listen

struct ListenView: View {
    @ObservedObject var c: Controller
    private let channels = ["stereo", "left", "right", "mono"]
    var body: some View {
        if let name = c.joinedName {
            joined(name, c.stats)
        } else {
            lobby
        }
    }

    @ViewBuilder private func joined(_ name: String, _ s: ListenerStats) -> some View {
        Cols(left: {
        ArtCard(seed: 2, height: 170, status: s.connected) {
            VStack(alignment: .leading) {
                HStack {
                    Tag(text: "Listening"); Spacer()
                    BitTag(bits: s.connected ? s.bits : 0)
                    Text(s.reachable ? (s.link.isEmpty ? "Connecting" : "via \(s.link)") : "No reply yet").font(T.sans(14)).foregroundStyle(.white.opacity(0.85))
                }
                Spacer()
                HStack(alignment: .bottom) {
                    VStack(alignment: .leading, spacing: 8) {
                        Text(s.connected ? T.healthWord(s.health) : (s.denied ? "Wrong code" : "Waiting")).font(T.serif(36)).foregroundStyle(.white)
                        Text(name).font(T.sans(14)).foregroundStyle(.white.opacity(0.85))
                        NowPlayingLine(text: s.nowPlaying)
                    }
                    Spacer()
                    Text(s.connected ? "\(s.health)" : "--").font(T.serif(44)).foregroundStyle(.white)
                }
                LevelBar(c: c).padding(.top, 12)
            }
        }
        }, right: {
        VStack(alignment: .leading, spacing: 16) {
            if s.reachable {
                Caption(text: String(format: "Network %.2f ms, speaker %.0f ms, lost %d, late %d", s.rttMs, s.latencyMs, s.lost, s.late))
                Caption(text: "Set by the host: volume \(s.mute ? "muted" : "\(s.volume)"), channel \(channels[min(3, s.channel)])\(s.extraMs > 0 ? ", Bluetooth delay \(s.extraMs) ms" : "").")
                if s.switches > 0 { Caption(text: "Moved between Wi-Fi and cable \(s.switches) time\(s.switches == 1 ? "" : "s") on its own.") }
            } else {
                TimelineView(.periodic(from: .now, by: 1)) { t in
                    if t.date.timeIntervalSince(c.joinStarted) > 4 {
                        Caption(text: "No reply from \(c.tried.joined(separator: ", ")). Allow Sora under Privacy & Security, Local Network, on both Macs. Make sure the host is open, then leave and join again.")
                    }
                }
            }
            if s.denied { Caption(text: "The host wants a code. Leave, type the code shown on the host, and join again.") }
            Hairline()
            HStack(spacing: 10) {
                Text("Offset").font(T.sans(13)).foregroundStyle(T.dim).frame(width: 60, alignment: .leading)
                Button("Earlier") { c.trimMs -= 2 }.buttonStyle(PillStyle(kind: .ghost, small: true))
                Text(String(format: "%+.0f ms", c.trimMs)).font(T.sans(14, .medium)).foregroundStyle(.white).frame(width: 62)
                Button("Later") { c.trimMs += 2 }.buttonStyle(PillStyle(kind: .ghost, small: true))
            }
            Button("Leave") { c.leave() }.buttonStyle(PillStyle(wide: true))
        }.card()
        })
    }

    @ViewBuilder private var lobby: some View {
        Cols(left: {
        ArtCard(seed: 5, height: 170) {
            VStack(alignment: .leading) {
                Tag(text: "Hosts nearby")
                Spacer()
                Text(c.found.isEmpty ? "Looking" : "\(c.found.count) found").font(T.serif(36)).foregroundStyle(.white)
                Text("The other device needs Sora open.").font(T.sans(13)).foregroundStyle(.white.opacity(0.85))
            }
        }
        if !c.found.isEmpty {
            VStack(spacing: 0) {
                ForEach(c.found) { f in
                    VStack(spacing: 0) {
                        HStack { Text(f.name).font(T.serif(19)).foregroundStyle(.white); Spacer(); Button("Join") { c.join(f) }.buttonStyle(PillStyle(small: true)) }.padding(.vertical, 14)
                        Hairline()
                    }
                }
            }.card()
        }
        }, right: {
        VStack(alignment: .leading, spacing: 16) {
            Title(text: "Join by code")
            Field(placeholder: "4 digits, if the host asks", text: $c.joinPin, mono: true)
            HStack(spacing: 10) {
                Field(placeholder: "192.168.0.10 or usc://...", text: $c.manualHost)
                Button("Join") { c.joinManual() }.buttonStyle(PillStyle(kind: .blue)).disabled(c.manualHost.isEmpty)
            }
            Caption(text: "If Wi-Fi and a cable both connect the devices, the faster one is used, and it switches by itself if one drops.")
        }.card()
        })
    }
}

// MARK: - Settings

struct SettingsView: View {
    @ObservedObject var c: Controller
    @State private var draft = ""
    var body: some View {
        Cols(left: {
        ArtCard(seed: 3, height: 150) {
            VStack(alignment: .leading) {
                HStack { Tag(text: "Delay"); Spacer() }
                Spacer()
                HStack(alignment: .lastTextBaseline, spacing: 8) {
                    Text("\(Int(c.bufferMs))").font(T.serif(46)).foregroundStyle(.white)
                    Text("ms").font(T.sans(15)).foregroundStyle(.white.opacity(0.8))
                }
            }
        }
        VStack(alignment: .leading, spacing: 16) {
            Title(text: "How tight")
            HStack(spacing: 8) { ForEach(NetChoice.allCases) { n in Chip(title: n.title, selected: c.net == n) { c.net = n } } }
            Caption(text: "Lowest is the least delay. Safe and Extra safe leave room for a busy network.")
        }.card()
        VStack(alignment: .leading, spacing: 0) {
            toggleRow("Start at login", Binding(get: { c.launchAtLogin }, set: { c.setLaunchAtLogin($0) }))
            Hairline()
            toggleRow("Rejoin last host", $c.autoJoin)
        }.card()
        VStack(alignment: .leading, spacing: 4) {
            Title(text: "Audio quality").padding(.bottom, 6)
            toggleRow("Smooth over lost packets", $c.qConceal, "If a packet is lost, fade through the gap instead of cutting to silence. Plays on this Mac.")
            Hairline()
            toggleRow("Repair lost packets", $c.qRepair, "Sends a small repair packet after every four, so one lost packet can be rebuilt. About 25% more network traffic.")
            Hairline()
            toggleRow("24-bit audio", $c.q24, c.q24 && !c.active24 ? "On, but a connected speaker cannot play 24-bit yet, so everyone is getting 16-bit. It switches back by itself when that speaker leaves." : "Cleaner quiet sound. About 50% more network traffic. A speaker that cannot play it makes everyone fall back to 16-bit.")
            Hairline()
            toggleRow("Automatic delay", $c.qAdaptive, "Adds a little delay when speakers report late or lost audio, and removes it again after a calm half minute.")
            Hairline()
            toggleRow("Say song names aloud", $c.speakTitles, "When listening, speak the title each time the host changes song.")
        }.card()
        }, right: {
        VStack(alignment: .leading, spacing: 16) {
            Title(text: "Your name")
            HStack(spacing: 10) {
                Field(placeholder: Profile.deviceName, text: $draft, onSubmit: { c.setName(draft) })
                Button("Save") { c.setName(draft) }.buttonStyle(PillStyle(kind: .blue)).disabled(draft.trimmingCharacters(in: .whitespaces) == c.profileName)
            }
            Caption(text: "Shown to everyone you connect with.")
        }.card().onAppear { draft = c.profileName }
        HStack(spacing: 16) {
            VStack(alignment: .leading, spacing: 8) {
                Title(text: "Test clicks")
                Caption(text: "Every speaker clicks together. Nudge any that sounds early or late.")
            }
            Spacer(minLength: 12)
            Button(c.testing ? "Stop" : "Start") { c.toggleTest() }.buttonStyle(PillStyle(kind: .blue)).disabled(c.listeners == 0 || c.active)
        }.card()
        VStack(alignment: .leading, spacing: 18) {
            Title(text: "Network")
            ForEach(c.links, id: \.self) { l in
                HStack(spacing: 12) { LinkPill(text: l.label, strong: !l.isWiFi); Text(l.ip).font(T.sans(13)).foregroundStyle(T.dim).textSelection(.enabled) }
            }
            if !c.cableUp { Caption(text: "No cable found. Use a Thunderbolt or USB4 cable, or Ethernet adapters.") }
        }.card()
        })
    }
    private func toggleRow(_ title: String, _ on: Binding<Bool>, _ note: String? = nil) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack { Text(title).font(T.sans(14)).foregroundStyle(.white); Spacer(); MinimalToggle(on: on) }
            if let note { Text(note).font(T.sans(12)).foregroundStyle(T.dim).fixedSize(horizontal: false, vertical: true) }
        }.padding(.vertical, 12)
    }
}

// MARK: - Menu bar mini player

struct MiniPlayer: View {
    @ObservedObject var c: Controller
    @Environment(\.openWindow) private var openWindow
    var body: some View {
        VStack(alignment: .leading, spacing: 18) {
            HStack(spacing: 8) {
                LogoLockup(size: 34, fontSize: 22)
                Spacer()
                if let h = c.health { Tag(text: "\(T.healthWord(h)) \(h)") }
            }
            Text(c.mode == .join ? (c.joinedName.map { "Listening to \($0)" } ?? "Not connected")
                 : "\(max(0, c.devices.count - 1)) speaker\(c.devices.count == 2 ? "" : "s") connected").font(T.sans(13)).foregroundStyle(T.dim)
            HStack(spacing: 14) {
                MinimalSlider(value: Binding(get: { Double(c.master) }, set: { c.master = Int($0) }))
                Button(c.muteAll ? "Muted" : "Mute") { c.muteAll.toggle() }.buttonStyle(PillStyle(filled: c.muteAll, small: true))
            }
            HStack(spacing: 8) {
                if c.mode == .host {
                    Button(c.isMirroring ? "Stop sharing" : "Share this Mac") { if c.liveKind == .lineIn { c.liveKind = .system }; c.toggleLive() }.buttonStyle(PillStyle(kind: .blue, small: true))
                }
                Button("Open") { NSApp.activate(ignoringOtherApps: true); openWindow(id: "main") }.buttonStyle(PillStyle(kind: .ghost, small: true))
                Button("Quit") { NSApp.terminate(nil) }.buttonStyle(PillStyle(kind: .ghost, small: true))
            }
        }.padding(22).frame(width: 340).background(T.card).preferredColorScheme(.dark)
    }
}
