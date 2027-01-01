//! analyze: reads the game's own executable (exefs\main, an NSO) and writes the same folder of
//! files the lifter reads (image\, functions.csv, function_ranges.csv). No Ghidra needed.
//!
//!     analyze --nso <exefs\main> --out <folder>
//!
//! Function starts come from four places that need no disassembler:
//!   * the unwind table (.ARM.exidx, found through MOD0)   * code pointers in the relocation table
//!   * the targets of BL (call) instructions               * exported function symbols
//! The lifter finds the rest itself (branch targets, pc-relative addresses).

use anyhow::{bail, Context, Result};
use sha2::{Digest, Sha256};
use std::collections::BTreeSet;
use std::fmt::Write as _;
use std::fs;
use std::path::PathBuf;

const BASE: u32 = 0x6000_0000;

fn rd32(b: &[u8], o: usize) -> Result<u32> {
    Ok(u32::from_le_bytes(b.get(o..o + 4).context("read past the end of the file")?.try_into()?))
}

fn lz4_block(src: &[u8], out_len: usize) -> Result<Vec<u8>> {
    let mut out: Vec<u8> = Vec::with_capacity(out_len);
    let mut i = 0usize;
    while i < src.len() {
        let token = src[i];
        i += 1;
        let mut lit = (token >> 4) as usize;
        if lit == 15 {
            loop {
                let b = *src.get(i).context("lz4: truncated")?;
                i += 1;
                lit += b as usize;
                if b != 255 { break; }
            }
        }
        out.extend_from_slice(src.get(i..i + lit).context("lz4: truncated literals")?);
        i += lit;
        if i >= src.len() { break; }
        let off = src[i] as usize | (*src.get(i + 1).context("lz4: truncated")? as usize) << 8;
        i += 2;
        if off == 0 || off > out.len() { bail!("lz4: bad match offset"); }
        let mut m = (token & 15) as usize;
        if m == 15 {
            loop {
                let b = *src.get(i).context("lz4: truncated")?;
                i += 1;
                m += b as usize;
                if b != 255 { break; }
            }
        }
        m += 4;
        let start = out.len() - off;
        for k in 0..m { let v = out[start + k]; out.push(v); }
    }
    if out.len() != out_len { bail!("lz4: expected {out_len} bytes, got {}", out.len()); }
    Ok(out)
}

struct Seg { name: String, start: u32, end: u32, off: u32, r: bool, w: bool, x: bool, init: bool }

/// Where a function really ends: follow its instructions (branches, both ways of a conditional) from `start`
/// without leaving `[start, limit)`, and return the address just after the last instruction reached.
/// Constant pools and padding after the last return are therefore not part of the function, so the
/// lifter can tell code from data when it looks for functions that nothing listed.
fn extent(img: &[u8], start: u32, limit: u32) -> u32 {
    let word = |a: u32| -> Option<u32> { let o = (a - BASE) as usize; img.get(o..o + 4).map(|b| u32::from_le_bytes(b.try_into().unwrap())) };
    let mut seen: std::collections::HashSet<u32> = std::collections::HashSet::new();
    let mut work = vec![start];
    let mut hi = start + 4;
    let mut wide = false;
    while let Some(mut a) = work.pop() {
        loop {
            if a < start || a >= limit || !seen.insert(a) { break; }
            let w = match word(a) { Some(w) => w, None => break };
            if a + 4 > hi { hi = a + 4; }
            let cond = w >> 28;
            let always = cond == 0xe;
            if cond == 0xf { a += 4; continue; }
            if (w >> 25) & 7 == 5 {            // B / BL
                let mut imm = w & 0xff_ffff; if imm & 0x80_0000 != 0 { imm |= 0xff00_0000; }
                let t = a.wrapping_add(8).wrapping_add(imm << 2);
                let link = (w >> 24) & 1 == 1;
                if !link { work.push(t); if always { break; } }
                a += 4; continue;
            }
            let ends = (w & 0x0fff_fff0) == 0x012f_ff10                       // bx rm
                || ((w >> 25) & 7 == 4 && (w >> 20) & 1 == 1 && (w >> 15) & 1 == 1)   // ldm / pop with pc
                || (w & 0x0c10_f000) == 0x0410_f000                            // ldr pc, ...
                || (w & 0x0fe0_f000) == 0x01a0_f000                            // mov pc, ...
                || ((w & 0x0c00_f000) == 0x0000_f000 && !(((w >> 21) & 0xf) >= 8 && ((w >> 21) & 0xf) <= 11)); // add pc, ... and friends
            if ends {
                // a jump through a register or a table (not a plain return) may reach code the walk cannot see
                let rn = (w >> 16) & 0xf; let rm = w & 0xf;
                let computed = if (w & 0x0fff_fff0) == 0x012f_ff10 { rm != 14 }
                    else if (w & 0x0c10_f000) == 0x0410_f000 { rn != 13 }
                    else if (w & 0x0fe0_f000) == 0x01a0_f000 { rm != 14 }
                    else if (w & 0x0c00_f000) == 0x0000_f000 { true }
                    else { false };
                if computed { wide = true; }
                if always || (w & 0x0c00_f000) == 0x0000_f000 && (w >> 21) & 0xf == 4 {
                    // `add pc, pc, rX, lsl #2` is followed by a table of branches: visit those too
                    if (w >> 21) & 0xf == 4 && (w & 0x0c00_f000) == 0x0000_f000 {
                        let mut k = a + 4;
                        while let Some(tw) = word(k) { if tw >> 24 == 0xea { work.push(k); k += 4; } else { break; } }
                    }
                    break;
                }
            }
            a += 4;
        }
    }
    if wide { limit } else { hi }
}

