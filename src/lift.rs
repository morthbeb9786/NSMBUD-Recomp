//! ARM (A32) instruction translator: one 32-bit word in, C++ statements out.
//!
//! The generated code keeps r0..r12, sp, lr and the NZCV flags in local variables of
//! each function (see `DECL_REGS` in runtime/recomp.h). Registers are written back to
//! the shared `Ctx` around calls and returns. Every instruction is decoded from its
//! raw bits here, not from a disassembler's text, so flag and shifter details are exact.

use std::collections::BTreeSet;

pub trait Env {
    /// `a` is an address inside the function being lifted.
    fn in_func(&self, a: u32) -> bool;
    /// `a` is the first address of a function we are lifting.
    fn is_func(&self, a: u32) -> bool;
    /// The word at `a` if it sits in memory that never changes (code, constants).
    fn const_word(&self, a: u32) -> Option<u32>;
}

#[derive(Default, Debug, Clone)]
pub struct Lifted {
    pub lines: Vec<String>,
    /// Set when the instruction could not be translated (a short tag).
    pub unimpl: Option<String>,
    /// Branch targets inside this function that the generated code jumps to.
    pub labels: Vec<u32>,
    /// Places a computed jump (switch table) may land, inside this function.
    pub jump_targets: Vec<u32>,
    /// Functions called directly.
    pub callees: Vec<u32>,
    /// direct branch/call targets that are not known function starts (the caller adds them as functions)
    pub ext_targets: Vec<u32>,
    /// Control never continues to the next instruction.
    pub ends_flow: bool,
    /// A computed jump whose destinations we could not find.
    pub computed_jump: bool,
    /// Instruction is a call (direct or indirect).
    pub is_call: bool,
}

type Res = Result<(), String>;

const NAMES: [&str; 16] = [
    "r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "sp", "lr", "pc",
];

macro_rules! p {
    ($l:expr, $($a:tt)*) => { $l.lines.push(format!($($a)*)) };
}

/// Register as a read operand. `pc` reads as the address of the instruction plus `ahead`.
fn src(i: u32, addr: u32, ahead: u32) -> String {
    if i == 15 {
        format!("0x{:x}u", addr.wrapping_add(ahead))
    } else {
        NAMES[i as usize].to_string()
    }
}

fn cond_expr(cc: u32) -> Option<&'static str> {
    Some(match cc {
        0 => "Z",
        1 => "!Z",
        2 => "C",
        3 => "!C",
        4 => "N",
        5 => "!N",
        6 => "V",
        7 => "!V",
        8 => "(C && !Z)",
        9 => "(!C || Z)",
        10 => "(N == V)",
        11 => "(N != V)",
        12 => "(!Z && (N == V))",
        13 => "(Z || (N != V))",
        _ => return None,
    })
}

fn guard(cc: u32, body: Vec<String>) -> Vec<String> {
    let Some(cond) = cond_expr(cc) else { return body };
    let mut out = Vec::with_capacity(body.len() + 2);
    out.push(format!("if ({cond}) {{"));
    for l in body {
        out.push(format!("  {l}"));
    }
    out.push("}".to_string());
    out
}

fn mentions_pc(line: &str) -> bool {
    let b = line.as_bytes();
    let mut i = 0;
    while i + 1 < b.len() {
        if b[i] == b'p' && b[i + 1] == b'c' {
            let before = i == 0 || !(b[i - 1].is_ascii_alphanumeric() || b[i - 1] == b'_');
            let after = i + 2 >= b.len() || !(b[i + 2].is_ascii_alphanumeric() || b[i + 2] == b'_');
            if before && after {
                return true;
            }
        }
        i += 1;
    }
    false
}

pub fn lift(addr: u32, w: u32, env: &dyn Env) -> Lifted {
    let cc = w >> 28;
    let mut l = Lifted::default();
    let mut res = if cc == 15 { lift_uncond(addr, w, &mut l) } else { lift_inner(addr, w, env, &mut l) };
    // An instruction that uses pc in a way the translator does not model (the code generated would name
    // a variable that does not exist): treat it as untranslated instead of emitting broken C++.
    if res.is_ok() && l.lines.iter().any(|line| mentions_pc(line)) {
        res = Err("pc-operand".to_string());
    }
    match res {
        Ok(()) => {
            if cc != 14 && cc != 15 {
                l.ends_flow = false;
                l.lines = guard(cc, std::mem::take(&mut l.lines));
            }
        }
        Err(e) => {
            l.labels.clear();
            l.callees.clear();
            l.jump_targets.clear();
            l.computed_jump = false;
            l.is_call = false;
            l.ends_flow = false;
            let body = vec![format!(
                "SAVE_REGS(); recomp_unimpl(0x{addr:08x}, \"@@TEXT@@\");"
            )];
            l.lines = if cc == 15 { body } else { guard(cc, body) };
            l.unimpl = Some(e);
        }
    }
    l
}

fn lift_uncond(addr: u32, w: u32, l: &mut Lifted) -> Res {
    let _ = addr;
    // barriers, clrex, preload hints
    if w & 0xffff_fff0 == 0xf57f_f050 || w & 0xffff_fff0 == 0xf57f_f040 {
        p!(l, "DMB();");
        return Ok(());
    }
    if w & 0xffff_fff0 == 0xf57f_f060 {
        return Ok(()); // isb
    }
    if w == 0xf57f_f01f {
        p!(l, "c->excl_addr = 0xffffffffu;");
        return Ok(());
    }
    if w & 0xfd70_f000 == 0xf550_f000 || w & 0xfd70_f010 == 0xf750_f000 || w & 0xff70_f000 == 0xf450_f000 {
        return Ok(()); // pld / pldw / pli
    }
    if w & 0xfe00_0000 == 0xfa00_0000 {
        return Err("blx-imm".into());
    }
    if let Some(r) = vfp_v8(w, l) {
        return r;
    }
    if w & 0xfe00_0000 == 0xf200_0000 || w & 0xff00_0000 == 0xf400_0000 {
        return neon(w, l);
    }
    Err("uncond".into())
}

/// ARMv8 floating-point additions that live in the unconditional space.
fn vfp_v8(w: u32, l: &mut Lifted) -> Option<Res> {
    let sz = (w >> 8) & 1 == 1;
    let (d, n, m) = vregs(w, sz);
    let (gn, gm) = (fget(sz, n), fget(sz, m));
    if w & 0xff80_0e50 == 0xfe00_0a00 {
        // vsel: Vd = cond ? Vn : Vm
        let cond = ["Z", "V", "(N == V)", "(!Z && (N == V))"][((w >> 20) & 3) as usize];
        if sz {
            p!(l, "c->v.d[{d}] = {cond} ? c->v.d[{n}] : c->v.d[{m}];");
        } else {
            p!(l, "c->v.s[{d}] = {cond} ? c->v.s[{n}] : c->v.s[{m}];");
        }
        return Some(Ok(()));
    }
    if w & 0xffb0_0e10 == 0xfe80_0a00 {
        let f = if (w >> 6) & 1 == 1 { "std::fmin" } else { "std::fmax" };
        p!(l, "{}", fset(sz, d, &format!("{f}({gn}, {gm})")));
        return Some(Ok(()));
    }
    if w & 0xffbc_0e50 == 0xfeb8_0a40 {
        let f = ["std::round", "std::nearbyint", "std::ceil", "std::floor"][((w >> 16) & 3) as usize];
        p!(l, "{}", fset(sz, d, &format!("{f}({gm})")));
        return Some(Ok(()));
    }
    if w & 0xffbc_0e50 == 0xfebc_0a40 {
        let f = ["std::round", "std::nearbyint", "std::ceil", "std::floor"][((w >> 16) & 3) as usize];
        let sd = (((w >> 12) & 0xf) << 1) | ((w >> 22) & 1);
        let conv = if (w >> 7) & 1 == 1 { "f2s32" } else { "f2u32" };
        p!(l, "c->v.s[{sd}] = {conv}({f}((double){gm}), 0);");
        return Some(Ok(()));
    }
    None
}

fn neon_expand_imm(op: u32, cmode: u32, imm8: u32) -> Option<u64> {
    let i = imm8 as u64;
    let rep = |v: u64| (v << 32) | v;
    let v = match cmode >> 1 {
        0 => rep(i),
        1 => rep(i << 8),
        2 => rep(i << 16),
        3 => rep(i << 24),
        4 => (i << 48) | (i << 32) | (i << 16) | i,
        5 => ((i << 8) << 48) | ((i << 8) << 32) | ((i << 8) << 16) | (i << 8),
        6 => {
            if cmode & 1 == 0 { rep((i << 8) | 0xff) } else { rep((i << 16) | 0xffff) }
        }
        _ => {
            if cmode == 14 {
                if op == 0 {
                    let b = i;
                    return Some(b * 0x0101_0101_0101_0101);
                }
                let mut v = 0u64;
                for k in 0..8 {
                    if (imm8 >> k) & 1 == 1 {
                        v |= 0xffu64 << (8 * k);
                    }
                }
                return Some(v);
            }
            if op == 1 {
                return None;
            }
            let sign = (imm8 >> 7) & 1;
            let b6 = (imm8 >> 6) & 1;
            let exp = ((b6 ^ 1) << 7) | (if b6 == 1 { 0x1f } else { 0 } << 2) | ((imm8 >> 4) & 3);
            let bits = (sign << 31) | (exp << 23) | ((imm8 & 0xf) << 19);
            return Some(rep(bits as u64));
        }
    };
    Some(if op == 1 { !v } else { v })
}

