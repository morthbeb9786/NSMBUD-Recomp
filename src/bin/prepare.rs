//! prepare: turns the game container (.xci) into the folders the game runs from, using hactool.
//!
//!     prepare --xci <game.xci> --keys <prod.keys> --out <game folder> [--hactool <hactool.exe>] [--keep-nca]
//!
//! Writes <out>\exefs and <out>\romfs. <out>\NCA holds the unpacked container while this runs and is
//! deleted at the end unless --keep-nca is given. The keys file is only handed to hactool by its
//! path: it is never read, copied or printed here, and hactool's output is filtered before it is shown.

use anyhow::{bail, Context, Result};
use sha2::{Digest, Sha256};
use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

/// The `main` of the base game this recompilation was made from (version 1.0.0).
const MAIN_SHA256: &str = "03e4fde420f3fd5fecb73cecf4ae94ff033f5f9197139a3401a4e3c35daf7512";

fn say(s: &str) { println!("{s}"); }

fn find_hactool(given: Option<PathBuf>) -> Option<PathBuf> {
    let mut c: Vec<PathBuf> = Vec::new();
    if let Some(g) = given { c.push(g); }
    if let Ok(exe) = std::env::current_exe() {
        if let Some(d) = exe.parent() {
            for up in [d.to_path_buf(), d.join(".."), d.join("..").join("..")] {
                c.push(up.join("tools").join("hactool.exe")); c.push(up.join("hactool.exe")); c.push(up.join("tools").join("hactool"));
            }
        }
    }
    // also look one level down in a tools folder, so an unpacked "hactool-1.4.0-win" folder works as it is
    let mut roots: Vec<PathBuf> = vec![PathBuf::from(r"D:\Work\Tools")];
    if let Ok(exe) = std::env::current_exe() { if let Some(d) = exe.parent() { for up in [d.to_path_buf(), d.join(".."), d.join("..").join("..")] { roots.push(up.join("tools")); } } }
    for r in roots {
        c.push(r.join("hactool.exe")); c.push(r.join("hactool").join("hactool.exe"));
        if let Ok(rd) = fs::read_dir(&r) {
            for e in rd.flatten() { if e.file_name().to_string_lossy().to_lowercase().starts_with("hactool") { c.push(e.path().join("hactool.exe")); } }
        }
    }
    if let Ok(p) = std::env::var("PATH") {
        for d in std::env::split_paths(&p) { c.push(d.join("hactool.exe")); c.push(d.join("hactool")); }
    }
    c.into_iter().find(|p| p.is_file())
}

/// Runs hactool; returns its text output with anything that looks like a key value removed.
fn run(hactool: &Path, keys: &Path, args: &[String]) -> Result<(bool, String)> {
    let out = Command::new(hactool).arg("-k").arg(keys).args(args)
        .stdin(Stdio::null()).output().with_context(|| format!("could not start {}", hactool.display()))?;
    let mut text = String::from_utf8_lossy(&out.stdout).into_owned();
    text.push_str(&String::from_utf8_lossy(&out.stderr));
    // hactool does not print keys, but never let a 32-digit hex string through, to be safe
    let safe: Vec<String> = text.lines().map(|l| {
        let t = l.trim();
        if t.len() >= 32 && t.chars().filter(|c| c.is_ascii_hexdigit()).count() >= 32 && t.split_whitespace().any(|w| w.len() >= 32 && w.chars().all(|c| c.is_ascii_hexdigit()) && !w.ends_with(".nca")) {
            "(a line with long hex digits was hidden)".to_string()
        } else { l.to_string() }
    }).collect();
    Ok((out.status.success(), safe.join("\n")))
}

