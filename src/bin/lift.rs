//! Translate every function in the image to C++.
//!
//!     cargo run --release --bin lift -- --dir D:\Work\NSMBUD_RECOMP --out D:\Work\nsmbud-recomp\out
//!
//! Options: --only 0x60001234,0x60002000   lift just these functions (for testing)
//!          --chunk 256                    functions per .cpp file
//!          --comments                     put the disassembly in the generated code

use anyhow::{bail, Context, Result};
use capstone::prelude::*;
use nsmbud_recomp::lift::{lift, Env, Lifted};
use nsmbud_recomp::{functions, image::Image, parse_num};
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::fmt::Write as _;
use std::fs;
use std::path::PathBuf;

struct FnEnv<'a> {
    img: &'a Image,
    starts: &'a HashSet<u32>,
    ranges: &'a [(u32, u32)],
}

impl Env for FnEnv<'_> {
    fn in_func(&self, a: u32) -> bool {
        self.ranges.iter().any(|&(lo, hi)| a >= lo && a <= hi)
    }
    fn is_func(&self, a: u32) -> bool {
        self.starts.contains(&a)
    }
    fn const_word(&self, a: u32) -> Option<u32> {
        let seg = self.img.segment_of(a)?;
        if seg.write || !seg.initialized {
            return None;
        }
        self.img.read_u32(a)
    }
}

struct Args {
    dir: PathBuf,
    out: PathBuf,
    only: Option<HashSet<u32>>,
    chunk: usize,
    comments: bool,
}

fn parse_args() -> Result<Args> {
    let mut a = Args {
        dir: PathBuf::from(r"D:\Work\NSMBUD\ghidra\NSMBUD_RECOMP"),
        out: PathBuf::from("out"),
        only: None,
        chunk: 256,
        comments: false,
    };
    let mut it = std::env::args().skip(1);
    while let Some(k) = it.next() {
        match k.as_str() {
            "--dir" => a.dir = it.next().context("--dir needs a value")?.into(),
            "--out" => a.out = it.next().context("--out needs a value")?.into(),
            "--chunk" => a.chunk = it.next().context("--chunk needs a value")?.parse()?,
            "--comments" => a.comments = true,
            "--only" => {
                let v = it.next().context("--only needs a value")?;
                let mut set = HashSet::new();
                for x in v.split(',').filter(|x| !x.is_empty()) {
                    set.insert(parse_num(x)?);
                }
                a.only = Some(set);
            }
            other => bail!("unknown option {other}"),
        }
    }
    Ok(a)
}

struct Done {
    start: u32,
    text: String,
    callees: BTreeSet<u32>,
    ext: BTreeSet<u32>,
    insns: usize,
    unimpl: usize,
    computed: usize,
    tables: usize,
    computed_rows: Vec<String>,
}

/// Entries of an offset switch table (`add rX, pc, #imm` ... `add pc, rA, rB`) that land in `lo..=hi_limit`, as the translator's own
/// table finder would read them, but allowing targets in the stretch of code just past the end of the function.
fn offset_table_targets(img: &Image, addr: u32, regs: [u32; 2], lo: u32, hi_limit: u32) -> Vec<u32> {
    for &base_reg in &regs {
        for k in 1..=8u32 {
            let ia = addr.wrapping_sub(4 * k);
            let Some(iw) = img.read_u32(ia) else { break };
            let is_add = iw & 0x0fff_0000 == 0x028f_0000;
            let is_sub = iw & 0x0fff_0000 == 0x024f_0000;
            if (is_add || is_sub) && (iw >> 12) & 0xf == base_reg && iw >> 28 == 0xe {
                let imm = (iw & 0xff).rotate_right(((iw >> 8) & 0xf) * 2);
                let pc = ia.wrapping_add(8);
                let base = if is_add { pc.wrapping_add(imm) } else { pc.wrapping_sub(imm) };
                let mut v = Vec::new();
                let mut a = base;
                while let Some(off) = img.read_u32(a) {
                    let t = base.wrapping_add(off);
                    if t & 3 == 0 && t >= lo && t <= hi_limit && img.in_text(t) && v.len() < 4096 {
                        v.push(t);
                        a += 4;
                    } else {
                        break;
                    }
                }
                if !v.is_empty() {
                    return v;
                }
            }
        }
    }
    Vec::new()
}

