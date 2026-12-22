//! First milestone: load everything, verify it, and decode every instruction.
//!
//!     cargo run --release --bin check -- D:\Work\NSMBUD_RECOMP

use anyhow::Result;
use capstone::prelude::*;
use nsmbud_recomp::{functions, image::Image, plt};
use std::collections::HashMap;
use std::path::PathBuf;

fn main() -> Result<()> {
    let dir: PathBuf = std::env::args()
        .nth(1)
        .unwrap_or_else(|| r"D:\Work\NSMBUD\ghidra\NSMBUD_RECOMP".to_string())
        .into();

    // ---- image ----
    let img = Image::load(&dir)?;
    println!("== Image ==");
    println!("base 0x{:08x}, {} bytes, checksum OK", img.base, img.bytes.len());
    println!("sha256 {}", img.sha256);
    println!(".text 0x{:08x}..0x{:08x}", img.text_start, img.text_end);
    for s in &img.segments {
        let flags = format!(
            "{}{}{}",
            if s.read { 'r' } else { '-' },
            if s.write { 'w' } else { '-' },
            if s.execute { 'x' } else { '-' }
        );
        println!("  {:<12} 0x{:08x}..0x{:08x} {} {}", s.name, s.start, s.end, flags, s.len);
    }

    // ---- functions ----
    let funcs = functions::load(&dir, &img)?;
    let thunks = funcs.iter().filter(|f| f.thunk).count();
    let split = funcs.iter().filter(|f| f.ranges.len() > 1).count();
    println!("\n== Functions in .text ==");
    println!("{} functions ({} thunks, {} split into several ranges)", funcs.len(), thunks, split);

    // ---- PLT ----
    let got = plt::load_got_names(&dir)?;
    let stubs = plt::find_stubs(&img, &got);
    let resolved = stubs.iter().filter(|s| s.import.is_some()).count();
    println!("\n== PLT stubs ==");
    println!("{} stubs, {} matched to an import by name", stubs.len(), resolved);
    for s in stubs.iter().take(3) {
        println!(
            "  0x{:08x} -> slot 0x{:08x} -> {}",
            s.addr,
            s.got_slot,
            s.import.as_deref().unwrap_or("?")
        );
    }

    // ---- decode everything ----
    let cs = Capstone::new()
        .arm()
        .mode(arch::arm::ArchMode::Arm)
        .detail(false)
        .build()
        .map_err(|e| anyhow::anyhow!("capstone: {e}"))?;

    let mut total = 0u64;
    let mut undecodable = 0u64;
    let mut single_ok = 0u64;
    let mut bad: HashMap<u32, u64> = HashMap::new();
    let mut mnemonics: HashMap<String, u64> = HashMap::new();
    for f in &funcs {
        for &(first, last) in &f.ranges {
            let len = last - first + 1;
            let Some(code) = img.slice(first, len) else { continue };
            let mut pos = 0usize;
            while pos < code.len() {
                let insns = cs
                    .disasm_all(&code[pos..], (first as u64) + pos as u64)
                    .map_err(|e| anyhow::anyhow!("capstone: {e}"))?;
                let mut used = 0usize;
                for i in insns.iter() {
                    total += 1;
                    used += i.bytes().len();
                    *mnemonics.entry(i.mnemonic().unwrap_or("?").to_string()).or_default() += 1;
                }
                pos += used;
                if pos < code.len() {
                    // does a fresh single-word decode work?
                    let one = cs.disasm_count(&code[pos..pos + 4], (first as u64) + pos as u64, 1);
                    if let Ok(v) = &one {
                        if let Some(i) = v.iter().next() {
                            total += 1;
                            *mnemonics.entry(i.mnemonic().unwrap_or("?").to_string()).or_default() += 1;
                            single_ok += 1;
                            pos += 4;
                            continue;
                        }
                    }
                    undecodable += 1;
                    let w = u32::from_le_bytes(code[pos..pos + 4].try_into().unwrap());
                    *bad.entry(w).or_default() += 1;
                    pos += 4; // skip one word and carry on
                }
            }
        }
    }
    println!("\n== Decoding ==");
    println!("recovered by single-word decode: {single_ok}");
    println!("{total} instructions decoded, {undecodable} undecodable words");
    let mut badv: Vec<_> = bad.into_iter().collect();
    badv.sort_by(|a, b| b.1.cmp(&a.1));
    for (w, c) in badv.iter().take(10) {
        println!("  undecodable 0x{w:08x} x {c}");
    }
    println!("{} distinct mnemonics; most common:", mnemonics.len());
    let mut top: Vec<_> = mnemonics.into_iter().collect();
    top.sort_by(|a, b| b.1.cmp(&a.1));
    for (m, c) in top.iter().take(12) {
        println!("  {c:>9}  {m}");
    }
    Ok(())
}