fn main() -> Result<()> {
    let (mut xci, mut keys, mut out, mut hact, mut keep) = (None, None, None, None, false);
    let mut a = std::env::args().skip(1);
    while let Some(k) = a.next() {
        match k.as_str() {
            "--xci" => xci = a.next().map(PathBuf::from),
            "--keys" => keys = a.next().map(PathBuf::from),
            "--out" => out = a.next().map(PathBuf::from),
            "--hactool" => hact = a.next().map(PathBuf::from),
            "--keep-nca" => keep = true,
            _ => bail!("usage: prepare --xci <game.xci> --keys <prod.keys> --out <game folder> [--hactool <path>] [--keep-nca]"),
        }
    }
    let (xci, keys, out) = match (xci, keys, out) { (Some(a), Some(b), Some(c)) => (a, b, c), _ => bail!("usage: prepare --xci <game.xci> --keys <prod.keys> --out <game folder> [--hactool <path>] [--keep-nca]") };
    if !xci.is_file() { bail!("The game file was not found: {}", xci.display()); }
    if !keys.is_file() { bail!("The keys file was not found: {}", keys.display()); }
    let hactool = find_hactool(hact).context("hactool was not found. Put hactool.exe in the tools folder next to this program.")?;
    say(&format!("[1/4] Using hactool: {}", hactool.display()));

    let nca_dir = out.join("NCA"); let exefs = out.join("exefs"); let romfs = out.join("romfs");
    for d in [&nca_dir, &exefs, &romfs] { if d.exists() { fs::remove_dir_all(d).with_context(|| format!("could not clear {}", d.display()))?; } }
    fs::create_dir_all(&nca_dir)?;

    say("[2/4] Opening the game file (this reads about 4 GB, a minute or two) ...");
    let (ok, txt) = run(&hactool, &keys, &["-t".into(), "xci".into(), format!("--securedir={}", nca_dir.display()), xci.display().to_string()])?;
    let mut ncas: Vec<PathBuf> = fs::read_dir(&nca_dir)?.filter_map(|e| e.ok()).map(|e| e.path())
        .filter(|p| p.extension().map_or(false, |x| x == "nca") && !p.to_string_lossy().ends_with(".cnmt.nca")).collect();
    if !ok || ncas.is_empty() {
        say(&txt);
        bail!("The game file could not be opened. The usual causes are a keys file that is too old for this game, or a damaged game file.");
    }
    say(&format!("      found {} content files", ncas.len()));

    // the program content holds exefs and romfs: pick the one hactool calls "Program" (the biggest if several)
    say("[3/4] Finding the game's program files ...");
    ncas.sort_by_key(|p| std::cmp::Reverse(fs::metadata(p).map(|m| m.len()).unwrap_or(0)));
    let mut program: Option<PathBuf> = None;
    for p in &ncas {
        let (_ok, t) = run(&hactool, &keys, &["-t".into(), "nca".into(), p.display().to_string()])?;
        if t.lines().any(|l| l.trim_start().starts_with("Content Type:") && l.contains("Program")) { program = Some(p.clone()); break; }
    }
    let program = program.context("No program content was found in the game file.")?;
    say("      extracting exefs and romfs (about 2.7 GB, a few minutes) ...");
    let (ok, txt) = run(&hactool, &keys, &["-t".into(), "nca".into(), format!("--exefsdir={}", exefs.display()), format!("--romfsdir={}", romfs.display()), program.display().to_string()])?;
    let main_path = exefs.join("main");
    if !ok || !main_path.is_file() || !romfs.is_dir() {
        say(&txt);
        bail!("The program files could not be extracted. The keys file may be missing a key this game needs.");
    }

    say("[4/4] Checking the game version ...");
    let sha = format!("{:x}", Sha256::digest(&fs::read(&main_path)?));
    if !keep {
        let _ = fs::remove_dir_all(&nca_dir);
        say("      removed the temporary working files");
    }
    if sha != MAIN_SHA256 {
        say(&format!("This is not the version this recompilation was made for (main = {}...).", &sha[..8]));
        say("Use the original game as it came on the cartridge (version 1.0.0), without updates.");
        std::process::exit(3);
    }
    say(&format!("Done. The game files are in {}", out.display()));
    Ok(())
}
