//! Function boundaries exported from Ghidra (`functions.csv`, `function_ranges.csv`).

use crate::{image::Image, parse_num};
use anyhow::{bail, Context, Result};
use std::collections::HashMap;
use std::path::Path;

#[derive(Debug, Clone)]
pub struct Function {
    pub start: u32,
    /// Total bytes covered (all ranges together).
    pub size: u32,
    pub name: String,
    /// Ghidra marked it a thunk (a stub that only jumps somewhere else).
    pub thunk: bool,
    /// `(first, last)` address pairs, both inclusive. A function that has data
    /// such as constant pools in the middle has more than one range.
    pub ranges: Vec<(u32, u32)>,
}

/// Loads every function that lives in `.text`. Ghidra also lists one-byte
/// placeholders for imports (in the fake EXTERNAL block); those are left out.
pub fn load(dir: &Path, img: &Image) -> Result<Vec<Function>> {
    // function start -> its ranges, for functions split into several pieces
    let mut split: HashMap<u32, Vec<(u32, u32)>> = HashMap::new();
    let ranges_path = dir.join("function_ranges.csv");
    if ranges_path.exists() {
        let mut rdr = csv::Reader::from_path(&ranges_path).context("function_ranges.csv")?;
        for rec in rdr.records() {
            let r = rec?;
            split
                .entry(parse_num(&r[0])?)
                .or_default()
                .push((parse_num(&r[1])?, parse_num(&r[2])?));
        }
    }

    let mut rdr = csv::Reader::from_path(dir.join("functions.csv")).context("functions.csv")?;
    let mut out = Vec::new();
    for rec in rdr.records() {
        let r = rec?;
        let start = parse_num(&r[0])?;
        if !img.in_text(start) {
            continue;
        }
        let size: u32 = r[1].parse()?;
        let n_ranges: usize = r[5].parse()?;
        let ranges = if n_ranges <= 1 {
            vec![(start, start + size - 1)]
        } else {
            match split.remove(&start) {
                Some(mut v) => {
                    v.sort();
                    v
                }
                None => bail!("function 0x{start:08x} is split but function_ranges.csv has no entry"),
            }
        };
        out.push(Function {
            start,
            size,
            name: r[2].to_string(),
            thunk: &r[4] == "1",
            ranges,
        });
    }
    out.sort_by_key(|f| f.start);
    Ok(out)
}
