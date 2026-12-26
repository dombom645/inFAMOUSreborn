//! The picture mods in the `mods` folder, for the launcher's Mods page. No GUI code here.
//!
//! The game looks for them itself when it starts (`ps3recomp/libs/video/rsx_picmods.h`) and keeps each one's switch in
//! settings.ini as MOD_<name>=1/0. The search and the names here follow that file step by step: another key would switch
//! nothing. Like the game, this goes by the names in Windows' own code page.

use std::ffi::OsStr;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

/// PM_UNITS: more mods than this are left out by the game.
const MAX_MODS: usize = 64;
/// MAX_PATH: the game cannot open longer paths.
const MAX_PATH: usize = 260;

#[derive(Clone, Debug, PartialEq)]
pub struct Mod {
    pub name: String,
    /// Its key in settings.ini.
    pub key: String,
    pub pictures: usize,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Found {
    pub mods: Vec<Mod>,
    /// Archives in the mods folder that are not unpacked yet.
    pub packed: Vec<PathBuf>,
    /// Folders in the mods folder without a mod the game can use, and why.
    pub unusable: Vec<(String, &'static str)>,
}

const NO_PICTURES: &str = "Not a picture mod: it has no texture_patches folder with pictures.";
const BAD_PATH: &str =
    "The game cannot open its files: use a shorter folder name with plain letters.";

/// A name as the game gets it; `None` if Windows' code page does not have all of its characters.
#[cfg(windows)]
fn ansi(s: &OsStr) -> Option<Vec<u8>> {
    use std::os::windows::ffi::OsStrExt;
    #[link(name = "kernel32")]
    extern "system" {
        fn WideCharToMultiByte(
            cp: u32,
            flags: u32,
            s: *const u16,
            n: i32,
            out: *mut u8,
            cap: i32,
            default: *const u8,
            used_default: *mut i32,
        ) -> i32;
    }
    let w: Vec<u16> = s.encode_wide().collect();
    if w.is_empty() {
        return Some(Vec::new());
    }
    let mut o = vec![0u8; w.len() * 4];
    let mut bad = 0i32;
    // SAFETY: the pointers and lengths are those of the two buffers. CP_ACP, WC_NO_BEST_FIT_CHARS.
    let n = unsafe {
        WideCharToMultiByte(
            0,
            0x400,
            w.as_ptr(),
            w.len() as i32,
            o.as_mut_ptr(),
            o.len() as i32,
            core::ptr::null(),
            &mut bad,
        )
    };
    o.truncate(n.max(0) as usize);
    (n > 0 && bad == 0).then_some(o)
}

#[cfg(not(windows))]
fn ansi(s: &OsStr) -> Option<Vec<u8>> {
    s.to_str().map(|s| s.as_bytes().to_vec())
}

/// pm_text: the part of a name the game's font has, at most `cap` - 1 characters.
fn text(s: &[u8], cap: usize) -> String {
    let mut o = String::new();
    for (i, &c) in s.iter().enumerate() {
        if o.len() + 1 >= cap {
            break;
        }
        match c {
            b'\\' if i + 1 < s.len() => {}
            b'_' => o.push(' '),
            32..=126 => o.push(c as char),
            0xC0..=0xFF => o.push('?'),
            _ => {}
        }
    }
    o.truncate(o.trim_end_matches(' ').len());
    o
}

fn cut(mut s: String, n: usize) -> String {
    s.truncate(n); // only ASCII in here
    s
}

fn key(name: &str) -> String {
    format!("MOD_{}", cut(name.to_string(), 60))
        .chars()
        .map(|c| if c.is_ascii_alphanumeric() { c } else { '_' })
        .collect()
}

/// pm_modname: "name" of mod.json.
fn json_name(dir: &Path) -> Option<String> {
    let mut b = std::fs::read(dir.join("mod.json")).ok()?;
    if b.len() > 1 << 20 {
        return None;
    }
    if let Some(n) = b.iter().position(|&c| c == 0) {
        b.truncate(n);
    }
    let at = b.windows(6).position(|w| w == b"\"name\"")? + 6;
    let b = &b[at..];
    let b = &b[b.iter().position(|&c| c == b':')?..];
    let b = &b[b.iter().position(|&c| c == b'"')? + 1..];
    let end = (0..b.len())
        .find(|&i| b[i] == b'"' && (i == 0 || b[i - 1] != b'\\'))
        .unwrap_or(b.len());
    Some(text(&b[..end], 96)).filter(|s| !s.is_empty())
}

/// `<place>_<w>x<h>_DXT<n>_m<levels>.dds`
fn is_picture(file: &str) -> bool {
    fn num(s: &str) -> Option<u32> {
        s.bytes().all(|c| c.is_ascii_digit()).then_some(())?;
        s.parse().ok()
    }
    let parse = || -> Option<bool> {
        let (n, ext) = file.split_at_checked(file.len().checked_sub(4)?)?;
        let mut it = n.split('_');
        let (place, size, dxt, m) = (it.next()?, it.next()?, it.next()?, it.next()?);
        let (w, h) = size.split_once('x')?;
        let (w, h) = (num(w)?, num(h)?);
        num(m.strip_prefix('m')?)?;
        let side = |v: u32| v > 0 && v <= 4096 && v % 4 == 0;
        Some(
            it.next().is_none()
                && ext.eq_ignore_ascii_case(".dds")
                && (1..=8).contains(&place.len())
                && place.bytes().all(|c| c.is_ascii_hexdigit())
                && matches!(dxt, "DXT1" | "DXT3" | "DXT5")
                && side(w)
                && side(h),
        )
    };
    parse().unwrap_or(false)
}

#[derive(Default)]
struct Search {
    mods: Vec<Mod>,
    bad_path: bool,
}

impl Search {
    /// The entries of a folder in the game's order: path, name, is a folder.
    fn list(&mut self, dir: &Path) -> Vec<(PathBuf, String, bool)> {
        let mut v = Vec::new();
        for e in std::fs::read_dir(dir).into_iter().flatten().flatten() {
            let (p, n) = (e.path(), e.file_name());
            if n.to_string_lossy().starts_with('.') {
                continue;
            }
            // Through links, as the game does.
            let d = std::fs::metadata(&p).is_ok_and(|m| m.is_dir());
            match ansi(p.as_os_str()) {
                Some(a) if a.len() + if d { 2 } else { 0 } < MAX_PATH => {
                    v.push((p, n.to_string_lossy().into_owned(), d))
                }
                _ => self.bad_path |= d || is_picture(&n.to_string_lossy()),
            }
        }
        v
    }

    /// pm_files
    fn pictures(&mut self, dir: &Path, in_pack: bool, deep: u32) -> usize {
        let mut n = 0;
        for (p, name, d) in self.list(dir) {
            if d && deep > 0 {
                n += self.pictures(&p, true, deep - 1);
            } else if !d && in_pack && is_picture(&name) {
                n += 1;
            }
        }
        n
    }

    /// pm_unit_add
    fn add(&mut self, dir: &Path, named: Option<&(String, PathBuf)>) {
        if self.mods.len() >= MAX_MODS {
            return;
        }
        let folder = |p: &Path| {
            text(
                &ansi(p.file_name().unwrap_or_default()).unwrap_or_default(),
                64,
            )
        };
        let mut name = match named {
            None => folder(dir),
            Some((m, d)) if d == dir => m.clone(),
            Some((m, _)) => cut(format!("{m}: {}", folder(dir)), 95),
        };
        let taken = |s: &Self, k: &str| s.mods.iter().any(|m| m.key == k);
        if taken(self, &key(&name)) {
            // Two mods of one name: the folder's name tells them apart.
            let f = folder(named.map_or(dir, |(_, d)| d));
            name = format!("{} ({})", cut(name, 40), cut(f, 40));
            if taken(self, &key(&name)) {
                return;
            }
        }
        let pictures = self.pictures(&dir.join("texture_patches"), false, 3);
        if pictures > 0 {
            self.mods.push(Mod {
                key: key(&name),
                name,
                pictures,
            });
        }
    }

    /// pm_find
    fn find(&mut self, dir: &Path, named: Option<&(String, PathBuf)>, deep: u32) {
        let own = json_name(dir).map(|n| (n, dir.to_path_buf()));
        let named = own.as_ref().or(named);
        if dir.join("texture_patches").exists() {
            self.add(dir, named);
        }
        if deep == 0 {
            return;
        }
        for (p, name, d) in self.list(dir) {
            if d && !name.eq_ignore_ascii_case("texture_patches") {
                self.find(&p, named, deep - 1);
            }
        }
    }
}

/// Where the game with this exe looks, in its order. Mods are added to the last one, next to `infamous-recomp`.
pub fn roots(exe: &Path) -> Vec<PathBuf> {
    exe.ancestors()
        .skip(1)
        .take(3)
        .map(|d| d.join("mods"))
        .collect()
}

pub fn folder(exe: &Path) -> Option<PathBuf> {
    roots(exe).pop()
}

fn is_archive(p: &Path) -> bool {
    p.extension().is_some_and(|e| {
        ["zip", "7z", "rar"]
            .iter()
            .any(|x| e.eq_ignore_ascii_case(x))
    })
}

/// The folder an archive is unpacked to.
fn target(mods: &Path, archive: &Path) -> PathBuf {
    let stem = archive.file_stem().unwrap_or_default().to_string_lossy();
    let stem = stem
        .trim_start_matches(['.', ' '])
        .trim_end_matches(['.', ' ']);
    mods.join(if stem.is_empty() { "mod" } else { stem })
}

pub fn find(exe: &Path) -> Found {
    let mut s = Search::default();
    let mut f = Found::default();
    let main = folder(exe);
    for r in roots(exe) {
        if Some(&r) != main.as_ref() {
            s.find(&r, None, 5);
            continue;
        }
        // The same search, but one folder at a time, to tell which ones have nothing for the game.
        if r.join("texture_patches").exists() {
            s.find(&r, None, 0);
        }
        let named = json_name(&r).map(|n| (n, r.clone()));
        s.bad_path = false;
        for e in std::fs::read_dir(&r).into_iter().flatten().flatten() {
            let (p, name) = (e.path(), e.file_name().to_string_lossy().into_owned());
            if name.starts_with('.') || name.eq_ignore_ascii_case("texture_patches") {
                continue;
            }
            if !std::fs::metadata(&p).is_ok_and(|m| m.is_dir()) {
                if is_archive(&p) && !target(&r, &p).exists() {
                    f.packed.push(p);
                }
                continue;
            }
            let n = s.mods.len();
            s.bad_path = !ansi(p.as_os_str()).is_some_and(|a| a.len() + 2 < MAX_PATH);
            if !s.bad_path {
                s.find(&p, named.as_ref(), 4);
            }
            if s.mods.len() == n {
                let why = if n >= MAX_MODS {
                    "The game takes at most 64 mods."
                } else if s.bad_path {
                    BAD_PATH
                } else if Search::default().any(&p) {
                    "The same mod is already in the list."
                } else {
                    NO_PICTURES
                };
                f.unusable.push((name, why));
            }
        }
    }
    f.mods = s.mods;
    f
}

impl Search {
    fn any(mut self, dir: &Path) -> bool {
        self.find(dir, None, 4);
        !self.mods.is_empty()
    }
}

/// Unpack a downloaded mod into the mods folder. The archive stays where it is.
pub fn add(mods: &Path, archive: &Path) -> Result<(), String> {
    let name = archive.file_name().unwrap_or_default().to_string_lossy();
    let to = target(mods, archive);
    if to.exists() {
        return Err(format!(
            "{name}: the mods folder already has a folder named {}. Delete that one first to replace it.",
            to.file_name().unwrap_or_default().to_string_lossy()
        ));
    }
    // The game skips folders that begin with a dot, so a half unpacked mod is never used.
    let tmp = mods.join(".unpacking");
    let _ = std::fs::remove_dir_all(&tmp);
    std::fs::create_dir_all(&tmp)
        .map_err(|e| format!("Could not write to {}: {e}", mods.display()))?;
    let r = unpack(archive, &tmp)
        .map_err(|e| format!("{name}: {e}"))
        .and_then(|()| {
            if !Search::default().any(&tmp) {
                return Err(format!(
                    "{name} was not added. It has no texture_patches folder with pictures, and other kinds of mods do not work here."
                ));
            }
            // Without the outer folder most archives have.
            let inner: Vec<_> = std::fs::read_dir(&tmp).into_iter().flatten().flatten().collect();
            let from = match &inner[..] {
                [one] if one.path().is_dir()
                    && !one.file_name().eq_ignore_ascii_case("texture_patches") =>
                {
                    one.path()
                }
                _ => tmp.clone(),
            };
            // A virus scanner may still be reading the new files.
            let mut r = std::fs::rename(&from, &to);
            for _ in 0..10 {
                if r.is_ok() {
                    break;
                }
                std::thread::sleep(std::time::Duration::from_millis(200));
                r = std::fs::rename(&from, &to);
            }
            r.map_err(|e| format!("Could not create {}: {e}", to.display()))
        });
    let _ = std::fs::remove_dir_all(&tmp);
    r
}

fn unpack(archive: &Path, to: &Path) -> Result<(), String> {
    let mut c = if cfg!(windows) {
        // Part of Windows 10 and 11. It refuses entries that would land outside of `to`.
        let tar = std::env::var_os("SystemRoot")
            .map(|s| PathBuf::from(s).join("System32").join("tar.exe"))
            .filter(|p| p.is_file())
            .unwrap_or_else(|| "tar.exe".into());
        let mut c = Command::new(tar);
        c.arg("-xf").arg(archive).arg("-C").arg(to);
        c
    } else {
        let mut c = Command::new("unzip");
        c.arg("-q").arg(archive).arg("-d").arg(to);
        c
    };
    let done = crate::setup::hide(&mut c)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status();
    match done {
        Ok(s) if s.success() => Ok(()),
        _ => Err("Windows could not unpack this file. Unpack it with another program (7-Zip, for example) into the mods folder and press Refresh.".into()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const PIC: &str = "00284c00_64x64_DXT5_m1.dds";

    fn put(root: &Path, file: &str, data: &[u8]) {
        let p = root.join(file);
        std::fs::create_dir_all(p.parent().unwrap()).unwrap();
        std::fs::write(p, data).unwrap();
    }

    fn root(name: &str) -> (PathBuf, PathBuf) {
        let r = std::env::temp_dir().join(format!("infamous-mods-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&r);
        let exe = r.join("infamous-recomp").join("build").join("game.exe");
        put(&r, "infamous-recomp/build/game.exe", b"");
        (r, exe)
    }

    /// The expected keys are what the game's own code gives for the same folders.
    #[test]
    fn keys_are_the_games() {
        let (r, exe) = root("keys");
        let pic = |dir: &str| put(&r, &format!("{dir}/texture_patches/a.xpp/{PIC}"), b"");
        pic("infamous-recomp/mods/Plain Mod");
        pic("mods/Plain Mod");
        pic("mods/With json");
        put(
            &r,
            "mods/With json/mod.json",
            "{ \"name\" : \"Nice_Mod \\\"X\\\" \u{e9} \" }".as_bytes(),
        );
        pic("mods/Options/blue_2");
        pic("mods/Options/red");
        put(&r, "mods/Options/mod.json", b"{\"name\":\"Opt\"}");
        pic(&format!("mods/{}end", "Long ".repeat(19)));
        pic("mods/.hidden");
        put(&r, "mods/Model mod/game.xpp", b"x");
        put(
            &r,
            "mods/Bad/texture_patches/a.xpp/00284c00_63x64_DXT5_m1.dds",
            b"",
        );
        put(&r, "mods/still packed.zip", b"");
        let f = find(&exe);
        let _ = std::fs::remove_dir_all(&r);
        let mut keys: Vec<_> = f.mods.iter().map(|m| m.key.as_str()).collect();
        assert_eq!(keys[0], "MOD_Plain_Mod"); // infamous-recomp/mods comes first
        keys.sort_unstable();
        assert_eq!(
            keys,
            [
                "MOD_Long_Long_Long_Long_Long_Long_Long_Long_Long_Long_Long_Long_",
                "MOD_Nice_Mod__X___",
                "MOD_Opt__blue_2",
                "MOD_Opt__red",
                "MOD_Plain_Mod",
                "MOD_Plain_Mod__Plain_Mod_",
            ]
        );
        assert_eq!(f.packed.len(), 1);
        let mut u: Vec<_> = f.unusable.iter().map(|u| u.0.as_str()).collect();
        u.sort_unstable();
        assert_eq!(u, ["Bad", "Model mod"]);
    }

    /// Both sides count and look in the same places.
    #[test]
    fn limits_are_the_games() {
        let c = Path::new(env!("CARGO_MANIFEST_DIR")).join("../ps3recomp/libs/video/rsx_picmods.h");
        let c = String::from_utf8_lossy(&std::fs::read(c).unwrap()).into_owned();
        assert!(c.contains(&format!("#define PM_UNITS {MAX_MODS} ")));
        assert!(c.contains(r#"{ "\\mods", "\\..\\mods", "\\..\\..\\mods" }"#));
        assert!(c.contains(r#""MOD_%.60s""#));
    }

    #[test]
    fn unpacks_mods_and_refuses_the_rest() {
        let (r, exe) = root("add");
        let (src, dir) = (r.join("src"), folder(&exe).unwrap());
        std::fs::create_dir_all(&dir).unwrap();
        put(&src, &format!("Outer/texture_patches/a.xpp/{PIC}"), b"");
        put(&src, "Outer/mod.json", b"{\"name\":\"Nice\"}");
        put(&src, "Models/game.xpp", b"x");
        let zip = |name: &str, what: &str| {
            let z = r.join(name);
            let ok = if cfg!(windows) {
                let tar = PathBuf::from(std::env::var_os("SystemRoot").unwrap())
                    .join("System32\\tar.exe");
                let mut c = Command::new(tar);
                c.arg("-acf").arg(&z).arg("-C").arg(&src).arg(what).status()
            } else {
                let mut c = Command::new("zip");
                c.current_dir(&src).arg("-qr").arg(&z).arg(what).status()
            };
            assert!(ok.unwrap().success());
            z
        };
        let (good, bad) = (zip("My mod.zip", "Outer"), zip("Models.zip", "Models"));
        assert_eq!(add(&dir, &good), Ok(()));
        assert!(dir.join("My mod").join("mod.json").is_file()); // without the outer folder
        assert!(add(&dir, &good).unwrap_err().contains("already"));
        assert!(add(&dir, &bad).unwrap_err().contains("no texture_patches"));
        put(&r, "broken.zip", b"nothing");
        assert!(add(&dir, &r.join("broken.zip")).is_err());
        assert_eq!(std::fs::read_dir(&dir).unwrap().count(), 1); // nothing left behind
        assert_eq!(find(&exe).mods[0].key, "MOD_Nice");
        let _ = std::fs::remove_dir_all(&r);
    }
}