/// Advanced SIMD: the subset of loads, stores and float/bitwise operations the game uses.
fn neon(w: u32, l: &mut Lifted) -> Res {
    let (db, vd) = ((w >> 22) & 1, (w >> 12) & 0xf);
    let (nb, vn) = ((w >> 7) & 1, (w >> 16) & 0xf);
    let (mb, vm) = ((w >> 5) & 1, w & 0xf);
    let (d, n, m) = ((db << 4) | vd, (nb << 4) | vn, (mb << 4) | vm);
    let q = (w >> 6) & 1 == 1;
    let lanes = if q { 4 } else { 2 };

    // ---- element and structure loads/stores
    if w & 0xff00_0000 == 0xf400_0000 {
        let rn = (w >> 16) & 0xf;
        let rm = w & 0xf;
        if rn == 15 {
            return Err("neon-pc".into());
        }
        let load = (w >> 21) & 1 == 1;
        let rnn = NAMES[rn as usize];
        let wb = |bytes: u32| -> Option<String> {
            match rm {
                15 => None,
                13 => Some(format!("{rnn} = {rnn} + {bytes};")),
                _ => Some(format!("{rnn} = {rnn} + {};", NAMES[rm as usize])),
            }
        };
        let d = (((w >> 22) & 1) << 4) | ((w >> 12) & 0xf);
        if (w >> 23) & 1 == 0 {
            if (w >> 20) & 1 != 0 {
                return Err("neon-ldst".into());
            }
            let regs = match (w >> 8) & 0xf {
                7 => 1,
                10 => 2,
                6 => 3,
                2 => 4,
                _ => return Err("neon-ldst".into()),
            };
            if d + regs > 32 {
                return Err("neon-ldst".into());
            }
            p!(l, "{{ uint32_t ea = {rnn};");
            for i in 0..regs {
                if load {
                    p!(l, "  c->v.d[{}] = RD64(ea + {});", d + i, 8 * i);
                } else {
                    p!(l, "  WR64(ea + {}, c->v.d[{}]);", 8 * i, d + i);
                }
            }
            if let Some(x) = wb(8 * regs) {
                p!(l, "  {x}");
            }
            p!(l, "}}");
            return Ok(());
        }
        // single element
        let size = (w >> 10) & 3;
        if size == 3 {
            // vld1 to all lanes
            if !load || (w >> 8) & 3 != 0 || (w >> 6) & 3 == 3 {
                return Err("neon-ldst".into());
            }
            let sz = (w >> 6) & 3;
            let eb = 1 << sz;
            let two = (w >> 5) & 1;
            p!(l, "{{ uint32_t ea = {rnn}; neon_ld_all(c, {d}, {eb}, {two}, ea);");
            if let Some(x) = wb(eb) {
                p!(l, "  {x}");
            }
            p!(l, "}}");
            return Ok(());
        }
        if (w >> 8) & 3 != 0 || size == 3 {
            return Err("neon-ldst".into());
        }
        let (eb, lane) = match size {
            0 => (1u32, (w >> 5) & 7),
            1 => (2, (w >> 6) & 3),
            _ => (4, (w >> 7) & 1),
        };
        let f = if load { "neon_ld_lane" } else { "neon_st_lane" };
        p!(l, "{{ uint32_t ea = {rnn}; {f}(c, {d}, {eb}, {lane}, ea);");
        if let Some(x) = wb(eb) {
            p!(l, "  {x}");
        }
        p!(l, "}}");
        return Ok(());
    }

    // ---- data processing
    let u = (w >> 24) & 1;
    let opc = (w >> 8) & 0xf;
    let op4 = (w >> 4) & 1;
    let b21 = (w >> 21) & 1;
    let b20 = (w >> 20) & 1;
    if (w >> 23) & 1 == 0 {
        // three registers of the same length
        let fop = match (u, opc, op4, b20) {
            (0, 0b1101, 0, 0) => Some(if b21 == 0 { "NV_ADD" } else { "NV_SUB" }),
            (1, 0b1101, 1, 0) if b21 == 0 => Some("NV_MUL"),
            (0, 0b1101, 1, 0) => Some(if b21 == 0 { "NV_MLA" } else { "NV_MLS" }),
            (0, 0b1111, 0, 0) => Some(if b21 == 0 { "NV_MAX" } else { "NV_MIN" }),
            (0, 0b1111, 1, 0) => Some(if b21 == 0 { "NV_RECPS" } else { "NV_RSQRTS" }),
            (0, 0b1110, 0, 0) if b21 == 0 => Some("NV_CEQ"),
            (1, 0b1110, 0, 0) => Some(if b21 == 0 { "NV_CGE" } else { "NV_CGT" }),
            _ => None,
        };
        if let Some(op) = fop {
            p!(l, "neon_f32_3(c, {op}, {d}, {n}, {m}, {lanes});");
            return Ok(());
        }
        if u == 1 && opc == 0b1101 && op4 == 0 && b21 == 0 && b20 == 0 && !q {
            p!(l, "neon_f32_padd(c, {d}, {n}, {m});");
            return Ok(());
        }
        if opc == 1 && op4 == 1 {
            let op = match (u, (w >> 20) & 3) {
                (0, 0) => "NL_AND",
                (0, 1) => "NL_BIC",
                (0, 2) => "NL_ORR",
                (0, _) => "NL_ORN",
                (_, 0) => "NL_EOR",
                (_, 1) => "NL_BSL",
                (_, 2) => "NL_BIT",
                _ => "NL_BIF",
            };
            p!(l, "neon_logic(c, {op}, {d}, {n}, {m}, {});", if q { 2 } else { 1 });
            return Ok(());
        }
        return Err("neon".into());
    }
    // bit 23 set
    if op4 == 1 {
        if (w >> 19) & 7 == 0 && (w >> 7) & 1 == 0 {
            // one register and a modified immediate
            let imm8 = (u << 7) | (((w >> 16) & 7) << 4) | (w & 0xf);
            let cmode = (w >> 8) & 0xf;
            let op = (w >> 5) & 1;
            if cmode & 1 == 1 && cmode < 12 {
                return Err("neon-vorr-imm".into());
            }
            let Some(v) = neon_expand_imm(op, cmode, imm8) else { return Err("neon".into()) };
            p!(l, "neon_imm(c, {d}, 0x{v:x}ull, {});", if q { 1 } else { 0 });
            return Ok(());
        }
        if u == 0 && opc == 0b0101 {
            // vshl by immediate
            let l7 = (w >> 7) & 1;
            let imm6 = (w >> 16) & 0x3f;
            let (esize, sh) = if l7 == 1 {
                (64, imm6)
            } else if imm6 >= 32 {
                (32, imm6 - 32)
            } else if imm6 >= 16 {
                (16, imm6 - 16)
            } else if imm6 >= 8 {
                (8, imm6 - 8)
            } else {
                return Err("neon".into());
            };
            p!(l, "neon_shl(c, {esize}, {d}, {m}, {sh}, {});", if q { 1 } else { 0 });
            return Ok(());
        }
        return Err("neon".into());
    }
    // bit 23 set, bit 4 clear
    if w & 0xffb0_0010 == 0xf2b0_0000 {
        let imm4 = (w >> 8) & 0xf;
        if !q && imm4 > 7 {
            return Err("neon".into());
        }
        p!(l, "neon_ext(c, {d}, {n}, {m}, {imm4}, {});", if q { 1 } else { 0 });
        return Ok(());
    }
    // by scalar: 1111 001 Q 1 D size Vn Vd 0 op 0 F N 1 M 0 Vm
    if w & 0xfe80_0050 == 0xf280_0040 && (w >> 20) & 3 == 2 && (w >> 8) & 1 == 1 {
        let qq = (w >> 24) & 1 == 1;
        let op = match (w >> 8) & 0xf {
            0b0001 => "NV_MLA",
            0b0101 => "NV_MLS",
            0b1001 => "NV_MUL",
            _ => return Err("neon".into()),
        };
        let vmreg = w & 0xf;
        let lane = (w >> 5) & 1;
        p!(l, "neon_f32_scalar(c, {op}, {d}, {n}, {vmreg}, {lane}, {});", if qq { 4 } else { 2 });
        return Ok(());
    }
    if w & 0xffb0_0c10 == 0xf3b0_0800 {
        let len = (w >> 8) & 3;
        let ext = (w >> 6) & 1;
        p!(l, "neon_tbl(c, {d}, {n}, {len}, {m}, {ext});");
        return Ok(());
    }
    if w & 0xffb0_0f90 == 0xf3b0_0c00 && (w >> 16) & 7 == 4 {
        // vdup.32 Dd/Qd, Dm[x]
        let lane = (w >> 19) & 1;
        let vmreg = w & 0xf | (mb << 4);
        p!(l, "neon_dup32(c, {d}, {vmreg}, {lane}, {});", if q { 1 } else { 0 });
        return Ok(());
    }
    if w & 0xffb0_0810 == 0xf3b0_0000 {
        // two registers, miscellaneous
        let size = (w >> 18) & 3;
        let op1 = (w >> 16) & 3;
        let op2 = (w >> 7) & 0x1f;
        let qi = if q { 1 } else { 0 };
        if op1 == 0 && op2 <= 2 && size < 3 && (op2 == 0 || (op2 == 1 && size < 2) || (op2 == 2 && size == 0)) {
            // vrev64 / vrev32 / vrev16: reverse the elements inside each 64, 32 or 16 bit group
            p!(l, "neon_rev(c, {d}, {m}, {qi}, {size}, {op2});");
            return Ok(());
        }
        if size == 2 {
            match (op1, op2) {
                (2, 1) => {
                    p!(l, "neon_trn32(c, {d}, {m}, {qi});");
                    return Ok(());
                }
                (2, 2) => {
                    p!(l, "neon_uzp32(c, {d}, {m}, {qi});");
                    return Ok(());
                }
                (2, 3) => {
                    p!(l, "neon_zip32(c, {d}, {m}, {qi});");
                    return Ok(());
                }
                (3, 0b01010) => {
                    p!(l, "neon_f32_2(c, NU_RECPE, {d}, {m}, {lanes});");
                    return Ok(());
                }
                (3, 0b01011) => {
                    p!(l, "neon_f32_2(c, NU_RSQRTE, {d}, {m}, {lanes});");
                    return Ok(());
                }
                (3, 0b01100) | (3, 0b01101) | (3, 0b01110) | (3, 0b01111) => {
                    let k = ["NU_CVT_F_S", "NU_CVT_F_U", "NU_CVT_S_F", "NU_CVT_U_F"][(op2 & 3) as usize];
                    p!(l, "neon_f32_2(c, {k}, {d}, {m}, {lanes});");
                    return Ok(());
                }
                (1, x) if x & 0b10000 == 0 && (x >> 3) & 1 == 1 => {
                    // float compare with zero, vabs, vneg: bit 10 (x bit 3) selects float
                    let k = match x & 7 {
                        0 => "NU_CGT0",
                        1 => "NU_CGE0",
                        2 => "NU_CEQ0",
                        3 => "NU_CLE0",
                        4 => "NU_CLT0",
                        6 => "NU_ABS",
                        7 => "NU_NEG",
                        _ => return Err("neon".into()),
                    };
                    p!(l, "neon_f32_2(c, {k}, {d}, {m}, {lanes});");
                    return Ok(());
                }
                _ => {}
            }
        }
    }
    Err("neon".into())
}

