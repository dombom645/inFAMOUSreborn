//! The game's saves for the launcher's Saves page: what is in them, backups, and copying them from another install.
//! No GUI code here.
//!
//! A save is a folder in gamedata/dev_hdd0/home/00000001/savedata (`ps3recomp/libs/system/cellSaveData.c`) with STATE
//! (the save itself) and PARAM.SFO (its description, as text). Backups are plain copies of these folders in
//! gamedata/save-backups/<date and time>. Nothing here deletes a save or a backup: whatever a restore replaces is
//! backed up first, and every copy is compared with its original before it is used.

use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

const SAVEDATA: &str = "dev_hdd0/home/00000001/savedata";

#[derive(Clone, Debug, PartialEq)]
pub struct Save {
    /// The folder's name.
    pub slot: String,
    pub title: String,
    pub auto: bool,
    pub details: Vec<String>,
    pub when: Option<SystemTime>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Backup {
    pub path: PathBuf,
    /// When it was made.
    pub when: String,
    /// Made by a restore or a copy, not by the player.
    pub automatic: bool,
    pub saves: Vec<Save>,
}

/// Where the game keeps its saves and this page its backups.
#[derive(Clone, Debug)]
pub struct Folders {
    pub saves: PathBuf,
    pub backups: PathBuf,
}

impl Folders {
    /// `cwd`: the game's working directory. `root`: SAVEDATA_ROOT, if set.
    pub fn new(cwd: &Path, root: Option<&str>) -> Self {
        let data = cwd.join("gamedata");
        Self {
            saves: match root {
                Some(r) if !r.is_empty() => cwd.join(r),
                _ => data.join(SAVEDATA),
            },
            backups: data.join("save-backups"),
        }
    }
}

fn read(dir: &Path) -> Option<Save> {
    let slot = dir.file_name()?.to_str()?.to_string();
    let state = std::fs::metadata(dir.join("STATE")).ok()?;
    let sfo = std::fs::read(dir.join("PARAM.SFO")).ok()?;
    if slot.starts_with('.') || state.len() == 0 {
        return None;
    }
    // TITLE=...\nSUB_TITLE=...\nDETAIL=several lines\nATTRIBUTE=...
    let t = String::from_utf8_lossy(&sfo).replace('\r', "");
    let part = |key: &str, end: &str| -> Option<String> {
        let a = t.find(key)? + key.len();
        let n = t[a..].find(end).unwrap_or(t.len() - a);
        Some(t[a..a + n].trim().to_string())
    };
    let title = part("\nSUB_TITLE=", "\n")?;
    let (auto, title) = match title.split_once(") ") {
        Some((a, rest)) if a.starts_with('(') => (true, rest.trim().to_string()),
        _ => (false, title),
    };
    let details = part("\nDETAIL=", "\nATTRIBUTE=").unwrap_or_default();
    Some(Save {
        title: if title.is_empty() {
            slot.clone()
        } else {
            title
        },
        slot,
        auto,
        details: details
            .lines()
            .map(|l| l.trim().to_string())
            .filter(|l| !l.is_empty())
            .collect(),
        when: state.modified().ok(),
    })
}

/// The saves in a folder, newest first.
pub fn list(dir: &Path) -> Vec<Save> {
    let mut v: Vec<Save> = std::fs::read_dir(dir)
        .into_iter()
        .flatten()
        .flatten()
        .filter_map(|e| read(&e.path()))
        .collect();
    v.sort_by(|a, b| b.when.cmp(&a.when).then(a.slot.cmp(&b.slot)));
    v
}

const AUTOMATIC: &str = " (automatic)";

/// The backups, newest first.
pub fn backups(f: &Folders) -> Vec<Backup> {
    let mut v: Vec<Backup> = std::fs::read_dir(&f.backups)
        .into_iter()
        .flatten()
        .flatten()
        .filter_map(|e| {
            let name = e.file_name().to_str()?.to_string();
            let saves = list(&e.path());
            if name.starts_with('.') || saves.is_empty() {
                return None;
            }
            Some(Backup {
                when: name_date(&name).unwrap_or_else(|| name.clone()),
                automatic: name.contains(AUTOMATIC),
                path: e.path(),
                saves,
            })
        })
        .collect();
    v.sort_by(|a, b| b.path.cmp(&a.path));
    v
}

/// Copy a folder and compare every file with its original.
fn copy(from: &Path, to: &Path) -> Result<(), String> {
    let io = |e: std::io::Error, p: &Path| format!("{}: {e}", p.display());
    std::fs::create_dir_all(to).map_err(|e| io(e, to))?;
    for e in std::fs::read_dir(from).map_err(|e| io(e, from))? {
        let e = e.map_err(|e| io(e, from))?;
        let (a, b) = (e.path(), to.join(e.file_name()));
        if a.is_dir() {
            copy(&a, &b)?;
            continue;
        }
        std::fs::copy(&a, &b).map_err(|e| io(e, &a))?;
        let (x, y) = (std::fs::read(&a), std::fs::read(&b));
        if x.map_err(|e| io(e, &a))? != y.map_err(|e| io(e, &b))? {
            return Err(format!("{} was not copied correctly.", a.display()));
        }
    }
    Ok(())
}

/// Copy all saves into a new backup, also ones that `read` cannot make sense of. `Ok(None)`: there are none.
pub fn backup(f: &Folders, automatic: bool) -> Result<Option<PathBuf>, String> {
    let mut saves = Vec::new();
    match std::fs::read_dir(&f.saves) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
        Err(e) => return Err(format!("{}: {e}", f.saves.display())),
        Ok(d) => {
            for e in d {
                let e = e.map_err(|e| format!("{}: {e}", f.saves.display()))?;
                let (p, name) = (e.path(), e.file_name());
                let used = std::fs::read_dir(&p).is_ok_and(|mut d| d.next().is_some());
                if used && !name.to_string_lossy().starts_with('.') {
                    saves.push(name);
                }
            }
        }
    }
    if saves.is_empty() {
        return Ok(None);
    }
    let d = local(SystemTime::now());
    let mut name = format!(
        "{:04}-{:02}-{:02} {:02}-{:02}-{:02}",
        d[0], d[1], d[2], d[3], d[4], d[5]
    );
    if automatic {
        name.push_str(AUTOMATIC);
    }
    let first = name.clone();
    let mut n = 2;
    while f.backups.join(&name).exists() {
        name = format!("{first} {n}");
        n += 1;
    }
    // A backup only gets its name once it is complete.
    let tmp = f.backups.join(".unfinished");
    let _ = std::fs::remove_dir_all(&tmp);
    let r = saves
        .iter()
        .try_for_each(|s| copy(&f.saves.join(s), &tmp.join(s)))
        .and_then(|()| {
            let to = f.backups.join(&name);
            rename(&tmp, &to)?;
            Ok(Some(to))
        });
    if r.is_err() {
        let _ = std::fs::remove_dir_all(&tmp);
    }
    r.map_err(|e| format!("The backup could not be made. {e}"))
}

