//! The loaded, relocated program: one flat byte image plus its segment table.

use crate::parse_num;
use anyhow::{bail, Context, Result};
use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::fs;
use std::path::Path;

#[derive(Debug, Clone)]
pub struct Segment {
    pub name: String,
    pub start: u32,
    /// Last address in the segment (inclusive).
    pub end: u32,
    pub len: u32,
    pub offset: u32,
    pub read: bool,
    pub write: bool,
    pub execute: bool,
    pub initialized: bool,
}

pub struct Image {
    pub base: u32,
    pub bytes: Vec<u8>,
    pub segments: Vec<Segment>,
    pub text_start: u32,
    /// Last address of `.text` (inclusive).
    pub text_end: u32,
    pub sha256: String,
}

impl Image {
    /// `dir` is the Ghidra project folder that contains the `image` folder.
    pub fn load(dir: &Path) -> Result<Image> {
        let img_dir = dir.join("image");

        let info_text = fs::read_to_string(img_dir.join("info.txt")).context("reading info.txt")?;
        let info: HashMap<&str, &str> = info_text
            .lines()
            .filter_map(|l| l.split_once('='))
            .collect();
        let get = |k: &str| -> Result<&str> {
            info.get(k).copied().with_context(|| format!("info.txt has no {k}"))
        };

        let bytes = fs::read(img_dir.join("main_image.bin")).context("reading main_image.bin")?;
        let sha256 = format!("{:x}", Sha256::digest(&bytes));
        if sha256 != get("image_sha256")? {
            bail!("main_image.bin does not match the checksum in info.txt");
        }
        let base = parse_num(get("image_base")?)?;
        if bytes.len() as u64 != get("image_size")?.parse::<u64>()? {
            bail!("main_image.bin has the wrong size");
        }

        let mut rdr = csv::Reader::from_path(img_dir.join("segments.csv")).context("segments.csv")?;
        let mut segments = Vec::new();
        for rec in rdr.records() {
            let r = rec?;
            let flag = |i: usize| r.get(i) == Some("1");
            segments.push(Segment {
                name: r[0].to_string(),
                start: parse_num(&r[1])?,
                end: parse_num(&r[2])?,
                len: r[3].parse()?,
                offset: r[4].parse()?,
                read: flag(5),
                write: flag(6),
                execute: flag(7),
                initialized: flag(8),
            });
        }

        Ok(Image {
            base,
            bytes,
            segments,
            text_start: parse_num(get("text_start")?)?,
            text_end: parse_num(get("text_end")?)?,
            sha256,
        })
    }

    fn offset(&self, addr: u32) -> Option<usize> {
        let off = addr.checked_sub(self.base)? as usize;
        (off < self.bytes.len()).then_some(off)
    }

    /// `len` bytes starting at guest address `addr`, if they are all inside the image.
    pub fn slice(&self, addr: u32, len: u32) -> Option<&[u8]> {
        let off = self.offset(addr)?;
        self.bytes.get(off..off.checked_add(len as usize)?)
    }

    pub fn read_u32(&self, addr: u32) -> Option<u32> {
        let b = self.slice(addr, 4)?;
        Some(u32::from_le_bytes(b.try_into().ok()?))
    }

    pub fn in_text(&self, addr: u32) -> bool {
        addr >= self.text_start && addr <= self.text_end
    }

    pub fn segment_of(&self, addr: u32) -> Option<&Segment> {
        self.segments.iter().find(|s| addr >= s.start && addr <= s.end)
    }
}
