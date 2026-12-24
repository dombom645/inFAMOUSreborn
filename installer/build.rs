//! Gives `inFamous.exe` its icon: writes a Windows resource file (icon images drawn by src/icon.rs) and links it.
#[path = "src/icon.rs"]
mod icon;

fn resource(out: &mut Vec<u8>, kind: u16, id: u16, lang: u16, data: &[u8]) {
    out.extend((data.len() as u32).to_le_bytes());
    out.extend(32u32.to_le_bytes());
    for v in [0xFFFF, kind, 0xFFFF, id] {
        out.extend(v.to_le_bytes());
    }
    out.extend(0u32.to_le_bytes());
    out.extend(0x1030u16.to_le_bytes());
    out.extend(lang.to_le_bytes());
    out.extend([0u8; 8]);
    out.extend(data);
    out.resize(out.len().next_multiple_of(4), 0);
}

/// One icon image: BITMAPINFOHEADER, 32-bit pixels bottom row first, empty mask.
fn image(n: usize) -> Vec<u8> {
    let mut d = Vec::new();
    for v in [
        40u32,
        n as u32,
        2 * n as u32,
        1 | 32 << 16,
        0,
        0,
        0,
        0,
        0,
        0,
    ] {
        d.extend(v.to_le_bytes());
    }
    for row in icon::bolt_rgba(n).chunks(n * 4).rev() {
        for p in row.chunks(4) {
            d.extend([p[2], p[1], p[0], p[3]]);
        }
    }
    d.resize(d.len() + n.div_ceil(32) * 4 * n, 0);
    d
}

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-changed=src/icon.rs");
    if std::env::var("CARGO_CFG_TARGET_ENV").as_deref() != Ok("msvc") {
        return;
    }
    let mut res = Vec::new();
    res.extend([0, 0, 0, 0, 32, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0]);
    res.resize(32, 0);
    let sizes = [16usize, 24, 32, 48, 64, 128, 256];
    let mut group = Vec::new();
    for v in [0u16, 1, sizes.len() as u16] {
        group.extend(v.to_le_bytes());
    }
    for (i, n) in sizes.into_iter().enumerate() {
        let d = image(n);
        group.extend([n as u8, n as u8, 0, 0, 1, 0, 32, 0]); // 256 is written as 0
        group.extend((d.len() as u32).to_le_bytes());
        group.extend((i as u16 + 1).to_le_bytes());
        resource(&mut res, 3, i as u16 + 1, 0x409, &d);
    }
    resource(&mut res, 14, 1, 0x409, &group);
    let p = std::path::Path::new(&std::env::var("OUT_DIR").unwrap()).join("icon.res");
    std::fs::write(&p, res).unwrap();
    println!("cargo:rustc-link-arg-bin=infamous-launch={}", p.display());
}