fn lift_inner(addr: u32, w: u32, env: &dyn Env, l: &mut Lifted) -> Res {
    match (w >> 25) & 7 {
        0b000 => {
            if w & 0x90 == 0x90 {
                if w & 0x60 == 0 {
                    mul_sync(addr, w, l)
                } else {
                    extra_ldst(addr, w, l)
                }
            } else if (w >> 23) & 3 == 2 && (w >> 20) & 1 == 0 {
                misc(addr, w, l)
            } else {
                data_proc(addr, w, env, l)
            }
        }
        0b001 => {
            if (w >> 23) & 3 == 2 && (w >> 20) & 1 == 0 {
                misc_imm(addr, w, l)
            } else {
                data_proc(addr, w, env, l)
            }
        }
        0b010 => ldst(addr, w, env, l),
        0b011 => {
            if w & 0x10 == 0 {
                ldst(addr, w, env, l)
            } else {
                media(addr, w, l)
            }
        }
        0b100 => block(addr, w, l),
        0b101 => branch(addr, w, env, l),
        0b110 => vfp_ldst(addr, w, env, l),
        _ => {
            if w & 0x0100_0000 != 0 {
                p!(l, "SAVE_REGS(); recomp_svc(c, 0x{:x}u); LOAD_REGS();", w & 0x00ff_ffff);
                l.is_call = true;
                Ok(())
            } else {
                vfp_dp(addr, w, l)
            }
        }
    }
}

// ------------------------------------------------------------------ control flow

fn do_return(l: &mut Lifted) {
    p!(l, "SAVE_REGS(); return;");
    l.ends_flow = true;
}

/// Call a guest address held in C++ expression `target` (direct if it is a known function).
fn call_target(l: &mut Lifted, target: u32, env: &dyn Env, link: bool, addr: u32) {
    let call = if env.is_func(target) {
        l.callees.push(target);
        format!("f_{target:08x}(c);")
    } else {
        l.ext_targets.push(target);
        format!("call_guest(c, 0x{target:08x}u);")
    };
    if link {
        p!(l, "lr = 0x{:x}u; SAVE_REGS(); {} LOAD_REGS();", addr.wrapping_add(4), call);
        l.is_call = true;
    } else {
        p!(l, "SAVE_REGS(); {} return;", call);
        l.ends_flow = true;
    }
}

fn branch(addr: u32, w: u32, env: &dyn Env, l: &mut Lifted) -> Res {
    let off = ((((w & 0x00ff_ffff) << 8) as i32) >> 6) as u32;
    let target = addr.wrapping_add(8).wrapping_add(off);
    let link = (w >> 24) & 1 == 1;
    if link {
        call_target(l, target, env, true, addr);
    } else if env.in_func(target) {
        p!(l, "goto L_{target:08x};");
        l.labels.push(target);
        l.ends_flow = true;
    } else {
        call_target(l, target, env, false, addr);
    }
    Ok(())
}

/// Table of absolute code addresses placed right after `ldr pc, [pc, rX, lsl #2]`.
fn table_of_addresses(addr: u32, env: &dyn Env) -> Vec<u32> {
    let mut v = Vec::new();
    let mut a = addr.wrapping_add(8);
    while let Some(x) = env.const_word(a) {
        if x & 3 == 0 && env.in_func(x) && v.len() < 4096 {
            v.push(x);
            a += 4;
        } else {
            break;
        }
    }
    v
}

/// Run of `b` instructions placed after `add pc, pc, rX, lsl #2`.
fn table_of_branches(addr: u32, env: &dyn Env) -> Vec<u32> {
    let mut v = Vec::new();
    let mut a = addr.wrapping_add(8);
    while let Some(x) = env.const_word(a) {
        if x >> 24 == 0xea && v.len() < 4096 {
            let off = ((((x & 0x00ff_ffff) << 8) as i32) >> 6) as u32;
            let t = a.wrapping_add(8).wrapping_add(off);
            if !env.in_func(t) {
                break;
            }
            v.push(t);
            a += 4;
        } else {
            break;
        }
    }
    v
}