/// A virus scanner may still be reading new files.
fn rename(a: &Path, b: &Path) -> Result<(), String> {
    let mut r = std::fs::rename(a, b);
    for _ in 0..10 {
        if r.is_ok() {
            break;
        }
        std::thread::sleep(std::time::Duration::from_millis(100));
        r = std::fs::rename(a, b);
    }
    r.map_err(|e| format!("{}: {e}", b.display()))
}

/// Put the saves of `from` in place of the ones of the same slots, after a backup of all current saves. Saves in other
/// slots stay. Returns how many were put in place.
pub fn put(f: &Folders, from: &Path) -> Result<usize, String> {
    let new = list(from);
    if new.is_empty() {
        return Err("There are no saves in this folder.".into());
    }
    if same_dir(from, &f.saves) {
        return Err("These are the saves the game already uses.".into());
    }
    backup(f, true)?;
    // All copies first (the game skips folders with a dot), so that a full disk changes nothing.
    let tmp = |s: &Save| f.saves.join(format!(".new-{}", s.slot));
    let clean = || {
        for s in &new {
            let _ = std::fs::remove_dir_all(tmp(s));
        }
    };
    clean();
    if let Err(e) = new
        .iter()
        .try_for_each(|s| copy(&from.join(&s.slot), &tmp(s)))
    {
        clean();
        return Err(format!("Nothing was changed. {e}"));
    }
    for s in &new {
        let (to, old) = (
            f.saves.join(&s.slot),
            f.saves.join(format!(".old-{}", s.slot)),
        );
        let _ = std::fs::remove_dir_all(&old);
        let had = to.exists();
        let r = if had { rename(&to, &old) } else { Ok(()) }.and_then(|()| {
            rename(&tmp(s), &to).inspect_err(|_| {
                if had {
                    let _ = rename(&old, &to);
                }
            })
        });
        if let Err(e) = r {
            clean();
            return Err(format!("{} could not be replaced. {e}", s.title));
        }
        let _ = std::fs::remove_dir_all(&old);
    }
    Ok(new.len())
}

fn same_dir(a: &Path, b: &Path) -> bool {
    matches!((a.canonicalize(), b.canonicalize()), (Ok(a), Ok(b)) if a == b)
}

