//! Tooling for statically recompiling the 32-bit ARM `main` executable.
//!
//! Everything here reads files exported from Ghidra (see the `image` folder of
//! the Ghidra project). No game data lives in this repository.

pub mod functions;
pub mod image;
pub mod lift;
pub mod plt;

/// Parses numbers written like `0x60000000` or plain decimal.
pub fn parse_num(s: &str) -> anyhow::Result<u32> {
    let s = s.trim();
    if let Some(hex) = s.strip_prefix("0x") {
        Ok(u32::from_str_radix(hex, 16)?)
    } else {
        Ok(s.parse()?)
    }
}