static FALL_THROUGH: std::sync::atomic::AtomicUsize = std::sync::atomic::AtomicUsize::new(0);      // patch 420: how many places flow straight into the next function

fn lift_function(
    f: &functions::Function,
    img: &Image,
    starts: &HashSet<u32>,
    cs: &Capstone,
    comments: bool,
    unimpl_by_mn: &mut HashMap<String, u64>,
    unimpl_by_tag: &mut HashMap<String, u64>,
    unimpl_rows: &mut Vec<String>,
) -> Done {
    // Ghidra sometimes ends a function's range one instruction early, in the middle of straight-line code. Where a range
    // ends on an instruction that falls through, carry on past it until the code really ends or another function begins.
    let mut ranges: Vec<(u32, u32)> = f.ranges.clone();
    // A switch table may point at code that Ghidra left out of the function because only the table reaches it. When an entry
    // lands just past the end of the range that holds the jump, stretch the range to cover it (stopping before any other function).
    for i in 0..ranges.len() {
        let (lo, hi) = ranges[i];
        let mut new_hi = hi;
        let mut a = lo & !3;
        while a <= hi {
            if let Some(w) = img.read_u32(a) {
                if w >> 28 == 0xe && (w >> 25) & 7 == 0 && (w >> 21) & 0xf == 4 && (w >> 20) & 1 == 0 && (w >> 12) & 0xf == 15
                    && (w >> 4) & 1 == 0 && (w >> 5) & 3 == 0 && (w >> 7) & 0x1f == 0 {
                    for t in offset_table_targets(img, a, [(w >> 16) & 0xf, w & 0xf], lo, hi.saturating_add(0x800)) {
                        if t > new_hi && !(hi + 1..=t).step_by(4).any(|x| starts.contains(&x)) {
                            new_hi = t + 3;
                        }
                    }
                }
            }
            a += 4;
        }
        if new_hi > hi { ranges[i].1 = new_hi; }
    }
    for _ in 0..4 {
        let mut grew = false;
        for i in 0..ranges.len() {
            let hi = ranges[i].1;
            let mut a = (hi + 1) & !3;
            if (hi + 1) & 3 != 0 || a == 0 { continue; }
            let probe = FnEnv { img, starts, ranges: &ranges };
            let Some(w) = img.read_u32(a - 4) else { continue };
            if !probe.in_func(a - 4) || lift(a - 4, w, &probe).ends_flow { continue; }
            let mut n = 0;
            let mut new_hi = hi;
            while n < 64 && !starts.contains(&a) && !ranges.iter().any(|&(lo, h)| a >= lo && a <= h) {
                let Some(w) = img.read_u32(a) else { break };
                new_hi = a + 3;
                n += 1;
                let probe = FnEnv { img, starts, ranges: &ranges };
                if lift(a, w, &probe).ends_flow { break; }
                a += 4;
            }
            if new_hi != hi { ranges[i].1 = new_hi; grew = true; }
        }
        if !grew { break; }
    }
    let env = FnEnv { img, starts, ranges: &ranges };
    let mut seen: BTreeMap<u32, (u32, Lifted)> = BTreeMap::new();
    let mut work = vec![f.start];
    while let Some(a) = work.pop() {
        if seen.contains_key(&a) || a & 3 != 0 || !env.in_func(a) {
            continue;
        }
        let Some(w) = img.read_u32(a) else { continue };
        let l = lift(a, w, &env);
        for &t in l.labels.iter().chain(l.jump_targets.iter()) {
            work.push(t);
        }
        if !l.ends_flow {
            work.push(a + 4);
        }
        seen.insert(a, (w, l));
    }

    let mut labels: BTreeSet<u32> = BTreeSet::new();
    labels.insert(f.start);
    let mut callees = BTreeSet::new();
    let mut ext = BTreeSet::new();
    let (mut unimpl, mut computed, mut tables) = (0, 0, 0);
    let mut computed_rows: Vec<String> = Vec::new();
    for (_, (_, l)) in &seen {
        labels.extend(l.labels.iter().copied());
        callees.extend(l.callees.iter().copied());
        ext.extend(l.ext_targets.iter().copied());
        if l.unimpl.is_some() {
            unimpl += 1;
        }
        if l.computed_jump {
            computed += 1;
        }
        if !l.jump_targets.is_empty() {
            tables += 1;
        }
    }

    let mut text = String::new();
    let _ = writeln!(text, "// {} ({} bytes)", f.name, f.size);
    let _ = writeln!(text, "void f_{:08x}(Ctx* c) {{\n    DECL_REGS();", f.start);
    // some functions have code at lower addresses than their entry point
    if seen.keys().next().copied() != Some(f.start) {
        let _ = writeln!(text, "    goto L_{:08x};", f.start);
    }
    for (&a, (w, l)) in &seen {
        let dis = cs
            .disasm_count(&w.to_le_bytes(), a as u64, 1)
            .ok()
            .and_then(|v| v.iter().next().map(|i| format!("{} {}", i.mnemonic().unwrap_or("?"), i.op_str().unwrap_or(""))))
            .unwrap_or_else(|| format!(".word 0x{w:08x}"));
        if l.computed_jump {
            computed_rows.push(format!("0x{a:08x},\"{dis}\",f_{:08x}", f.start));
        }
        if let Some(tag) = &l.unimpl {
            let mn = dis.split_whitespace().next().unwrap_or("?");
            let mn = mn.split('.').next().unwrap_or(mn).to_string();
            *unimpl_by_mn.entry(mn).or_default() += 1;
            *unimpl_by_tag.entry(tag.clone()).or_default() += 1;
            unimpl_rows.push(format!("0x{a:08x},0x{w:08x},{tag},\"{dis}\",f_{:08x}", f.start));
        }
        if labels.contains(&a) {
            let _ = writeln!(text, "L_{a:08x}:");
        }
        if comments {
            let _ = writeln!(text, "    // {a:08x}: {dis}");
        }
        if l.lines.is_empty() {
            let _ = writeln!(text, "    ;");
        }
        for line in &l.lines {
            let line = line.replace("@@TEXT@@", &dis.replace('"', "'"));
            let _ = writeln!(text, "    {line}");
        }
        if !l.ends_flow && !seen.contains_key(&(a + 4)) {
            if starts.contains(&(a + 4)) {
                // patch 420: the code flows straight into the next function (a start the analysis found, or one added to it): carry on there like a tail call
                let _ = writeln!(text, "    SAVE_REGS(); f_{:08x}(c); return;", a + 4);
                FALL_THROUGH.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                callees.insert(a + 4);
            } else {
                let _ = writeln!(
                    text,
                    "    SAVE_REGS(); recomp_unimpl(0x{:08x}, \"ran off the end of the function\");",
                    a + 4
                );
            }
        }
    }
    text.push_str("}\n\n");
    Done { start: f.start, text, callees, ext, insns: seen.len(), unimpl, computed, tables, computed_rows }
}