/// The folder with the saves in a folder the player picked: an install folder, its infamous-recomp folder, the saves
/// folder itself, a backup, or a single save.
pub fn look_in(picked: &Path) -> Option<PathBuf> {
    if read(picked).is_some() {
        return picked.parent().map(Path::to_path_buf);
    }
    ["", "infamous-recomp/gamedata", "gamedata"]
        .iter()
        .flat_map(|p| [picked.join(p), picked.join(p).join(SAVEDATA)])
        .find(|d| !list(d).is_empty())
}

/// Is this program running? Windows does not let anyone open a running program's file for writing (nothing is written).
pub fn running(exe: &Path) -> bool {
    match std::fs::OpenOptions::new().write(true).open(exe) {
        Err(e) => e.raw_os_error() == Some(32), // ERROR_SHARING_VIOLATION
        Ok(_) => false,
    }
}

// ---- dates -----------------------------------------------------------------------------------

/// Year, month, day, hour, minute, second in the player's time zone.
#[cfg(windows)]
fn local(t: SystemTime) -> [u16; 6] {
    #[link(name = "kernel32")]
    extern "system" {
        fn FileTimeToSystemTime(ft: *const [u32; 2], st: *mut [u16; 8]) -> i32;
        fn SystemTimeToTzSpecificLocalTime(
            tz: *const core::ffi::c_void,
            utc: *const [u16; 8],
            local: *mut [u16; 8],
        ) -> i32;
    }
    let d = t.duration_since(UNIX_EPOCH).unwrap_or_default();
    let ticks = (d.as_secs() + 11_644_473_600) * 10_000_000 + u64::from(d.subsec_nanos()) / 100;
    let ft = [ticks as u32, (ticks >> 32) as u32];
    let (mut utc, mut l) = ([0u16; 8], [0u16; 8]);
    // SAFETY: FILETIME is two u32, SYSTEMTIME eight u16 (year, month, weekday, day, hour, minute, second, ms).
    unsafe {
        if FileTimeToSystemTime(&ft, &mut utc) == 0 {
            return [0; 6];
        }
        if SystemTimeToTzSpecificLocalTime(core::ptr::null(), &utc, &mut l) == 0 {
            l = utc;
        }
    }
    [l[0], l[1], l[3], l[4], l[5], l[6]]
}

#[cfg(not(windows))]
fn local(t: SystemTime) -> [u16; 6] {
    // UTC. Days to date: Howard Hinnant's civil_from_days.
    let s = t.duration_since(UNIX_EPOCH).unwrap_or_default().as_secs();
    let z = (s / 86400) as i64 + 719_468;
    let era = z / 146_097;
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + i64::from(m <= 2);
    let d = doy - (153 * mp + 2) / 5 + 1;
    let r = s % 86400;
    [
        y as u16,
        m as u16,
        d as u16,
        (r / 3600) as u16,
        (r / 60 % 60) as u16,
        (r % 60) as u16,
    ]
}

const MONTHS: [&str; 12] = [
    "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
];

fn show(d: [u16; 6]) -> Option<String> {
    let m = MONTHS.get(usize::from(d[1]).checked_sub(1)?)?;
    Some(format!("{} {m} {}, {:02}:{:02}", d[2], d[0], d[3], d[4]))
}

pub fn date(t: SystemTime) -> String {
    show(local(t)).unwrap_or_default()
}

