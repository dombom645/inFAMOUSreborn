//! The program's icon, drawn in code: a blue zig-zag bolt on a dark rounded square. No dependencies, because
//! `build.rs` includes this file to give the .exe the same icon.

/// `n` x `n` pixels, RGBA, top row first.
pub fn bolt_rgba(n: usize) -> Vec<u8> {
    let s = n as f32;
    let pts: Vec<(f32, f32)> = [(0.64, 0.10), (0.30, 0.52), (0.62, 0.48), (0.36, 0.92)]
        .iter()
        .map(|&(x, y)| (x * s, y * s))
        .collect();
    let dist = |px: f32, py: f32| -> f32 {
        pts.windows(2)
            .map(|w| {
                let ((ax, ay), (bx, by)) = (w[0], w[1]);
                let (dx, dy) = (bx - ax, by - ay);
                let t = (((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)).clamp(0.0, 1.0);
                ((px - ax - t * dx).powi(2) + (py - ay - t * dy).powi(2)).sqrt()
            })
            .fold(f32::MAX, f32::min)
    };
    let (half, r) = (s * 5.0 / 64.0, s * 12.0 / 64.0);
    let (bg, fg) = ([16.0, 19.0, 25.0], [108.0, 192.0, 255.0]);
    let mut out = Vec::with_capacity(n * n * 4);
    for y in 0..n {
        for x in 0..n {
            let (fx, fy) = (x as f32 + 0.5, y as f32 + 0.5);
            let (cx, cy) = (fx.clamp(r, s - r), fy.clamp(r, s - r));
            let edge = r - ((fx - cx).powi(2) + (fy - cy).powi(2)).sqrt();
            let bolt = (half + 0.5 - dist(fx, fy)).clamp(0.0, 1.0);
            for k in 0..3 {
                out.push((bg[k] + (fg[k] - bg[k]) * bolt) as u8);
            }
            out.push(((edge + 0.5).clamp(0.0, 1.0) * 255.0) as u8);
        }
    }
    out
}