/// `add pc, rA, rB` where one register was set by an earlier `add rX, pc, #imm`: the compiler's
/// switch table of offsets starts at that address and each entry is added to it.
fn table_by_offsets(addr: u32, regs: [u32; 2], env: &dyn Env) -> Vec<u32> {
    for &base_reg in &regs {
        for k in 1..=8u32 {
            let ia = addr.wrapping_sub(4 * k);
            let Some(iw) = env.const_word(ia) else { break };
            let is_add = iw & 0x0fff_0000 == 0x028f_0000;
            let is_sub = iw & 0x0fff_0000 == 0x024f_0000;
            if (is_add || is_sub) && (iw >> 12) & 0xf == base_reg && iw >> 28 == 0xe {
                let imm = (iw & 0xff).rotate_right(((iw >> 8) & 0xf) * 2);
                let pc = ia.wrapping_add(8);
                let base = if is_add { pc.wrapping_add(imm) } else { pc.wrapping_sub(imm) };
                let mut v = Vec::new();
                let mut a = base;
                while let Some(off) = env.const_word(a) {
                    let t = base.wrapping_add(off);
                    if t & 3 == 0 && env.in_func(t) && v.len() < 4096 {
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

/// Jump to the address in C++ variable `t`. `table` holds the places it may land inside
/// this function, if a switch table was found.
fn computed_jump(l: &mut Lifted, addr: u32, table: Vec<u32>) {
    if table.is_empty() {
        p!(l, "SAVE_REGS(); call_guest(c, t & ~1u); return;");
        l.computed_jump = true;
    } else {
        let set: BTreeSet<u32> = table.into_iter().collect();
        p!(l, "switch (t) {{");
        for a in &set {
            p!(l, "  case 0x{a:08x}u: goto L_{a:08x};");
            l.labels.push(*a);
            l.jump_targets.push(*a);
        }
        p!(l, "  default: SAVE_REGS(); recomp_bad_jump(0x{addr:08x}u, t);");
        p!(l, "}}");
    }
    l.ends_flow = true;
}

// ------------------------------------------------------------------ data processing

fn shifted_plain(rm: &str, ty: u32, imm5: u32) -> String {
    match ty {
        0 => {
            if imm5 == 0 {
                rm.to_string()
            } else {
                format!("({rm} << {imm5})")
            }
        }
        1 => {
            let n = if imm5 == 0 { 32 } else { imm5 };
            if n == 32 {
                "0u".to_string()
            } else {
                format!("({rm} >> {n})")
            }
        }
        2 => {
            let n = if imm5 == 0 { 32 } else { imm5 };
            let n = if n == 32 { 31 } else { n };
            format!("((uint32_t)((int32_t){rm} >> {n}))")
        }
        _ => {
            if imm5 == 0 {
                format!("(((uint32_t)C << 31) | ({rm} >> 1))")
            } else {
                format!("ror32({rm}, {imm5})")
            }
        }
    }
}

fn data_proc(addr: u32, w: u32, _env: &dyn Env, l: &mut Lifted) -> Res {
    let op = (w >> 21) & 0xf;
    let s = (w >> 20) & 1 == 1;
    let rn = (w >> 16) & 0xf;
    let rd = (w >> 12) & 0xf;
    let imm = (w >> 25) & 1 == 1;
    let logical = matches!(op, 0 | 1 | 8 | 9 | 12 | 13 | 14 | 15);
    let test = (8..=11).contains(&op);
    let need_c = s && logical;

    let mut body: Vec<String> = Vec::new();
    let mut carry: Option<String> = None; // value to store in C for a flag-setting logical op
    let mut plain_mov_lr = false;
    if imm {
        let imm8 = w & 0xff;
        let rot = ((w >> 8) & 0xf) * 2;
        let val = imm8.rotate_right(rot);
        body.push(format!("uint32_t b = 0x{val:x}u;"));
        if rot != 0 {
            carry = Some(if val >> 31 == 1 { "true" } else { "false" }.to_string());
        }
    } else {
        let rm = w & 0xf;
        let ty = (w >> 5) & 3;
        if (w >> 4) & 1 == 0 {
            let imm5 = (w >> 7) & 0x1f;
            let rme = src(rm, addr, 8);
            if need_c && !(ty == 0 && imm5 == 0) {
                body.push("bool sc = C;".into());
                let e = match ty {
                    0 => format!("lsl_c({rme}, {imm5}, C, &sc)"),
                    1 => format!("lsr_c({rme}, {}, C, &sc)", if imm5 == 0 { 32 } else { imm5 }),
                    2 => format!("asr_c({rme}, {}, C, &sc)", if imm5 == 0 { 32 } else { imm5 }),
                    _ => {
                        if imm5 == 0 {
                            format!("rrx_c({rme}, C, &sc)")
                        } else {
                            format!("ror_c({rme}, {imm5}, C, &sc)")
                        }
                    }
                };
                body.push(format!("uint32_t b = {e};"));
                carry = Some("sc".into());
            } else {
                body.push(format!("uint32_t b = {};", shifted_plain(&rme, ty, imm5)));
            }
            plain_mov_lr = op == 13 && rm == 14 && ty == 0 && imm5 == 0;
        } else {
            let rs = (w >> 8) & 0xf;
            let rme = src(rm, addr, 12);
            let rse = src(rs, addr, 12);
            body.push("bool sc = C;".into());
            let f = ["lsl_c", "lsr_c", "asr_c", "ror_c"][ty as usize];
            body.push(format!("uint32_t b = {f}({rme}, {rse} & 0xffu, C, &sc);"));
            carry = Some("sc".into());
        }
    }
    if op != 13 && op != 15 {
        body.push(format!("uint32_t a = {};", src(rn, addr, 8)));
    }

    let t_expr = match (op, s) {
        (0, _) | (8, _) => "a & b".to_string(),
        (1, _) | (9, _) => "a ^ b".to_string(),
        (12, _) => "a | b".to_string(),
        (14, _) => "a & ~b".to_string(),
        (13, _) => "b".to_string(),
        (15, _) => "~b".to_string(),
        (2, false) => "a - b".to_string(),
        (3, false) => "b - a".to_string(),
        (4, false) => "a + b".to_string(),
        (5, false) => "a + b + (uint32_t)C".to_string(),
        (6, false) => "a + ~b + (uint32_t)C".to_string(),
        (7, false) => "b + ~a + (uint32_t)C".to_string(),
        (2, true) | (10, _) => "add_nzcv(a, ~b, 1, N, Z, C, V)".to_string(),
        (3, true) => "add_nzcv(b, ~a, 1, N, Z, C, V)".to_string(),
        (4, true) | (11, _) => "add_nzcv(a, b, 0, N, Z, C, V)".to_string(),
        (5, true) => "add_nzcv(a, b, (uint32_t)C, N, Z, C, V)".to_string(),
        (6, true) => "add_nzcv(a, ~b, (uint32_t)C, N, Z, C, V)".to_string(),
        (7, true) => "add_nzcv(b, ~a, (uint32_t)C, N, Z, C, V)".to_string(),
        _ => return Err("dp".into()),
    };
    body.push(format!("uint32_t t = {t_expr};"));
    if s && logical {
        body.push("N = (t >> 31) != 0; Z = t == 0;".into());
        if let Some(c) = &carry {
            body.push(format!("C = {c};"));
        }
    }

    if rd == 15 && !test {
        if s {
            return Err("exception-return".into());
        }
        if plain_mov_lr {
            do_return(l);
            return Ok(());
        }
        p!(l, "{{");
        for b in &body {
            p!(l, "  {b}");
        }
        p!(l, "  (void)t;");
        // `add pc, pc, rX, lsl #2` style switch: the table follows the instruction
        let plain_regs = !imm && (w >> 4) & 1 == 0 && (w >> 5) & 3 == 0 && (w >> 7) & 0x1f == 0;
        let mut table = if op == 4 && rn == 15 { table_of_branches(addr, _env) } else { Vec::new() };
        if table.is_empty() && op == 4 && plain_regs {
            table = table_by_offsets(addr, [rn, w & 0xf], _env);
        }
        let mut tmp = Lifted::default();
        computed_jump(&mut tmp, addr, table);
        for x in tmp.lines {
            p!(l, "  {x}");
        }
        l.labels.extend(tmp.labels);
        l.jump_targets.extend(tmp.jump_targets);
        l.computed_jump |= tmp.computed_jump;
        l.ends_flow = true;
        p!(l, "}}");
        return Ok(());
    }

    if !test {
        body.push(format!("{} = t;", NAMES[rd as usize]));
    }
    p!(l, "{{");
    for b in body {
        p!(l, "  {b}");
    }
    p!(l, "}}");
    Ok(())
}

// ------------------------------------------------------------------ misc, movw/movt

fn misc(addr: u32, w: u32, l: &mut Lifted) -> Res {
    let _ = addr;
    if w & 0x0fff_fff0 == 0x012f_ff10 {
        // bx rm
        let rm = w & 0xf;
        if rm == 14 {
            do_return(l);
        } else {
            p!(l, "{{ uint32_t t = {}; SAVE_REGS(); call_guest(c, t & ~1u); return; }}", src(rm, addr, 8));
            l.ends_flow = true;
        }
        return Ok(());
    }
    if w & 0x0fff_fff0 == 0x012f_ff30 {
        // blx rm
        let rm = w & 0xf;
        p!(
            l,
            "{{ uint32_t t = {}; lr = 0x{:x}u; SAVE_REGS(); call_guest(c, t & ~1u); LOAD_REGS(); }}",
            src(rm, addr, 8),
            addr.wrapping_add(4)
        );
        l.is_call = true;
        return Ok(());
    }
    if w & 0x0fff_0ff0 == 0x016f_0f10 {
        let rd = (w >> 12) & 0xf;
        let rm = w & 0xf;
        p!(l, "{} = clz32({});", NAMES[rd as usize], src(rm, addr, 8));
        return Ok(());
    }
    // smulxy / smlaxy / smulwy / smlawy / smlalxy
    if w & 0x0f90_0090 == 0x0100_0080 {
        let op = (w >> 21) & 3;
        let rd = (w >> 16) & 0xf;
        let ra = (w >> 12) & 0xf;
        let rs = (w >> 8) & 0xf;
        let rm = w & 0xf;
        let x = (w >> 5) & 1; // rm half (or w-variant selector)
        let y = (w >> 6) & 1; // rs half
        let half = |reg: &str, top: u32| -> String {
            if top == 1 {
                format!("(int32_t)((int32_t){reg} >> 16)")
            } else {
                format!("(int32_t)(int16_t){reg}")
            }
        };
        let rmv = src(rm, addr, 8);
        let rsv = src(rs, addr, 8);
        match op {
            0 | 3 => {
                // smlaxy (acc) / smulxy
                let prod = format!("(int32_t)((int64_t){} * (int64_t){})", half(&rmv, x), half(&rsv, y));
                if op == 0 {
                    p!(l, "{} = (uint32_t)({}) + {};", NAMES[rd as usize], prod, src(ra, addr, 8));
                } else {
                    p!(l, "{} = (uint32_t)({});", NAMES[rd as usize], prod);
                }
            }
            1 => {
                // smlawy (x==0) / smulwy (x==1): (rm * half(rs)) >> 16
                let prod = format!("(uint32_t)(((int64_t)(int32_t){} * (int64_t){}) >> 16)", rmv, half(&rsv, y));
                if x == 0 {
                    p!(l, "{} = {} + {};", NAMES[rd as usize], prod, src(ra, addr, 8));
                } else {
                    p!(l, "{} = {};", NAMES[rd as usize], prod);
                }
            }
            _ => {
                // smlalxy: rdhi=bits19:16, rdlo=bits15:12
                let rdhi = NAMES[rd as usize];
                let rdlo = NAMES[ra as usize];
                p!(l, "{{ uint64_t t = (((uint64_t){rdhi} << 32) | {rdlo}) + (uint64_t)((int64_t){} * (int64_t){});", half(&rmv, x), half(&rsv, y));
                p!(l, "  {rdlo} = (uint32_t)t; {rdhi} = (uint32_t)(t >> 32); }}");
            }
        }
        return Ok(());
    }
    Err("misc".into())
}

fn misc_imm(addr: u32, w: u32, l: &mut Lifted) -> Res {
    let _ = addr;
    let rd = (w >> 12) & 0xf;
    let imm16 = ((w >> 4) & 0xf000) | (w & 0xfff);
    if w & 0x0ff0_0000 == 0x0300_0000 && rd != 15 {
        p!(l, "{} = 0x{imm16:x}u;", NAMES[rd as usize]); // movw
        return Ok(());
    }
    if w & 0x0ff0_0000 == 0x0340_0000 && rd != 15 {
        let r = NAMES[rd as usize];
        p!(l, "{r} = ({r} & 0xffffu) | 0x{:x}u;", imm16 << 16); // movt
        return Ok(());
    }
    if w & 0x0fff_ff00 == 0x0320_f000 {
        return Ok(()); // nop, yield, wfe, wfi, sev, sevl: no effect here
    }
    Err("misc-imm".into())
}

// ------------------------------------------------------------------ multiply, atomics

fn mul_sync(addr: u32, w: u32, l: &mut Lifted) -> Res {
    let hi = (w >> 16) & 0xf;
    let lo = (w >> 12) & 0xf;
    let rs = (w >> 8) & 0xf;
    let rm = w & 0xf;
    if (w >> 24) & 1 == 0 {
        let s = (w >> 20) & 1 == 1;
        if (w >> 23) & 1 == 0 {
            let acc = (w >> 21) & 1 == 1;
            if (w >> 22) & 1 == 0 {
                // mul / mla: rd = bits 19:16, ra = bits 15:12
                let e = if acc {
                    format!("{} * {} + {}", src(rm, addr, 8), src(rs, addr, 8), src(lo, addr, 8))
                } else {
                    format!("{} * {}", src(rm, addr, 8), src(rs, addr, 8))
                };
                p!(l, "{{ uint32_t t = {e}; {} = t;", NAMES[hi as usize]);
                if s {
                    p!(l, "  N = (t >> 31) != 0; Z = t == 0;");
                }
                p!(l, "}}");
            } else if !acc {
                // umaal
                let (rdhi, rdlo) = (NAMES[hi as usize], NAMES[lo as usize]);
                p!(l, "{{ uint64_t t = (uint64_t){} * {} + {rdlo} + {rdhi};", src(rm, addr, 8), src(rs, addr, 8));
                p!(l, "  {rdlo} = (uint32_t)t; {rdhi} = (uint32_t)(t >> 32); }}");
            } else {
                // mls
                p!(
                    l,
                    "{} = {} - {} * {};",
                    NAMES[hi as usize],
                    src(lo, addr, 8),
                    src(rm, addr, 8),
                    src(rs, addr, 8)
                );
            }
        } else {
            let signed = (w >> 22) & 1 == 1;
            let acc = (w >> 21) & 1 == 1;
            let (rdhi, rdlo) = (NAMES[hi as usize], NAMES[lo as usize]);
            let prod = if signed {
                format!("(uint64_t)((int64_t)(int32_t){} * (int64_t)(int32_t){})", src(rm, addr, 8), src(rs, addr, 8))
            } else {
                format!("(uint64_t){} * {}", src(rm, addr, 8), src(rs, addr, 8))
            };
            p!(l, "{{ uint64_t t = {prod};");
            if acc {
                p!(l, "  t += ((uint64_t){rdhi} << 32) | {rdlo};");
            }
            p!(l, "  {rdlo} = (uint32_t)t; {rdhi} = (uint32_t)(t >> 32);");
            if s {
                p!(l, "  N = (t >> 63) != 0; Z = t == 0;");
            }
            p!(l, "}}");
        }
        return Ok(());
    }
    // bit 24 set: swp or exclusive/acquire/release
    if (w >> 23) & 1 == 0 {
        // swp/swpb: rn = bits 19:16, rt = bits 15:12, rt2 = bits 3:0
        let byte = (w >> 22) & 1 == 1;
        let (rd_, rn_) = (NAMES[lo as usize], NAMES[hi as usize]);
        let (rd, wr) = if byte { ("RD8", "WR8") } else { ("RD32", "WR32") };
        p!(l, "{{ uint32_t ea = {rn_}; uint32_t t = {rd}(ea); {wr}(ea, {}); {rd_} = t; }}", src(rm, addr, 8));
        return Ok(());
    }
    let op = (w >> 20) & 0xf; // 8 strex 9 ldrex 10 strexd 11 ldrexd 12 strexb 13 ldrexb 14 strexh 15 ldrexh
    let load = op & 1 == 1;
    let kind = (op >> 1) & 3; // 0 word 1 dword 2 byte 3 half
    let excl = (w >> 8) & 0xf != 0xc;
    let rn = NAMES[hi as usize];
    let (rdf, wrf) = match kind {
        0 => ("RD32", "WR32"),
        2 => ("RD8", "WR8"),
        3 => ("RD16", "WR16"),
        _ => ("RD32", "WR32"),
    };
    if load {
        let rt = lo;
        if kind == 1 {
            p!(l, "{{ uint32_t ea = {rn}; {} = RD32(ea); {} = RD32(ea + 4); c->excl_addr = ea; }}", NAMES[rt as usize], NAMES[(rt + 1) as usize]);
        } else if excl {
            p!(l, "{{ uint32_t ea = {rn}; {} = {rdf}(ea); c->excl_addr = ea; }}", NAMES[rt as usize]);
        } else {
            p!(l, "{} = {rdf}({rn});", NAMES[rt as usize]);
        }
    } else {
        let rt = rm;
        if excl {
            // Single-threaded model: the store always succeeds.
            let status = NAMES[lo as usize];
            if kind == 1 {
                p!(l, "{{ uint32_t ea = {rn}; WR32(ea, {}); WR32(ea + 4, {}); {status} = 0; }}", NAMES[rt as usize], NAMES[(rt + 1) as usize]);
            } else {
                p!(l, "{{ uint32_t ea = {rn}; {wrf}(ea, {}); {status} = 0; }}", NAMES[rt as usize]);
            }
        } else {
            p!(l, "{wrf}({rn}, {});", NAMES[rt as usize]);
        }
    }
    Ok(())
}

// ------------------------------------------------------------------ loads and stores

struct Addr {
    ea_decl: String,    // statement computing `ea`
    writeback: Option<String>,
}

fn offset_expr(w: u32, addr: u32, reg_form: bool, half_form: bool) -> Result<String, String> {
    if half_form {
        if (w >> 22) & 1 == 1 {
            return Ok(format!("0x{:x}u", ((w >> 4) & 0xf0) | (w & 0xf)));
        }
        let rm = w & 0xf;
        if rm == 15 {
            return Err("pc-offset".into());
        }
        return Ok(NAMES[rm as usize].to_string());
    }
    if !reg_form {
        return Ok(format!("0x{:x}u", w & 0xfff));
    }
    let rm = w & 0xf;
    if rm == 15 {
        return Err("pc-offset".into());
    }
    let ty = (w >> 5) & 3;
    let imm5 = (w >> 7) & 0x1f;
    let _ = addr;
    Ok(shifted_plain(NAMES[rm as usize], ty, imm5))
}

fn make_addr(w: u32, addr: u32, off: &str, lit_aligned: bool) -> Addr {
    let pbit = (w >> 24) & 1 == 1;
    let up = (w >> 23) & 1 == 1;
    let wb = (w >> 21) & 1 == 1;
    let rn = (w >> 16) & 0xf;
    let base = if rn == 15 {
        let b = addr.wrapping_add(8);
        format!("0x{:x}u", if lit_aligned { b & !3 } else { b })
    } else {
        NAMES[rn as usize].to_string()
    };
    let op = if up { "+" } else { "-" };
    let new = format!("{base} {op} {off}");
    if pbit {
        Addr {
            ea_decl: format!("uint32_t ea = {new};"),
            writeback: if wb && rn != 15 { Some(format!("{} = ea;", NAMES[rn as usize])) } else { None },
        }
    } else {
        // Post-indexed. A load such as `ldr r0, [r6], r0` overwrites the register that holds the offset, but the new base
        // must use the offset as it was before the load, so work it out first in that case.
        let rt = ((w >> 12) & 0xf) as usize;
        let load = (w >> 20) & 1 == 1;
        if load && off.contains(NAMES[rt]) {
            Addr {
                ea_decl: format!("uint32_t ea = {base}; uint32_t nb = ea {op} {off};"),
                writeback: if rn != 15 { Some(format!("{} = nb;", NAMES[rn as usize])) } else { None },
            }
        } else {
            Addr {
                ea_decl: format!("uint32_t ea = {base};"),
                writeback: if rn != 15 { Some(format!("{} = ea {op} {off};", NAMES[rn as usize])) } else { None },
            }
        }
    }
}

fn ldst(addr: u32, w: u32, env: &dyn Env, l: &mut Lifted) -> Res {
    let reg_form = (w >> 25) & 1 == 1;
    let byte = (w >> 22) & 1 == 1;
    let load = (w >> 20) & 1 == 1;
    let rn = (w >> 16) & 0xf;
    let rt = (w >> 12) & 0xf;
    let off = offset_expr(w, addr, reg_form, false)?;
    let a = make_addr(w, addr, &off, true);

    // pc-relative literal load of a word from constant memory: fold to a constant
    if load && !byte && rn == 15 && !reg_form && (w >> 24) & 1 == 1 && (w >> 21) & 1 == 0 && rt != 15 {
        let b = addr.wrapping_add(8) & !3;
        let o = w & 0xfff;
        let ea = if (w >> 23) & 1 == 1 { b.wrapping_add(o) } else { b.wrapping_sub(o) };
        if ea & 3 == 0 {
            if let Some(v) = env.const_word(ea) {
                p!(l, "{} = 0x{v:x}u;", NAMES[rt as usize]);
                return Ok(());
            }
        }
    }

    p!(l, "{{");
    p!(l, "  {}", a.ea_decl);
    if load {
        let f = if byte { "RD8" } else { "RD32" };
        if rt == 15 {
            if byte {
                return Err("ldrb-pc".into());
            }
            p!(l, "  uint32_t t = {f}(ea);");
            if let Some(wb) = &a.writeback {
                p!(l, "  {wb}");
            }
            // `ldr pc, [pc, rX, lsl #2]` is a switch table of absolute addresses
            let table = if rn == 15 && reg_form { table_of_addresses(addr, env) } else { Vec::new() };
            let mut tmp = Lifted::default();
            if rn == 15 || NAMES[rn as usize] != "sp" {
                computed_jump(&mut tmp, addr, table);
            } else {
                // ldr pc, [sp], #4 : a return
                tmp.lines.push("SAVE_REGS(); return;".into());
                tmp.ends_flow = true;
            }
            for x in tmp.lines {
                p!(l, "  {x}");
            }
            l.labels.extend(tmp.labels);
            l.jump_targets.extend(tmp.jump_targets);
            l.computed_jump |= tmp.computed_jump;
            l.ends_flow = true;
            p!(l, "}}");
            return Ok(());
        }
        p!(l, "  {} = {f}(ea);", NAMES[rt as usize]);
    } else {
        let f = if byte { "WR8" } else { "WR32" };
        p!(l, "  {f}(ea, {});", src(rt, addr, 8));
    }
    if let Some(wb) = a.writeback {
        // when a load writes its own base register the loaded value wins
        if !(load && rt == rn) {
            p!(l, "  {wb}");
        }
    }
    p!(l, "}}");
    Ok(())
}

fn extra_ldst(addr: u32, w: u32, l: &mut Lifted) -> Res {
    let load = (w >> 20) & 1 == 1;
    let sh = (w >> 5) & 3;
    let rn = (w >> 16) & 0xf;
    let rt = (w >> 12) & 0xf;
    let off = offset_expr(w, addr, false, true)?;
    let a = make_addr(w, addr, &off, true);
    let rtn = NAMES[rt as usize];
    p!(l, "{{");
    p!(l, "  {}", a.ea_decl);
    match (load, sh) {
        (false, 1) => p!(l, "  WR16(ea, {});", src(rt, addr, 8)),
        (true, 1) => {
            if rt == 15 {
                return Err("ldrh-pc".into());
            }
            p!(l, "  {rtn} = RD16(ea);")
        }
        (true, 2) => p!(l, "  {rtn} = RDS8(ea);"),
        (true, 3) => p!(l, "  {rtn} = RDS16(ea);"),
        (_, _) => {
            // ldrd (L=0, sh=2) and strd (L=0, sh=3)
            if load || rt >= 14 {
                return Err("dual".into());
            }
            let rt1 = NAMES[(rt + 1) as usize];
            if sh == 2 {
                p!(l, "  {rtn} = RD32(ea); {rt1} = RD32(ea + 4);");
            } else {
                p!(l, "  WR32(ea, {rtn}); WR32(ea + 4, {rt1});");
            }
        }
    }
    if let Some(wb) = a.writeback {
        if !(load && rt == rn) {
            p!(l, "  {wb}");
        }
    }
    p!(l, "}}");
    Ok(())
}

fn block(addr: u32, w: u32, l: &mut Lifted) -> Res {
    let pbit = (w >> 24) & 1 == 1;
    let up = (w >> 23) & 1 == 1;
    let user = (w >> 22) & 1 == 1;
    let wb = (w >> 21) & 1 == 1;
    let load = (w >> 20) & 1 == 1;
    let rn = (w >> 16) & 0xf;
    let list = w & 0xffff;
    let n = list.count_ones();
    if user || rn == 15 || n == 0 {
        return Err("block".into());
    }
    if !load && list & 0x8000 != 0 {
        return Err("stm-pc".into());
    }
    let rnn = NAMES[rn as usize];
    let total = 4 * n as i64;
    let (start, new): (i64, i64) = match (up, pbit) {
        (true, false) => (0, total),
        (true, true) => (4, total),
        (false, false) => (-total + 4, -total),
        (false, true) => (-total, -total),
    };
    p!(l, "{{");
    let sign = |v: i64| if v >= 0 { format!("+ {v}") } else { format!("- {}", -v) };
    p!(l, "  uint32_t ea = {rnn} {};", sign(start));
    let mut k = 0;
    for r in 0..16u32 {
        if list & (1 << r) == 0 {
            continue;
        }
        if load {
            if r != 15 {
                p!(l, "  {} = RD32(ea + {});", NAMES[r as usize], 4 * k);
            }
        } else {
            p!(l, "  WR32(ea + {}, {});", 4 * k, NAMES[r as usize]);
        }
        k += 1;
    }
    if wb && !(load && list & (1 << rn) != 0) {
        p!(l, "  {rnn} = {rnn} {};", sign(new));
    }
    p!(l, "}}");
    if load && list & 0x8000 != 0 {
        do_return(l);
    }
    let _ = addr;
    Ok(())
}

// ------------------------------------------------------------------ media instructions

fn media(addr: u32, w: u32, l: &mut Lifted) -> Res {
    let rd = (w >> 12) & 0xf;
    let rn = w & 0xf; // rm in extend forms
    let d = NAMES[rd as usize];
    if w == 0xe7ff_defe {
        p!(l, "SAVE_REGS(); recomp_unimpl(0x{addr:08x}, \"udf trap\");");
        l.ends_flow = true;
        return Ok(());
    }
    if w & 0x0ff0_0070 == 0x0680_0010 || w & 0x0ff0_0070 == 0x0680_0050 {
        // pkhbt (lsl) / pkhtb (asr)
        let rn2 = NAMES[((w >> 16) & 0xf) as usize];
        let rm = src(w & 0xf, addr, 8);
        let sh = (w >> 7) & 0x1f;
        if w & 0x40 == 0 {
            p!(l, "{d} = ({rn2} & 0xffffu) | (({rm} << {sh}) & 0xffff0000u);");
        } else {
            let sh = if sh == 0 { 31 } else { sh };
            p!(l, "{{ uint32_t t = ((uint32_t)((int32_t)({rm}) >> {sh})) & 0xffffu; {d} = ({rn2} & 0xffff0000u) | t; }}");
        }
        return Ok(());
    }
    if w & 0x0ff0_f0f0 == 0x0710_f010 || w & 0x0ff0_f0f0 == 0x0730_f010 {
        let f = if w & 0x0020_0000 != 0 { "udiv32" } else { "sdiv32" };
        let dst = NAMES[((w >> 16) & 0xf) as usize];
        p!(l, "{dst} = {f}({}, {});", src(rn, addr, 8), src((w >> 8) & 0xf, addr, 8));
        return Ok(());
    }
    if w & 0x0fe0_0070 == 0x07e0_0050 || w & 0x0fe0_0070 == 0x07a0_0050 {
        // ubfx / sbfx
        let width = ((w >> 16) & 0x1f) + 1;
        let lsb = (w >> 7) & 0x1f;
        if lsb + width > 32 {
            return Err("bfx".into());
        }
        let rnv = src(rn, addr, 8);
        if w & 0x0040_0000 != 0 {
            let mask: u64 = (1u64 << width) - 1;
            p!(l, "{d} = ({rnv} >> {lsb}) & 0x{mask:x}u;");
        } else {
            p!(l, "{d} = (uint32_t)((int32_t)({rnv} << {}) >> {});", 32 - lsb - width, 32 - width);
        }
        return Ok(());
    }
    if w & 0x0fe0_0070 == 0x07c0_0010 {
        // bfi / bfc
        let msb = (w >> 16) & 0x1f;
        let lsb = (w >> 7) & 0x1f;
        if msb < lsb {
            return Err("bfi".into());
        }
        let width = msb - lsb + 1;
        let mask: u64 = (((1u64 << width) - 1) << lsb) & 0xffff_ffff;
        if rn == 15 {
            p!(l, "{d} &= 0x{:x}u;", !(mask as u32));
        } else {
            p!(l, "{d} = ({d} & 0x{:x}u) | (({} << {lsb}) & 0x{mask:x}u);", !(mask as u32), NAMES[rn as usize]);
        }
        return Ok(());
    }
    // sign/zero extend with optional add
    if w & 0x0f00_00f0 == 0x0600_0070 && (w >> 8) & 3 == 0 {
        let op = (w >> 20) & 0xf;
        let rot = ((w >> 10) & 3) * 8;
        let acc = (w >> 16) & 0xf;
        let x = if rot == 0 { src(rn, addr, 8) } else { format!("ror32({}, {rot})", src(rn, addr, 8)) };
        let ext = match op {
            0xa => format!("(uint32_t)(int32_t)(int8_t)({x})"),
            0xb => format!("(uint32_t)(int32_t)(int16_t)({x})"),
            0xe => format!("(({x}) & 0xffu)"),
            0xf => format!("(({x}) & 0xffffu)"),
            0x8 | 0xc => {
                let sg = if op == 0x8 { "true" } else { "false" };
                if acc == 15 {
                    p!(l, "{d} = xtb16({x}, {sg});");
                } else {
                    p!(l, "{d} = add16({}, xtb16({x}, {sg}));", NAMES[acc as usize]);
                }
                return Ok(());
            }
            _ => return Err("extend16".into()),
        };
        if acc == 15 {
            p!(l, "{d} = {ext};");
        } else {
            p!(l, "{d} = {} + {ext};", NAMES[acc as usize]);
        }
        return Ok(());
    }
    // reversals
    let rnv = src(rn, addr, 8);
    match w & 0x0fff_0ff0 {
        0x06bf_0f30 => {
            p!(l, "{d} = rev32({rnv});");
            return Ok(());
        }
        0x06bf_0fb0 => {
            p!(l, "{d} = rev16_32({rnv});");
            return Ok(());
        }
        0x06ff_0f30 => {
            p!(l, "{d} = rbit32({rnv});");
            return Ok(());
        }
        0x06ff_0fb0 => {
            p!(l, "{d} = revsh32({rnv});");
            return Ok(());
        }
        _ => {}
    }
    // ssat / usat
    if w & 0x0fe0_0030 == 0x06a0_0010 || w & 0x0fe0_0030 == 0x06e0_0010 {
        let unsigned = w & 0x0040_0000 != 0;
        let sat = (w >> 16) & 0x1f;
        let imm5 = (w >> 7) & 0x1f;
        let asr = (w >> 6) & 1 == 1;
        let v = if asr {
            let n = if imm5 == 0 { 31 } else { imm5 };
            format!("((int32_t){} >> {n})", src(rn, addr, 8))
        } else {
            format!("(int32_t)({} << {imm5})", src(rn, addr, 8))
        };
        if unsigned {
            p!(l, "{{ bool q = false; {d} = sat_u((int64_t)(int32_t){v}, {sat}, q); }}");
        } else {
            p!(l, "{{ bool q = false; {d} = sat_s((int64_t)(int32_t){v}, {}, q); }}", sat + 1);
        }
        return Ok(());
    }
    // smmul / smmla
    if w & 0x0ff0_f0d0 == 0x0750_f010 || w & 0x0ff0_00d0 == 0x0750_0010 {
        let dst = NAMES[((w >> 16) & 0xf) as usize];
        let ra = (w >> 12) & 0xf;
        let rm = (w >> 8) & 0xf;
        let round = (w >> 5) & 1 == 1;
        let prod = format!("((int64_t)(int32_t){} * (int64_t)(int32_t){})", src(rn, addr, 8), src(rm, addr, 8));
        let lo = if round { " + 0x80000000ll" } else { "" };
        if ra == 15 {
            p!(l, "{dst} = (uint32_t)(({prod}{lo}) >> 32);");
        } else {
            p!(l, "{dst} = {} + (uint32_t)(({prod}{lo}) >> 32);", NAMES[ra as usize]);
        }
        return Ok(());
    }
    Err("media".into())
}

// ------------------------------------------------------------------ VFP

fn vregs(w: u32, dbl: bool) -> (u32, u32, u32) {
    let (db, nb, mb) = ((w >> 22) & 1, (w >> 7) & 1, (w >> 5) & 1);
    let (vd, vn, vm) = ((w >> 12) & 0xf, (w >> 16) & 0xf, w & 0xf);
    if dbl {
        ((db << 4) | vd, (nb << 4) | vn, (mb << 4) | vm)
    } else {
        ((vd << 1) | db, (vn << 1) | nb, (vm << 1) | mb)
    }
}

fn fget(dbl: bool, i: u32) -> String {
    if dbl { format!("getd(c, {i})") } else { format!("gets(c, {i})") }
}
fn fset(dbl: bool, i: u32, e: &str) -> String {
    if dbl { format!("setd(c, {i}, {e});") } else { format!("sets(c, {i}, {e});") }
}

fn vfp_ldst(addr: u32, w: u32, env: &dyn Env, l: &mut Lifted) -> Res {
    let coproc = (w >> 8) & 0xf;
    if coproc != 10 && coproc != 11 {
        return Err("coproc".into());
    }
    let dbl = coproc == 11;
    // 64-bit transfers between core and VFP registers
    if w & 0x0fe0_00d0 == 0x0c40_0010 {
        let load = (w >> 20) & 1 == 1;
        let rt = (w >> 12) & 0xf;
        let rt2 = (w >> 16) & 0xf;
        if rt >= 15 || rt2 >= 15 {
            return Err("vmov64-pc".into());
        }
        let (a, b) = (NAMES[rt as usize], NAMES[rt2 as usize]);
        let m = w & 0xf;
        let mb = (w >> 5) & 1;
        if dbl {
            let dm = (mb << 4) | m;
            if load {
                p!(l, "{{ uint64_t t = c->v.d[{dm}]; {a} = (uint32_t)t; {b} = (uint32_t)(t >> 32); }}");
            } else {
                p!(l, "c->v.d[{dm}] = ((uint64_t){b} << 32) | {a};");
            }
        } else {
            let sm = (m << 1) | mb;
            if sm >= 31 {
                return Err("vmov64".into());
            }
            if load {
                p!(l, "{a} = c->v.s[{sm}]; {b} = c->v.s[{}];", sm + 1);
            } else {
                p!(l, "c->v.s[{sm}] = {a}; c->v.s[{}] = {b};", sm + 1);
            }
        }
        return Ok(());
    }
    let pbit = (w >> 24) & 1 == 1;
    let up = (w >> 23) & 1 == 1;
    let wb = (w >> 21) & 1 == 1;
    let load = (w >> 20) & 1 == 1;
    let rn = (w >> 16) & 0xf;
    let imm8 = w & 0xff;
    let (db, vd) = ((w >> 22) & 1, (w >> 12) & 0xf);
    let first = if dbl { (db << 4) | vd } else { (vd << 1) | db };
    if pbit && !wb {
        // vldr / vstr
        let off = imm8 * 4;
        let base = if rn == 15 { format!("0x{:x}u", addr.wrapping_add(8) & !3) } else { NAMES[rn as usize].to_string() };
        let ea = format!("{base} {} {off}", if up { "+" } else { "-" });
        if load {
            if rn == 15 {
                let b = addr.wrapping_add(8) & !3;
                let a = if up { b.wrapping_add(off) } else { b.wrapping_sub(off) };
                if dbl && a & 7 == 0 || !dbl && a & 3 == 0 {
                    if let (Some(lo), Some(hi)) = (env.const_word(a), if dbl { env.const_word(a + 4) } else { Some(0) }) {
                        if dbl {
                            p!(l, "c->v.d[{first}] = 0x{:x}ull;", ((hi as u64) << 32) | lo as u64);
                        } else {
                            p!(l, "c->v.s[{first}] = 0x{lo:x}u;");
                        }
                        return Ok(());
                    }
                }
            }
            if dbl {
                p!(l, "c->v.d[{first}] = RD64({ea});");
            } else {
                p!(l, "c->v.s[{first}] = RD32({ea});");
            }
        } else if dbl {
            p!(l, "WR64({ea}, c->v.d[{first}]);");
        } else {
            p!(l, "WR32({ea}, c->v.s[{first}]);");
        }
        return Ok(());
    }
    // vldm / vstm / vpush / vpop
    if rn == 15 {
        return Err("vldm-pc".into());
    }
    let mode_ia = !pbit && up;
    let mode_db = pbit && !up && wb;
    if !mode_ia && !mode_db {
        return Err("vldm-mode".into());
    }
    let words = imm8;
    let count = if dbl { words / 2 } else { words };
    if count == 0 || (dbl && first + count > 32) || (!dbl && first + count > 32) {
        return Err("vldm-range".into());
    }
    let rnn = NAMES[rn as usize];
    p!(l, "{{");
    if mode_db {
        p!(l, "  uint32_t ea = {rnn} - {};", words * 4);
    } else {
        p!(l, "  uint32_t ea = {rnn};");
    }
    for i in 0..count {
        if dbl {
            if load {
                p!(l, "  c->v.d[{}] = RD64(ea + {});", first + i, i * 8);
            } else {
                p!(l, "  WR64(ea + {}, c->v.d[{}]);", i * 8, first + i);
            }
        } else if load {
            p!(l, "  c->v.s[{}] = RD32(ea + {});", first + i, i * 4);
        } else {
            p!(l, "  WR32(ea + {}, c->v.s[{}]);", i * 4, first + i);
        }
    }
    if wb {
        if mode_db {
            p!(l, "  {rnn} = ea;");
        } else {
            p!(l, "  {rnn} = {rnn} + {};", words * 4);
        }
    }
    p!(l, "}}");
    Ok(())
}

fn expand_imm(imm8: u32, dbl: bool) -> String {
    let sign = (imm8 >> 7) & 1;
    let b6 = (imm8 >> 6) & 1;
    let low6 = imm8 & 0x3f;
    if dbl {
        let exp = ((b6 ^ 1) << 10) | (if b6 == 1 { 0xff } else { 0 } << 2) | (low6 >> 4);
        let frac = (low6 & 0xf) as u64;
        let bits = ((sign as u64) << 63) | ((exp as u64) << 52) | (frac << 48);
        format!("0x{bits:x}ull")
    } else {
        let exp = ((b6 ^ 1) << 7) | (if b6 == 1 { 0x1f } else { 0 } << 2) | (low6 >> 4);
        let frac = low6 & 0xf;
        let bits = (sign << 31) | (exp << 23) | (frac << 19);
        format!("0x{bits:x}u")
    }
}

fn vfp_dp(addr: u32, w: u32, l: &mut Lifted) -> Res {
    let coproc = (w >> 8) & 0xf;
    if coproc != 10 && coproc != 11 {
        return Err("coproc".into());
    }
    let dbl = coproc == 11;
    if w & 0x10 != 0 {
        // transfers between core and VFP registers
        let rt = (w >> 12) & 0xf;
        if w & 0x0fe0_0f7f == 0x0e00_0a10 && !dbl {
            let load = (w >> 20) & 1 == 1;
            let sn = (((w >> 16) & 0xf) << 1) | ((w >> 7) & 1);
            if rt == 15 {
                return Err("vmov-pc".into());
            }
            if load {
                p!(l, "{} = c->v.s[{sn}];", NAMES[rt as usize]);
            } else {
                p!(l, "c->v.s[{sn}] = {};", NAMES[rt as usize]);
            }
            return Ok(());
        }
        if w & 0x0fef_0fff == 0x0ee1_0a10 {
            let load = (w >> 20) & 1 == 1;
            if load {
                if rt == 15 {
                    p!(l, "N = (c->fpscr >> 31) & 1; Z = (c->fpscr >> 30) & 1; C = (c->fpscr >> 29) & 1; V = (c->fpscr >> 28) & 1;");
                } else {
                    p!(l, "{} = c->fpscr;", NAMES[rt as usize]);
                }
            } else if rt == 15 {
                return Err("vmsr-pc".into());
            } else {
                p!(l, "c->fpscr = {};", NAMES[rt as usize]);
            }
            return Ok(());
        }
        if w & 0x0f80_0f1f == 0x0e00_0b10 && w & 0x0040_0060 == 0 {
            // vmov.32 dN[x], rt  /  vmov.32 rt, dN[x]
            let load = (w >> 20) & 1 == 1;
            let dn = (((w >> 7) & 1) << 4) | ((w >> 16) & 0xf);
            let lane = (w >> 21) & 1;
            if rt == 15 {
                return Err("vmov-pc".into());
            }
            if load {
                p!(l, "{} = c->v.s[{}];", NAMES[rt as usize], dn * 2 + lane);
            } else {
                p!(l, "c->v.s[{}] = {};", dn * 2 + lane, NAMES[rt as usize]);
            }
            return Ok(());
        }
        if w & 0x0f90_0f5f == 0x0e80_0b10 && (((w >> 22) & 1) << 1 | ((w >> 5) & 1)) == 0 {
            // vdup.32 Dd/Qd, Rt: copy a core register into every 32-bit lane
            let q = (w >> 21) & 1 == 1;
            let dn = (((w >> 7) & 1) << 4) | ((w >> 16) & 0xf);
            if rt == 15 {
                return Err("vdup-pc".into());
            }
            p!(l, "{{ uint32_t t = {}; c->v.s[{}] = t; c->v.s[{}] = t;", NAMES[rt as usize], dn * 2, dn * 2 + 1);
            if q {
                p!(l, "  c->v.s[{}] = t; c->v.s[{}] = t;", dn * 2 + 2, dn * 2 + 3);
            }
            p!(l, "}}");
            return Ok(());
        }
        return Err("vfp-xfer".into());
    }
    let (d, n, m) = vregs(w, dbl);
    let pq = (((w >> 23) & 1) << 2) | (((w >> 21) & 1) << 1) | ((w >> 20) & 1);
    let s = (w >> 6) & 1;
    let ty = if dbl { "double" } else { "float" };
    let _ = ty;
    let (gd, gn, gm) = (fget(dbl, d), fget(dbl, n), fget(dbl, m));
    let setd_ = |e: &str| fset(dbl, d, e);
    match (pq, s) {
        (0, 0) => p!(l, "{}", setd_(&format!("fadd({gd}, fmul({gn}, {gm}))"))),
        (0, 1) => p!(l, "{}", setd_(&format!("fadd({gd}, -fmul({gn}, {gm}))"))),
        (1, 0) => p!(l, "{}", setd_(&format!("fadd(-{gd}, fmul({gn}, {gm}))"))),
        (1, 1) => p!(l, "{}", setd_(&format!("fadd(-{gd}, -fmul({gn}, {gm}))"))),
        (2, 0) => p!(l, "{}", setd_(&format!("fmul({gn}, {gm})"))),
        (2, 1) => p!(l, "{}", setd_(&format!("-fmul({gn}, {gm})"))),
        (3, 0) => p!(l, "{}", setd_(&format!("fadd({gn}, {gm})"))),
        (3, 1) => p!(l, "{}", setd_(&format!("fsub({gn}, {gm})"))),
        (4, 0) => p!(l, "{}", setd_(&format!("fdiv({gn}, {gm})"))),
        (5, 0) => p!(l, "{}", setd_(&format!("nfix(std::fma({gn}, {gm}, -{gd}))"))),
        (5, 1) => p!(l, "{}", setd_(&format!("nfix(std::fma(-{gn}, {gm}, -{gd}))"))),
        (6, 0) => p!(l, "{}", setd_(&format!("nfix(std::fma({gn}, {gm}, {gd}))"))),
        (6, 1) => p!(l, "{}", setd_(&format!("nfix(std::fma(-{gn}, {gm}, {gd}))"))),
        (7, 0) => {
            let imm8 = (((w >> 16) & 0xf) << 4) | (w & 0xf);
            let bits = expand_imm(imm8, dbl);
            if dbl {
                p!(l, "c->v.d[{d}] = {bits};");
            } else {
                p!(l, "c->v.s[{d}] = {bits};");
            }
        }
        (7, _) => {
            let opc2 = (w >> 16) & 0xf;
            let o = (w >> 7) & 1;
            match (opc2, o) {
                (0, 0) => {
                    if dbl {
                        p!(l, "c->v.d[{d}] = c->v.d[{m}];");
                    } else {
                        p!(l, "c->v.s[{d}] = c->v.s[{m}];");
                    }
                }
                (0, 1) => p!(l, "{}", setd_(&format!("std::fabs({gm})"))),
                (1, 0) => p!(l, "{}", setd_(&format!("-{gm}"))),
                (1, 1) => p!(l, "{}", setd_(&format!("nfix(std::sqrt({gm}))"))),
                (4, _) => p!(l, "vfp_compare(c, {gd}, {gm});"),
                (5, _) => p!(l, "vfp_compare(c, {gd}, 0.0);"),
                (7, 1) => {
                    // vcvt between double and single; the register numbering depends on the
                    // size of the *source*
                    let (db, vd, mb, vm) = ((w >> 22) & 1, (w >> 12) & 0xf, (w >> 5) & 1, w & 0xf);
                    if dbl {
                        p!(l, "sets(c, {}, (float)getd(c, {}));", (vd << 1) | db, (mb << 4) | vm);
                    } else {
                        p!(l, "setd(c, {}, (double)gets(c, {}));", (db << 4) | vd, (vm << 1) | mb);
                    }
                }
                (8, _) => {
                    let sm = ((w & 0xf) << 1) | ((w >> 5) & 1);
                    let cast = if o == 1 { "(int32_t)" } else { "(uint32_t)" };
                    let ty = if dbl { "(double)" } else { "(float)" };
                    p!(l, "{}", fset(dbl, d, &format!("{ty}({cast}c->v.s[{sm}])")));
                }
                (0xc, _) | (0xd, _) => {
                    let sd = (((w >> 12) & 0xf) << 1) | ((w >> 22) & 1);
                    let f = if opc2 == 0xd { "f2s32" } else { "f2u32" };
                    let mode = if o == 1 { 0 } else { 1 };
                    p!(l, "c->v.s[{sd}] = {f}((double){gm}, {mode});");
                }
                _ => return Err("vfp-ext".into()),
            }
        }
        _ => return Err("vfp-dp".into()),
    }
    let _ = addr;
    Ok(())
}