fn main() -> Result<()> {
    let mut nso_path = None; let mut out_dir = None;
    let mut a = std::env::args().skip(1);
    while let Some(k) = a.next() {
        match k.as_str() {
            "--nso" => nso_path = a.next().map(PathBuf::from),
            "--out" => out_dir = a.next().map(PathBuf::from),
            _ => bail!("usage: analyze --nso <exefs\\main> --out <folder>"),
        }
    }
    let (nso_path, out_dir) = match (nso_path, out_dir) { (Some(a), Some(b)) => (a, b), _ => bail!("usage: analyze --nso <exefs\\main> --out <folder>") };
    let nso = fs::read(&nso_path).with_context(|| format!("reading {}", nso_path.display()))?;
    if nso.get(0..4) != Some(b"NSO0") { bail!("{} is not an NSO file", nso_path.display()); }
    let source_sha = format!("{:x}", Sha256::digest(&nso));
    let flags = rd32(&nso, 0x0c)?;
    let mut img: Vec<u8> = Vec::new();
    let mut seg_ranges = [(0u32, 0u32); 3];
    for k in 0..3usize {
        let fo = rd32(&nso, 0x10 + 16 * k)? as usize;
        let mo = rd32(&nso, 0x14 + 16 * k)? as usize;
        let sz = rd32(&nso, 0x18 + 16 * k)? as usize;
        let csz = rd32(&nso, 0x60 + 4 * k)? as usize;
        let raw = nso.get(fo..fo + csz).context("segment outside the file")?;
        let seg = if flags >> k & 1 == 1 { lz4_block(raw, sz)? } else { raw.to_vec() };
        if seg.len() != sz { bail!("segment {k} has the wrong size"); }
        if img.len() < mo { img.resize(mo, 0); }
        img.resize(mo + sz, 0);
        img[mo..mo + sz].copy_from_slice(&seg);
        seg_ranges[k] = (mo as u32, sz as u32);
    }
    let data_end = seg_ranges[2].0 + seg_ranges[2].1;
    let mod0 = rd32(&img, 4)? as usize;
    if img.get(mod0..mod0 + 4) != Some(b"MOD0") { bail!("no MOD0 header"); }
    let dynamic = (mod0 as i64 + rd32(&img, mod0 + 4)? as i32 as i64) as usize;
    let bss_start = rd32(&img, mod0 + 8)? + (mod0 as u32) * 0; // offsets in MOD0 are relative to MOD0
    let _ = bss_start;
    let rel0 = |o: usize| -> Result<u32> { Ok((mod0 as i64 + rd32(&img, mod0 + o)? as i32 as i64) as u32) };
    let bss_a = rel0(8)?; let bss_b = rel0(12)?; let eh0 = rel0(16)?; let eh1 = rel0(20)?;
    let al16 = |v: u32| (v + 15) & !15;
    let image_size = al16(bss_b) as usize;
    img.resize(image_size, 0);
    let orig = img.clone();

    // dynamic section
    let mut dt = std::collections::HashMap::new();
    let mut p = dynamic;
    loop { let t = rd32(&orig, p)?; let v = rd32(&orig, p + 4)?; p += 8; if t == 0 { break; } dt.insert(t, v); }
    let dyn_end = p as u32;
    let g = |t: u32| dt.get(&t).copied().unwrap_or(0);
    let (symtab, strtab, strsz) = (g(6), g(5), g(10));
    let sym = |j: u32| -> Result<(u32, u32, u8, u16, String)> {
        let o = (symtab + 16 * j) as usize;
        let nm = rd32(&orig, o)? as usize; let val = rd32(&orig, o + 4)?; let sz = rd32(&orig, o + 8)?;
        let info = orig[o + 12]; let shn = u16::from_le_bytes([orig[o + 14], orig[o + 15]]);
        let s = strtab as usize + nm; let e = orig[s..].iter().position(|&c| c == 0).map(|n| s + n).unwrap_or(s);
        Ok((val, sz, info, shn, String::from_utf8_lossy(&orig[s..e]).into_owned()))
    };
    let nsym = (strtab - symtab) / 16;
    // imported symbols get a fake address of their own, one page apart (so every import is distinct)
    let mut rank = vec![u32::MAX; nsym as usize];
    let mut n = 0u32;
    for j in 3..nsym { if sym(j)?.3 == 0 { rank[j as usize] = n; n += 1; } }

    let mut reloc_csv = String::from("address,type,status,symbol,original_bytes\n");
    let mut ptr_targets: BTreeSet<u32> = BTreeSet::new();
    let mut count = 0usize;
    for (tbl, sz) in [(g(17), g(18)), (g(23), g(2))] {
        let mut j = 0;
        while j < sz {
            let off = rd32(&orig, (tbl + j) as usize)?; let info = rd32(&orig, (tbl + j) as usize + 4)?;
            j += 8;
            let (t, s) = (info & 0xff, info >> 8);
            let a = rd32(&orig, off as usize)?;
            let (v, name) = if t == 23 { (a.wrapping_add(BASE), String::new()) } else {
                let (val, _sz, _i, shn, nm) = sym(s)?;
                if shn == 0 { (BASE + 0xcd4000 + rank[s as usize] * 0x1000, nm) }
                else { (BASE.wrapping_add(val).wrapping_add(if t == 2 { a } else { 0 }), nm) }
            };
            img[off as usize..off as usize + 4].copy_from_slice(&v.to_le_bytes());
            if t == 23 && v >= BASE && v < BASE + seg_ranges[0].1 && v % 4 == 0 { ptr_targets.insert(v); }
            let _ = writeln!(reloc_csv, "0x{:08x},{},APPLIED,\"{}\",{:016x}", BASE + off, t, name, a);
            count += 1;
        }
    }
    let text_len = seg_ranges[0].1;
    let text_end = BASE + text_len - 1;

    // function starts
    let mut starts: BTreeSet<u32> = BTreeSet::new();
    let mut at = eh0; // .ARM.exidx: pairs of (prel31 function offset, unwind info)
    while at + 8 <= eh1 {
        let w = rd32(&orig, at as usize)?;
        if w & 0x8000_0000 == 0 {
            let mut o = w & 0x7fff_ffff; if o & 0x4000_0000 != 0 { o |= 0x8000_0000; }
            let t = BASE.wrapping_add(at.wrapping_add(o));
            if t >= BASE && t <= text_end { starts.insert(t & !3); }
        }
        at += 8;
    }
    starts.extend(ptr_targets.iter().copied());
    let mut off = 0u32;
    while off + 4 <= text_len {
        let w = rd32(&orig, off as usize)?;
        if w >> 24 == 0xEB {
            let mut imm = w & 0xff_ffff; if imm & 0x80_0000 != 0 { imm |= 0xff00_0000; }
            let t = BASE.wrapping_add(off).wrapping_add(8).wrapping_add(imm << 2);
            if t >= BASE && t <= text_end { starts.insert(t); }
        }
        off += 4;
    }
    for j in 1..nsym {
        let (val, _s, info, shn, _n) = sym(j)?;
        if info & 0xf == 2 && shn != 0 && val != 0 { let v = if val < BASE { BASE + val } else { val } & !1; if v >= BASE && v <= text_end { starts.insert(v); } }
    }

    // patch 418: functions the four sources above cannot find. Ghidra, which the project's own builds were translated from, lists them; they are only ever
    // reached through a function pointer (a call through an object's table), so no BL, relocation or unwind entry names them and the translated game had no
    // function there: the boss fight of castle 8-43 aborted with "call_guest: no function at 0x600c99a0". The list (extra_starts.txt, 252 addresses: every
    // function of the project's own table that this analysis leaves out) is added when the image is the one it was made from.
    {
        const EXTRA: &str = include_str!("extra_starts.txt");
        const EXTRA_IMAGE_SHA: &str = "c7a0e8f7cbcdfa41712e780652c1ca26958ef2f1cde81918cb753f15b6fba681";
        let img_sha = format!("{:x}", Sha256::digest(&img));
        if img_sha == EXTRA_IMAGE_SHA {
            let mut added = 0usize;
            for l in EXTRA.lines() {
                let l = l.trim();
                if l.is_empty() { continue; }
                let t = u32::from_str_radix(l.trim_start_matches("0x"), 16).with_context(|| format!("extra_starts.txt: bad address {l}"))?;
                if t >= BASE && t <= text_end && t % 4 == 0 && starts.insert(t) { added += 1; }
            }
            println!("analyze: patch 418: {added} function starts added that only a function pointer reaches");
        } else {
            println!("analyze: patch 418: this image is not the one the extra function list was made from, list not used");
        }
    }

    let mut fcsv = String::from("start,size,name,mode,thunk,ranges\n");
    let v: Vec<u32> = starts.iter().copied().collect();
    for (i, &s) in v.iter().enumerate() {
        let e = v.get(i + 1).copied().unwrap_or(text_end + 1);
        let hi = extent(&orig, s, e);
        let _ = writeln!(fcsv, "0x{:08x},{},\"FUN_{:08x}\",arm,0,1", s, hi - s, s);
    }

    // segments, named like the sections of the file
    let ro = seg_ranges[1].0; let ro_end = ro + seg_ranges[1].1; let da = seg_ranges[2].0;
    let (rel, relsz, jmp, jmpsz) = (g(17), g(18), g(23), g(2));
    let mut segs: Vec<Seg> = Vec::new();
    segs.push(Seg { name: ".text".into(), start: BASE, end: text_end, off: 0, r: true, w: false, x: true, init: true });
    let mut add = |name: &str, s: u32, e: u32, w: bool, init: bool| { segs.push(Seg { name: name.into(), start: BASE + s, end: BASE + e - 1, off: s, r: true, w, x: false, init }); };
    add(".rodata", ro, rel, false, true);
    add(".rel.dyn", rel, rel + relsz, false, true);
    add(".rel.plt", jmp, jmp + jmpsz, false, true);
    add(".hash", g(4), g(0x6fff_fef5), false, true);
    add(".gnu.hash", g(0x6fff_fef5), symtab, false, true);
    add(".dynsym", symtab, strtab, false, true);
    add(".dynstr", strtab, strtab + strsz, false, true);
    add(".rodata.1", strtab + strsz, ro_end, false, true);
    let pltgot = g(3); let pltgot_len = (jmpsz / 8 + 3) * 4; let ia = g(25); let ia_len = g(27);
    add(".data", da, dynamic as u32, true, true);
    add(".dynamic", dynamic as u32, dyn_end, true, true);
    add(".data.1", dyn_end, pltgot, true, true);
    add(".got.plt", pltgot, pltgot + pltgot_len, false, true);
    let got_end = (ia - 4).max(pltgot + pltgot_len);
    add(".got", pltgot + pltgot_len, got_end, false, true);
    if ia > got_end { add(".data.2", got_end, ia, true, true); }
    add(".init_array", ia, ia + ia_len, false, true);
    let bss0 = al16(bss_a);
    segs.push(Seg { name: ".bss".into(), start: BASE + bss0, end: BASE + image_size as u32 - 1, off: bss0, r: true, w: true, x: false, init: false });
    let mut scsv = String::from("name,start,end,length,image_offset,read,write,execute,initialized\n");
    for s in &segs {
        let b = |f: bool| if f { 1 } else { 0 };
        let _ = writeln!(scsv, "{},0x{:08x},0x{:08x},{},{},{},{},{},{}", s.name, s.start, s.end, s.end - s.start + 1, s.off, b(s.r), b(s.w), b(s.x), b(s.init));
    }

    let image_sha = format!("{:x}", Sha256::digest(&img));
    let mut info = String::new();
    let _ = writeln!(info, "program=main\nlanguage=ARM:LE:32:v8\nimage_base=0x{:08x}\nimage_end=0x{:08x}\nimage_size={}\ninitialized_bytes={}\ntext_start=0x{:08x}\ntext_end=0x{:08x}\nimage_sha256={}\nsource_sha256={}",
        BASE, BASE + image_size as u32 - 1, image_size, data_end, BASE, text_end, image_sha, source_sha);
    fs::create_dir_all(out_dir.join("image"))?;
    fs::write(out_dir.join("image").join("main_image.bin"), &img)?;
    fs::write(out_dir.join("image").join("info.txt"), info.replace("\n\n", "\n"))?;
    fs::write(out_dir.join("image").join("segments.csv"), scsv)?;
    fs::write(out_dir.join("image").join("relocations.csv"), reloc_csv)?;
    fs::write(out_dir.join("functions.csv"), fcsv)?;
    fs::write(out_dir.join("function_ranges.csv"), "start,first,last\n")?;
    println!("analyze: image {} bytes, {} relocations, {} function starts, sha256 {}", image_size, count, v.len(), image_sha);
    Ok(())
}
