//! mkbuild: writes the Ninja build file that compiles the translated game.
//!
//!     mkbuild --root <project folder> --cxx <path to clang++.exe> [--build <build folder>]
//!             [--gen <folder with the translated .cpp files>] [--runtime <folder>] [--include <vulkan header folder>] [--exe <where nsmbud.exe goes>]
//!
//! It replaces CMake: the player's PC then needs only the bundled clang and Ninja, no Visual Studio and no CMake.
//! The same rules as CMakeLists.txt: no fast-math, no fused multiply-add, the translated code without tail-call
//! optimisation, and the three runtime files that crash the optimiser get their own switches.

use anyhow::{bail, Context, Result};
use std::fmt::Write as _;
use std::fs;
use std::path::{Path, PathBuf};

fn cpp_files(dir: &Path) -> Result<Vec<String>> {
    let mut v: Vec<String> = fs::read_dir(dir).with_context(|| format!("cannot read {}", dir.display()))?
        .filter_map(|e| e.ok()).map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| n.ends_with(".cpp")).collect();
    v.sort(); Ok(v)
}
/// Ninja paths: forward slashes, spaces and colons escaped.
fn np(p: &str) -> String { p.replace('\\', "/").replace('$', "$$").replace(' ', "$ ").replace(':', "$:") }

fn main() -> Result<()> {
    let (mut root, mut cxx, mut build) = (None, None, None);
    let (mut gen_dir, mut rt_dir, mut inc_dir, mut exe_out): (Option<PathBuf>, Option<PathBuf>, Option<PathBuf>, Option<PathBuf>) = (None, None, None, None);
    let mut safe_gpu = false;      // patch 288: the old flags (gpu_vk.cpp without optimisation, nvn_gpu.cpp without inlining) for a compiler that crashes on the optimised build
    let mut a = std::env::args().skip(1);
    while let Some(k) = a.next() {
        match k.as_str() { "--root" => root = a.next().map(PathBuf::from), "--cxx" => cxx = a.next(), "--build" => build = a.next().map(PathBuf::from), "--gen" => gen_dir = a.next().map(PathBuf::from), "--runtime" => rt_dir = a.next().map(PathBuf::from),
            "--include" => inc_dir = a.next().map(PathBuf::from), "--exe" => exe_out = a.next().map(PathBuf::from),
            "--safe-gpu" => safe_gpu = true,
            _ => bail!("usage: mkbuild --root <folder> --cxx <clang++.exe> [--build <folder>]") }
    }
    let abs = |p: PathBuf| -> PathBuf { if p.is_absolute() { p } else { std::env::current_dir().map(|c| c.join(&p)).unwrap_or(p) } };
    let root = abs(root.context("--root is needed")?); let cxx = cxx.context("--cxx is needed")?;
    let build = abs(build.unwrap_or_else(|| root.join("build")));
    let gen_dir = abs(gen_dir.unwrap_or_else(|| root.join("out"))); let rt_dir = abs(rt_dir.unwrap_or_else(|| root.join("runtime"))); let inc_dir = abs(inc_dir.unwrap_or_else(|| root.join("third_party").join("vulkan"))); let exe_out = exe_out.map(abs);
    let gen = cpp_files(&gen_dir)?; let rt = cpp_files(&rt_dir)?;
    if gen.is_empty() { bail!("out/ is empty: run the lift step first"); }
    if !gen.iter().any(|n| n == "func_table.cpp") { bail!("out/func_table.cpp is missing: the lift step did not finish"); }
    fs::create_dir_all(build.join("obj"))?;
    let fw = |p: &Path| p.to_string_lossy().replace('\\', "/");

    let mut s = String::new();
    writeln!(s, "ninja_required_version = 1.8\ncxx = \"{}\"", cxx.replace('\\', "/").replace('$', "$$"))?;   // quoted: the folders may contain spaces
    writeln!(s, "common = -std=c++17 -ffp-contract=off -fno-fast-math -w -O1 -fno-optimize-sibling-calls -I\"{}\" -I\"{}\"", fw(&rt_dir).replace('$', "$$"), fw(&inc_dir).replace('$', "$$"))?;
    writeln!(s, "rule cxx\n  command = $cxx $common $extra -MD -MF $out.d -c $in -o $out\n  depfile = $out.d\n  deps = gcc\n  description = compile $in")?;
    writeln!(s, "rule link\n  command = $cxx -static -Wl,--subsystem,windows -o $out @$out.rsp -luser32 -lgdi32 -ldbghelp -lwinmm\n  rspfile = $out.rsp\n  rspfile_content = $in\n  description = link $out")?;
    let mut objs = Vec::new();
    for (dir, files, is_gen) in [("out", &gen, true), ("runtime", &rt, false)] {
        let src_dir = if is_gen { fw(&gen_dir) } else { fw(&rt_dir) };
        for f in files.iter() {
            let obj = format!("{}/obj/{}_{}.o", build.to_string_lossy().replace('\\', "/"), dir, &f[..f.len() - 4]);
            let extra = match (is_gen, f.as_str()) {
                (true, _) => "",
                (false, "gpu_vk.cpp") => if safe_gpu { "-O0" } else { "" },
                (false, "nvn_gpu.cpp") => if safe_gpu { "-fno-inline" } else { "" },
                _ => "",
            };
            writeln!(s, "build {}: cxx {}/{}\n  extra = {}", np(&obj), np(&src_dir), f, extra)?;
            objs.push(np(&obj));
        }
    }
    let exe = match &exe_out { Some(e) => fw(e), None => format!("{}/nsmbud.exe", fw(&build)) };
    if let Some(d) = exe_out.as_ref().and_then(|e| e.parent()) { fs::create_dir_all(d)?; }
    writeln!(s, "build {}: link {}\ndefault {}", np(&exe), objs.join(" "), np(&exe))?;
    fs::write(build.join("build.ninja"), s)?;
    println!("build file written: {} translated files + {} runtime files", gen.len(), rt.len());
    Ok(())
}