/// The date in a backup's folder name.
fn name_date(name: &str) -> Option<String> {
    let b = name.get(..19)?;
    let v: Vec<u16> = b
        .split(['-', ' '])
        .map(|p| p.parse().ok())
        .collect::<Option<_>>()?;
    show(v.try_into().ok()?)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn put_save(dir: &Path, slot: &str, title: &str, state: &[u8]) {
        let d = dir.join(slot);
        std::fs::create_dir_all(&d).unwrap();
        std::fs::write(d.join("STATE"), state).unwrap();
        std::fs::write(d.join("ICON0.PNG"), b"").unwrap();
        // As written by write_param_sfo in cellSaveData.c.
        let sfo = format!("TITLE=inFamous\nSUB_TITLE={title}\nDETAIL=Reputation: Hero\nCompletion: 22%\n\nATTRIBUTE=0\nLIST_PARAM=\n");
        std::fs::write(d.join("PARAM.SFO"), sfo).unwrap();
    }

    fn state(dir: &Path, slot: &str) -> Vec<u8> {
        std::fs::read(dir.join(slot).join("STATE")).unwrap()
    }

    #[test]
    fn backup_restore_and_copy() {
        let r = std::env::temp_dir().join(format!("infamous-saves-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&r);
        let f = Folders::new(&r.join("mine").join("infamous-recomp"), None);
        assert!(list(&f.saves).is_empty() && backups(&f).is_empty());
        assert_eq!(backup(&f, false), Ok(None));

        put_save(&f.saves, "X_INFAMOUS_0", "(Autosave) 3. First", b"one");
        put_save(&f.saves, "X_INFAMOUS_1", "2. Zero", b"two");
        std::fs::create_dir_all(f.saves.join("EMPTY")).unwrap();
        let l = list(&f.saves);
        assert_eq!(l.len(), 2);
        let a = l.iter().find(|s| s.slot == "X_INFAMOUS_0").unwrap();
        assert!(a.auto && a.title == "3. First");
        assert_eq!(a.details, ["Reputation: Hero", "Completion: 22%"]);
        let b = l.iter().find(|s| s.slot == "X_INFAMOUS_1").unwrap();
        assert!(!b.auto && b.title == "2. Zero");

        // Back up, play on, restore: the old state is back, and what it replaced is in an automatic backup.
        let made = backup(&f, false).unwrap().unwrap();
        put_save(
            &f.saves,
            "X_INFAMOUS_0",
            "(Autosave) 4. Second",
            b"one, later",
        );
        put_save(&f.saves, "X_INFAMOUS_2", "Other slot", b"stays");
        assert_eq!(put(&f, &made), Ok(2));
        assert_eq!(state(&f.saves, "X_INFAMOUS_0"), b"one");
        assert_eq!(state(&f.saves, "X_INFAMOUS_1"), b"two");
        assert_eq!(state(&f.saves, "X_INFAMOUS_2"), b"stays");
        let b = backups(&f);
        assert_eq!(b.len(), 2);
        let auto = b.iter().find(|b| b.automatic).unwrap();
        assert_eq!(auto.saves.len(), 3);
        assert_eq!(state(&auto.path, "X_INFAMOUS_0"), b"one, later");
        assert_eq!(state(&made, "X_INFAMOUS_0"), b"one"); // the backup itself stays
        let left = |d: &Path| {
            std::fs::read_dir(d)
                .unwrap()
                .flatten()
                .filter(|e| e.file_name().to_string_lossy().starts_with('.'))
                .count()
        };
        assert_eq!((left(&f.saves), left(&f.backups)), (0, 0));

        // From another install, however deep the player picked.
        let o = Folders::new(&r.join("other").join("infamous-recomp"), None);
        put_save(&o.saves, "X_INFAMOUS_0", "9. Far", b"far");
        for p in [
            r.join("other"),
            r.join("other/infamous-recomp"),
            o.saves.clone(),
            o.saves.join("X_INFAMOUS_0"),
        ] {
            assert!(same_dir(&look_in(&p).unwrap(), &o.saves));
        }
        assert_eq!(look_in(&r), None);
        assert_eq!(put(&f, &look_in(&r.join("other")).unwrap()), Ok(1));
        assert_eq!(state(&f.saves, "X_INFAMOUS_0"), b"far");
        assert!(put(&f, &f.saves).is_err());

        // A damaged save is not shown, but it is backed up as well before it is replaced.
        std::fs::remove_file(f.saves.join("X_INFAMOUS_0/PARAM.SFO")).unwrap();
        std::fs::write(f.saves.join("X_INFAMOUS_0/STATE"), b"damaged").unwrap();
        assert!(list(&f.saves).iter().all(|s| s.slot != "X_INFAMOUS_0"));
        assert_eq!(put(&f, &made), Ok(2));
        assert_eq!(state(&f.saves, "X_INFAMOUS_0"), b"one");
        assert!(backups(&f)
            .iter()
            .any(|b| b.path.join("X_INFAMOUS_0/STATE").is_file()
                && state(&b.path, "X_INFAMOUS_0") == b"damaged"));
        assert!(put(&f, &r).is_err());
        let _ = std::fs::remove_dir_all(&r);
    }

    #[test]
    fn dates() {
        assert_eq!(
            name_date("2026-12-05 03-09-10 (automatic)").as_deref(),
            Some("5 Dec 2026, 03:09")
        );
        assert_eq!(name_date("something else, longer"), None);
        assert!(date(SystemTime::now()).contains(", "));
    }

    #[test]
    fn a_running_program_is_noticed() {
        assert!(!running(
            Path::new(env!("CARGO_MANIFEST_DIR"))
                .join("Cargo.toml")
                .as_path()
        ));
        assert_eq!(running(&std::env::current_exe().unwrap()), cfg!(windows));
    }
}