/// Leaves a file alone when its content is unchanged, so a rebuild only recompiles what really changed.
fn write_if_changed(path: &std::path::Path, data: &[u8]) -> Result<()> {
    if let Ok(old) = fs::read(path) {
        if old == data {
            return Ok(());
        }
    }
    fs::write(path, data)?;
    Ok(())
}

fn main() -> Result<()> {
    let args = parse_args()?;
    let img = Image::load(&args.dir)?;
    let funcs = functions::load(&args.dir, &img)?;
    let starts: HashSet<u32> = funcs.iter().map(|f| f.start).collect();
    println!("{} functions in .text", funcs.len());

    let cs = Capstone::new()
        .arm()
        .mode(arch::arm::ArchMode::Arm)
        .detail(false)
        .build()
        .map_err(|e| anyhow::anyhow!("capstone: {e}"))?;

    // Code that builds a function's address the position-independent way (a literal offset plus pc,
    // or "add rX, pc, #imm") but that Ghidra never made a function: find those targets and lift them.
    let mut funcs = funcs;
    let mut starts = starts;
    {
        let mut covered: BTreeMap<u32, u32> = BTreeMap::new(); // range start -> range end
        for f in &funcs {
            for &(lo, hi) in &f.ranges {
                covered.insert(lo, hi);
            }
        }
        let in_known = |a: u32| covered.range(..=a).next_back().map_or(false, |(_, &hi)| a <= hi);
        let mut cand: BTreeSet<u32> = BTreeSet::new();
        let mut a = img.text_start & !3;
        while a + 8 <= img.text_end {
            let w = img.read_u32(a).unwrap_or(0);
            let mut t: Option<u32> = None;
            if w & 0xf000_0000 != 0xf000_0000 {
                if w & 0x0fff_0000 == 0x028f_0000 {
                    // add rd, pc, #imm (rotated 8-bit immediate)
                    let imm = (w & 0xff).rotate_right(((w >> 8) & 0xf) * 2);
                    // ...unless it is the start of a switch table of offsets, which a following `add pc, rA, rB`
                    // uses: that address is data, not a function, and must not be lifted as code.
                    let rd = (w >> 12) & 0xf;
                    let mut table_base = false;
                    for k in 1..=6u32 {
                        let nw = img.read_u32(a + 4 * k).unwrap_or(0);
                        if nw & 0xf000_0000 != 0xf000_0000 && nw & 0x0ff0_f010 == 0x0080_f000 && ((nw >> 16) & 0xf == rd || nw & 0xf == rd) {
                            table_base = true;
                            break;
                        }
                    }
                    if !table_base {
                        t = Some(a.wrapping_add(8).wrapping_add(imm));
                    }
                } else if w & 0x0fff_0ff0 == 0x008f_0000 {
                    // add rd, pc, rm   with rm loaded by "ldr rm, [pc, #off]" in the few instructions before
                    let rm = w & 0xf;
                    for back in 1..=4u32 {
                        let p = a.wrapping_sub(back * 4);
                        if p < img.text_start { break; }
                        let pw = img.read_u32(p).unwrap_or(0);
                        if pw & 0x0f7f_0000 == 0x051f_0000 && (pw >> 12) & 0xf == rm {
                            let off = pw & 0xfff;
                            let la = if (pw >> 23) & 1 == 1 { p + 8 + off } else { p + 8 - off };
                            if let Some(lit) = img.read_u32(la) {
                                t = Some(a.wrapping_add(8).wrapping_add(lit));
                            }
                            break;
                        }
                    }
                }
            }
            if let Some(t) = t {
                if t & 3 == 0 && img.in_text(t) && !starts.contains(&t) && !in_known(t) {
                    let ok = cs.disasm_count(&img.read_u32(t).unwrap_or(0).to_le_bytes(), t as u64, 1).map_or(false, |v| v.len() == 1);
                    if ok {
                        cand.insert(t);
                    }
                }
            }
            a += 4;
        }
        let mut sorted: Vec<u32> = starts.iter().copied().collect();
        sorted.sort();
        for t in &cand {
            let end = sorted.iter().copied().find(|&s| s > *t).unwrap_or(t + 4).min(t + 0x4000);
            starts.insert(*t);
            funcs.push(functions::Function { start: *t, size: end - t, name: format!("PCREL_{t:08x}"), thunk: false, ranges: vec![(*t, end - 1)] });
        }
        println!("{} extra functions found from pc-relative address computations", cand.len());
    }

    // Code addresses stored in data (virtual method tables, callback lists, jump tables) show up in
    // the relocation table.  Any such address that points into .text but is not a function yet is
    // an entry point the game can call through a pointer, so lift it too.
    {
        let rel_path = args.dir.join("image").join("relocations.csv");
        let mut rdr = csv::Reader::from_path(&rel_path).context("relocations.csv")?;
        let mut cand: BTreeSet<u32> = BTreeSet::new();
        for rec in rdr.records() {
            let r = rec?;
            let a = match parse_num(&r[0]) { Ok(v) => v, Err(_) => continue };
            let t = match img.read_u32(a) { Some(v) => v, None => continue };
            if t & 3 == 0 && img.in_text(t) && !starts.contains(&t) {
                let ok = cs.disasm_count(&img.read_u32(t).unwrap_or(0).to_le_bytes(), t as u64, 1).map_or(false, |v| v.len() == 1);
                if ok {
                    cand.insert(t);
                }
            }
        }
        let mut sorted: Vec<u32> = starts.iter().copied().collect();
        sorted.sort();
        for t in &cand {
            let end = sorted.iter().copied().find(|&s| s > *t).unwrap_or(t + 4).min(t + 0x4000);
            starts.insert(*t);
            funcs.push(functions::Function { start: *t, size: end - t, name: format!("RELOC_{t:08x}"), thunk: false, ranges: vec![(*t, end - 1)] });
        }
        println!("{} extra functions found from code pointers in the relocation table", cand.len());
    }

    let mut unimpl_by_mn: HashMap<String, u64> = HashMap::new();
    let mut unimpl_by_tag: HashMap<String, u64> = HashMap::new();
    let mut unimpl_rows: Vec<String> = Vec::new();
    let mut done: Vec<Done> = Vec::new();
    let mut next = 0usize;
    let mut synthetic = 0usize;
    loop {
        while next < funcs.len() {
            let f = &funcs[next];
            next += 1;
            if let Some(only) = &args.only {
                if !only.contains(&f.start) {
                    continue;
                }
            }
            done.push(lift_function(
                f,
                &img,
                &starts,
                &cs,
                args.comments,
                &mut unimpl_by_mn,
                &mut unimpl_by_tag,
                &mut unimpl_rows,
            ));
        }
        // Branch targets that no function covers (code Ghidra never made a function of, such as
        // the shared tail of a routine): make each one a function of its own and lift it too.
        let mut sorted: Vec<u32> = starts.iter().copied().collect();
        sorted.sort();
        let mut found: BTreeSet<u32> = BTreeSet::new();
        for d in &done {
            for &t in &d.ext {
                if !starts.contains(&t) && img.in_text(t) && t & 3 == 0 {
                    found.insert(t);
                }
            }
        }
        if found.is_empty() {
            break;
        }
        for t in found {
            let end = sorted.iter().copied().find(|&s| s > t).unwrap_or(t + 4).min(t + 0x4000);
            starts.insert(t);
            synthetic += 1;
            funcs.push(functions::Function {
                start: t,
                size: end - t,
                name: format!("SYN_{t:08x}"),
                thunk: false,
                ranges: vec![(t, end - 1)],
            });
        }
    }
    println!("{synthetic} extra functions found from branch targets");

    fs::create_dir_all(&args.out)?;
    // an older lift may have written more chunk files than this one will: remove them, or they are built twice
    for e in fs::read_dir(&args.out)? {
        let e = e?;
        let n = e.file_name().to_string_lossy().to_string();
        if n.starts_with("chunk_") && (n.ends_with(".cpp") || n.ends_with(".cpp.orig")) {
            fs::remove_file(e.path())?;
        }
    }
    // chunk files
    for (i, group) in done.chunks(args.chunk).enumerate() {
        let mut t = String::from("#include \"recomp.h\"\n\n");
        let mut protos: BTreeSet<u32> = BTreeSet::new();
        for d in group {
            protos.extend(d.callees.iter().copied());
        }
        for p in &protos {
            let _ = writeln!(t, "void f_{p:08x}(Ctx* c);");
        }
        t.push('\n');
        for d in group {
            t.push_str(&d.text);
        }
        write_if_changed(&args.out.join(format!("chunk_{i:04}.cpp")), t.as_bytes())?;
    }
    // function table, sorted by address (call_guest binary-searches it)
    let mut tab = String::from("#include \"recomp.h\"\n\n");
    done.sort_by_key(|d| d.start);   // chunks are already written; only the table needs address order
    for d in &done {
        let _ = writeln!(tab, "void f_{:08x}(Ctx* c);", d.start);
    }
    tab.push_str("\nconst FuncEntry g_funcs[] = {\n");
    for d in &done {
        let _ = writeln!(tab, "    {{0x{:08x}u, f_{:08x}}},", d.start, d.start);
    }
    let _ = writeln!(tab, "}};\nconst uint32_t g_func_count = {};", done.len());
    write_if_changed(&args.out.join("func_table.cpp"), tab.as_bytes())?;

    // report
    let insns: usize = done.iter().map(|d| d.insns).sum();
    let unimpl: usize = done.iter().map(|d| d.unimpl).sum();
    let f_unimpl = done.iter().filter(|d| d.unimpl > 0).count();
    let f_computed = done.iter().filter(|d| d.computed > 0).count();
    let tables: usize = done.iter().map(|d| d.tables).sum();
    println!("lift: patch 420: {} places where a function flows straight into the next one now continue there", FALL_THROUGH.load(std::sync::atomic::Ordering::Relaxed));
    let mut rep = String::new();
    let _ = writeln!(rep, "functions lifted:            {}", done.len());
    let _ = writeln!(rep, "instructions reached:        {insns}");
    let _ = writeln!(rep, "  translated:                {}", insns - unimpl);
    let _ = writeln!(rep, "  not translated yet:        {unimpl}  ({:.3}%)", 100.0 * unimpl as f64 / insns.max(1) as f64);
    let _ = writeln!(rep, "functions fully translated:  {}", done.len() - f_unimpl);
    let _ = writeln!(rep, "functions with a gap:        {f_unimpl}");
    let _ = writeln!(rep, "switch tables resolved:      {tables}");
    let _ = writeln!(rep, "functions with an unresolved computed jump: {f_computed}");
    let mut by_tag: Vec<_> = unimpl_by_tag.into_iter().collect();
    by_tag.sort_by(|a, b| b.1.cmp(&a.1).then(a.0.cmp(&b.0)));
    let _ = writeln!(rep, "\nnot translated, by kind:");
    for (k, v) in &by_tag {
        let _ = writeln!(rep, "  {v:>8}  {k}");
    }
    let mut by_mn: Vec<_> = unimpl_by_mn.into_iter().collect();
    by_mn.sort_by(|a, b| b.1.cmp(&a.1).then(a.0.cmp(&b.0)));
    let _ = writeln!(rep, "\nnot translated, by instruction (top 40):");
    for (k, v) in by_mn.iter().take(40) {
        let _ = writeln!(rep, "  {v:>8}  {k}");
    }
    print!("{rep}");
    fs::write(args.out.join("coverage.txt"), &rep)?;
    let mut rows = String::from("address,word,kind,disassembly,function\n");
    for r in &unimpl_rows {
        rows.push_str(r);
        rows.push('\n');
    }
    fs::write(args.out.join("untranslated.csv"), rows)?;
    let mut cj = String::from("address,disassembly,function\n");
    for d in &done {
        for r in &d.computed_rows {
            cj.push_str(r);
            cj.push('\n');
        }
    }
    fs::write(args.out.join("computed_jumps.csv"), cj)?;
    Ok(())
}
