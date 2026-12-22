//! Calls into other modules go through 12-byte PLT stubs:
//!
//! ```text
//! add ip, pc, #a      ; e28fc___
//! add ip, ip, #b      ; e28cc___
//! ldr pc, [ip, #c]!   ; e5bcf___
//! ```
//!
//! The `ldr` reads a GOT slot, and the loader's relocation table says which
//! imported symbol belongs to that slot.

use crate::image::Image;
use anyhow::{Context, Result};
use std::collections::HashMap;
use std::path::Path;

#[derive(Debug, Clone)]
pub struct PltStub {
    pub addr: u32,
    pub got_slot: u32,
    /// The imported symbol's name, if the relocation table knows this slot.
    pub import: Option<String>,
}

const JUMP_SLOT: &str = "22";

/// GOT slot address -> imported symbol name (the `JUMP_SLOT` relocations).
pub fn load_got_names(dir: &Path) -> Result<HashMap<u32, String>> {
    let mut rdr = csv::Reader::from_path(dir.join("image").join("relocations.csv"))
        .context("relocations.csv")?;
    let mut map = HashMap::new();
    for rec in rdr.records() {
        let r = rec?;
        if &r[1] == JUMP_SLOT {
            map.insert(crate::parse_num(&r[0])?, r[3].to_string());
        }
    }
    Ok(map)
}

/// ARM "modified immediate": an 8-bit value rotated right by twice a 4-bit field.
fn arm_imm(word: u32) -> u32 {
    (word & 0xff).rotate_right(((word >> 8) & 0xf) * 2)
}

pub fn find_stubs(img: &Image, got: &HashMap<u32, String>) -> Vec<PltStub> {
    let mut out = Vec::new();
    let mut addr = img.text_start;
    while addr + 11 <= img.text_end {
        if let (Some(w0), Some(w1), Some(w2)) = (
            img.read_u32(addr),
            img.read_u32(addr + 4),
            img.read_u32(addr + 8),
        ) {
            if w0 & 0xffff_f000 == 0xe28f_c000
                && w1 & 0xffff_f000 == 0xe28c_c000
                && w2 & 0xffff_f000 == 0xe5bc_f000
            {
                let ip = (addr + 8)
                    .wrapping_add(arm_imm(w0))
                    .wrapping_add(arm_imm(w1))
                    .wrapping_add(w2 & 0xfff);
                out.push(PltStub {
                    addr,
                    got_slot: ip,
                    import: got.get(&ip).cloned(),
                });
            }
        }
        addr += 4;
    }
    out
}
