//! The whole-program lift of main with C++ landing-pad resume entries, ported from ssbu-recomp's
//! tools/lifter/recomp_eh.py (GPL-3.0). Writes <outdir>/c_<bucket>.c, funcs.h, table.c and imports.c, byte for byte
//! what it wrote with RECOMPS_REGCACHE off (tests::lift_fake_main pins them).
//!
//!   - a function with landing pads becomes u_<entry>(Ctx *c, uint64_t rp) (rp = 0 from the top, else the pad to resume
//!     at) plus f_<entry>(Ctx *c) { u_<entry>(c, 0); }
//!   - a function with a catch clause whose handler can return is entered through nro_catch_call(c, u_<entry>)
//!   - the start of every FDE is a function entry; table.c also holds resume_table_main

use super::{extent, fps, lift_lines, lift_pcs, CallEnv, Fn, Image, Plt};
use crate::game::HOST_OVERRIDES;
use crate::util::{hx, i32_at, sext, u32_at, u64_at};
use rayon::prelude::*;
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::fs;
use std::path::Path;

pub struct EhInfo {
    pub pads: Vec<i64>,
    pub catchers: HashSet<i64>,
    pub starts: Vec<i64>,
    pub fde_starts: Vec<i64>,
}

struct Rd<'a> {
    im: &'a Image,
}

impl Rd<'_> {
    fn byte(&self, o: i64) -> u8 {
        self.im.img[self.im.file_off + o as usize]
    }
    fn u32(&self, o: i64) -> u32 {
        u32_at(&self.im.img, self.im.file_off + o as usize)
    }
    fn s32(&self, o: i64) -> i64 {
        i32_at(&self.im.img, self.im.file_off + o as usize) as i64
    }
    fn uleb(&self, mut o: i64) -> (i64, i64) {
        let (mut r, mut s) = (0i64, 0u32);
        loop {
            let b = self.byte(o) as i64;
            o += 1;
            if s < 64 {
                r |= (b & 0x7f) << s;
            }
            s += 7;
            if b & 0x80 == 0 {
                return (r, o);
            }
        }
    }
    fn sleb(&self, mut o: i64) -> (i64, i64) {
        let (mut r, mut s) = (0i64, 0u32);
        loop {
            let b = self.byte(o) as i64;
            o += 1;
            if s < 64 {
                r |= (b & 0x7f) << s;
            }
            s += 7;
            if b & 0x80 == 0 {
                if b & 0x40 != 0 && s < 64 {
                    r -= 1 << s;
                }
                return (r, o);
            }
        }
    }
    /// value of a DW_EH_PE field as an image offset (indirect pointers are not followed)
    fn enc(&self, o: i64, e: u8) -> Result<(i64, i64), String> {
        let f = e & 0x0f;
        let (mut v, n) = match f {
            0 | 4 => (u64_at(&self.im.img, self.im.file_off + o as usize) as i64, 8),
            0xc => (u64_at(&self.im.img, self.im.file_off + o as usize) as i64, 8),
            3 => (self.u32(o) as i64, 4),
            0xb => (self.s32(o), 4),
            1 => {
                let (v, o2) = self.uleb(o);
                (v, o2 - o)
            }
            _ => return Err(format!("unknown pointer encoding {:#x}", e)),
        };
        if v != 0 && e & 0x70 == 0x10 {
            v += o;
        }
        Ok((v, o + n))
    }
}

/// The exception tables of main (parse_main_eh): landing pads, functions entered through nro_catch_call, FDE starts.
pub fn parse_main_eh(im: &Image, log: &mut dyn FnMut(String)) -> Result<EhInfo, String> {
    let rd = Rd { im };
    let mut plt = Plt::new();
    let bl_target = |a: i64| -> Option<i64> {
        let w = im.word(a);
        if w & 0xfc000000 != 0x94000000 {
            return None;
        }
        Some(a + sext((w & 0x3ffffff) as i64, 26) * 4)
    };
    let mut term: HashMap<i64, bool> = HashMap::new();
    let mut is_terminate_helper = |plt: &mut Plt, t: i64| -> bool {
        if let Some(&v) = term.get(&t) {
            return v;
        }
        let mut calls: Vec<Option<String>> = Vec::new();
        for i in 0..6 {
            if let Some(x) = bl_target(t + i * 4) {
                calls.push(plt.symbol(im, x));
            }
        }
        let v = calls.len() >= 2 && calls[0].as_deref() == Some("__cxa_begin_catch") && calls[1].as_deref() == Some("_ZSt9terminatev");
        term.insert(t, v);
        v
    };
    let mod0 = rd.u32(4) as i64;
    let hdr = mod0 + rd.s32(mod0 + 0x10);
    let count = rd.u32(hdr + 8) as i64;
    let mut cies: HashMap<i64, (u8, u8)> = HashMap::new();
    let (mut pads, mut catchers, mut starts, mut fde_starts) = (HashSet::new(), HashSet::new(), HashSet::new(), HashSet::new());
    let mut n_term = 0;
    for i in 0..count {
        let fde = hdr + rd.s32(hdr + 16 + i * 8);
        let cie = fde + 4 - rd.u32(fde + 4) as i64;
        if !cies.contains_key(&cie) {
            let mut p = cie + 9;
            let mut aug = Vec::new();
            while rd.byte(p) != 0 {
                aug.push(rd.byte(p));
                p += 1;
            }
            p += 1;
            p = rd.uleb(p).1;
            p = rd.sleb(p).1;
            p += 1;
            let (mut le, mut fe) = (0xffu8, 0u8);
            if aug.first() == Some(&b'z') {
                p = rd.uleb(p).1;
                for &ch in &aug[1..] {
                    if ch == 76 {
                        le = rd.byte(p);
                        p += 1;
                    } else if ch == 82 {
                        fe = rd.byte(p);
                        p += 1;
                    } else if ch == 80 {
                        let e = rd.byte(p);
                        p += 1;
                        p = rd.enc(p, e & 0x7f)?.1;
                    }
                }
            }
            cies.insert(cie, (le, fe));
        }
        let (le, fe) = cies[&cie];
        let mut p = fde + 8;
        let start;
        (start, p) = rd.enc(p, fe)?;
        p = rd.enc(p, fe & 0x0f)?.1;
        if start.rem_euclid(4) == 0 && 0 <= start && start < im.orig_text_size {
            fde_starts.insert(im.base + start);
        }
        p = rd.uleb(p).1;
        let lsda = if le != 0xff { rd.enc(p, le)?.0 } else { 0 };
        if lsda == 0 || start.rem_euclid(4) != 0 || !(0 <= start && start < im.orig_text_size) {
            continue;
        }
        starts.insert(im.base + start);
        let mut p = lsda;
        if rd.byte(p) != 0xff {
            return Err(format!("LSDA at {:#x}: unexpected landing-pad base encoding", lsda));
        }
        p += 1;
        let tte = rd.byte(p);
        p += 1;
        if tte != 0xff {
            p = rd.uleb(p).1;
        }
        let cse = rd.byte(p);
        p += 1;
        let csl;
        (csl, p) = rd.uleb(p);
        let cs_end = p + csl;
        while p < cs_end {
            p = rd.enc(p, cse & 0x0f)?.1;
            p = rd.enc(p, cse & 0x0f)?.1;
            let lp;
            (lp, p) = rd.enc(p, cse & 0x0f)?;
            let act;
            (act, p) = rd.uleb(p);
            if lp == 0 {
                continue;
            }
            let pad = im.base + start + lp;
            pads.insert(pad);
            if act != 0 {
                let mut a = cs_end + act - 1;
                let mut clause = false;
                loop {
                    let (filt, a2) = rd.sleb(a);
                    let (nxt, _) = rd.sleb(a2);
                    if filt != 0 {
                        clause = true;
                    }
                    if nxt == 0 {
                        break;
                    }
                    a = a2 + nxt;
                }
                if clause {
                    // the pad's first instruction (after an optional register move) calls __clang_call_terminate
                    let mut terminate = false;
                    for k in 0..2 {
                        if let Some(t) = bl_target(pad + k * 4) {
                            terminate = is_terminate_helper(&mut plt, t);
                            break;
                        }
                    }
                    if terminate {
                        n_term += 1;
                    } else {
                        catchers.insert(im.base + start);
                    }
                }
            }
        }
    }
    log(format!(
        "exception tables of main: {} functions with an LSDA, {} landing pads, {} functions entered through nro_catch_call \
         ({} call-site records lead straight to __clang_call_terminate and need none)",
        starts.len(),
        pads.len(),
        catchers.len(),
        n_term
    ));
    log(format!("FDE function starts: {}", fde_starts.len()));
    let sorted = |s: HashSet<i64>| {
        let mut v: Vec<i64> = s.into_iter().collect();
        v.sort_unstable();
        v
    };
    Ok(EhInfo {
        pads: sorted(pads),
        catchers,
        starts: sorted(starts),
        fde_starts: sorted(fde_starts),
    })
}

/// Env of the full lift: every call is a lifted function (or a host override); targets are remembered.
struct FullEnv {
    base: i64,
    text_end: i64,
    wanted: Vec<i64>,
    wanted_set: HashSet<i64>,
    overrides: HashMap<i64, &'static str>,
}

impl FullEnv {
    fn new(im: &Image, game: bool) -> FullEnv {
        FullEnv {
            base: im.base,
            text_end: im.text_end(),
            wanted: Vec::new(),
            wanted_set: HashSet::new(),
            overrides: if game { HOST_OVERRIDES.iter().cloned().collect() } else { HashMap::new() },
        }
    }
    fn want(&mut self, a: i64) {
        if self.wanted_set.insert(a) {
            self.wanted.push(a);
        }
    }
}

impl CallEnv for FullEnv {
    fn call(&mut self, target: i64) -> String {
        if let Some(n) = self.overrides.get(&target) {
            return format!("h_{}(c);", n);
        }
        if target < self.base || target >= self.text_end || (target & 3) != 0 {
            return format!("guest_trap(\"branch target outside code\", 0x{:x}ULL);", target as u64);
        }
        self.want(target);
        format!("f_{}(c);", hx(target))
    }
}

/// Reachable instruction addresses of a code-cave function (`entry >= im.orig_text_end()`), staying inside the cave
/// `[im.orig_text_end(), im.text_end())`. Following control flow avoids lifting inline literal pools or trailing zero
/// padding in the cave as code.
fn cave_reachable(im: &Image, entry: i64) -> Vec<i64> {
    let cave_lo = im.orig_text_end();
    let cave_hi = im.text_end();
    let in_cave = |a: i64| cave_lo <= a && a < cave_hi && (a & 3) == 0;
    let mut seen = BTreeSet::new();
    let mut work = Vec::new();
    if in_cave(entry) {
        seen.insert(entry);
        work.push(entry);
    }
    while let Some(pc) = work.pop() {
        let w = im.word(pc);
        let mut push = |a: i64| {
            if in_cave(a) && seen.insert(a) {
                work.push(a);
            }
        };
        let op0 = (w >> 25) & 0xf;
        let mut fallthrough = true;
        if op0 == 10 || op0 == 11 {
            if (w >> 26) & 0x1f == 5 {
                // B (bit 31 == 0) or BL (bit 31 == 1)
                if (w >> 31) & 1 == 0 {
                    let target = pc + sext((w & 0x3ffffff) as i64, 26) * 4;
                    push(target);
                    fallthrough = false;
                }
            } else if (w >> 24) == 0x54 {
                // B.cond
                let target = pc + sext(((w >> 5) & 0x7ffff) as i64, 19) * 4;
                push(target);
            } else if (w >> 25) & 0x3f == 0x1a {
                // CBZ / CBNZ
                let target = pc + sext(((w >> 5) & 0x7ffff) as i64, 19) * 4;
                push(target);
            } else if (w >> 25) & 0x3f == 0x1b {
                // TBZ / TBNZ
                let target = pc + sext(((w >> 5) & 0x3fff) as i64, 14) * 4;
                push(target);
            } else if (w >> 25) == 0x6b {
                // BR (opc == 0), BLR (opc == 1), RET (opc == 2)
                let opc = (w >> 21) & 0xf;
                if opc == 0 || opc == 2 {
                    fallthrough = false;
                }
            } else if w & 0xffe0001f == 0xd4200000 {
                // BRK
                fallthrough = false;
            }
        }
        if fallthrough {
            push(pc + 4);
        }
    }
    seen.into_iter().collect()
}

const TAILS: [&str; 7] = ["return;", "goto", "{ jt", "{ f_", "{ imp_", "{ h_", "{ fl_out"];

struct Ctx<'a> {
    im: &'a Image,
    starts: &'a [i64],
    eh: &'a EhInfo,
}

/// One function: (text, instruction count, words not translated, [(pad, entry)], (br sites, decoded sites, cases from the
/// tables))
fn lift_function(cx: &Ctx, plt: &mut Plt, env: &mut FullEnv, entry: i64) -> (String, usize, usize, Vec<(i64, i64)>, (usize, usize, bool)) {
    let im = cx.im;
    let is_cave = entry >= im.orig_text_end();
    if !is_cave {
        if let Some((sym, shndx, value)) = plt.entry(im, entry) {
            // a PLT stub: a jump to the function it binds, or to the host import
            if shndx != 0 {
                env.want(im.base + value as i64);
                return (format!("void f_{}(Ctx *c) {{ f_{}(c); }}", hx(entry), hx(im.base + value as i64)), 0, 0, vec![], (0, 0, false));
            }
            return (format!("void f_{}(Ctx *c) {{ host_import(c, {}); }}", hx(entry), sym), 0, 0, vec![], (0, 0, false));
        }
    }
    let (end, f, lines, bad) = if is_cave {
        let pcs = cave_reachable(im, entry);
        let mut f = Fn::new(im.orig_text_end(), im.text_end());
        f.fl = super::local_flags();
        let (lines, bad) = lift_pcs(im, env, &mut f, &pcs, |_, _| None);
        (im.text_end(), f, lines, bad)
    } else {
        let end = extent(cx.starts, entry, im.orig_text_end());
        let mut f = Fn::new(entry, end);
        f.fl = super::local_flags();
        let (lines, bad) = lift_lines(im, env, &mut f, |_, _| None);
        (end, f, lines, bad)
    };
    let pads: &[i64] = if is_cave {
        &[]
    } else {
        let lo = cx.eh.pads.partition_point(|&p| p < entry);
        let hi = cx.eh.pads.partition_point(|&p| p < end);
        &cx.eh.pads[lo..hi]
    };
    let catcher = !is_cave && cx.eh.catchers.contains(&entry);
    let two = !pads.is_empty() || catcher;
    let e = hx(entry);
    let mut out = String::with_capacity(lines.len() * 64);
    out += &format!(
        "void {}_{}(Ctx *c{}) {{\n  c->fn = 0x{}ULL;",
        if two { "u" } else { "f" },
        e,
        if two { ", uint64_t rp" } else { "" },
        e
    );
    if f.fl {
        out += "\n  RcFlags fl = {c->N, c->Z, c->C, c->V};";
    }
    let spill = if f.fl { "fl_out(c, &fl); " } else { "" };
    if f.has_br {
        out += "\n  uint64_t jt = 0;";
    }
    if !pads.is_empty() {
        out += "\n  if (rp) switch (rp) {";
        for lp in pads {
            out += &format!("\n  case 0x{}ULL: goto L_{};", hx(*lp), hx(*lp));
        }
        out += "\n  default: guest_trap(\"resume at an address that is not a landing pad of this function\", rp); }";
    }
    if is_cave && lines.first().is_some_and(|(pc, _)| *pc != entry) {
        out += &format!("\n  goto L_{};", e);
    }
    let falls = !is_cave
        && end < im.orig_text_end()
        && lines.last().is_some_and(|(_, last)| !TAILS.iter().any(|t| last.starts_with(t)));
    let census = if !is_cave && fps::census_on() { fps::sites(im, entry, end) } else { Vec::new() };
    let mut lines = lines;
    let lifted = if f.has_br { lines.clone() } else { Vec::new() };
    let listed = &im.fps_counters;
    if !is_cave && lines.iter().any(|(pc, _)| listed.contains(pc)) {
        for s in fps::sites(im, entry, end).into_iter().filter(|s| listed.contains(&s.store)) {
            let i = ((s.op - entry) / 4) as usize;
            lines[i].1 = fps::patch_op(&s, &lines[i].1).unwrap_or_else(|e| panic!("{}", e));
        }
    }
    // the statements the frame counters edited are taken as unknown by the decoder (the only edits of main here)
    let tables = if f.has_br && !is_cave {
        let edited: HashSet<i64> = lines.iter().zip(&lifted).filter(|(a, b)| a.1 != b.1).map(|(a, _)| a.0).collect();
        super::jumptable::decode(im, entry, &lines, &edited, pads)
    } else {
        super::jumptable::Tables { sites: 0, decoded: 0, targets: None }
    };
    for (pc, stmt) in &lines {
        match census.iter().find(|s| s.store == *pc) {
            Some(s) => {
                let (v, code) = match s.kind {
                    fps::Kind::Int { size, .. } | fps::Kind::IntReg { size } => (format!("c->x[{}]", s.src), size),
                    _ => (format!("(uint64_t)c->v[{}].w[0]", s.src), 0),
                };
                out += &format!("\nL_{}: fps_census(c, 0x{}ULL, c->x[{}] + (uint64_t){}LL, {}, {}); {}", hx(*pc), hx(*pc), s.base, s.off, v, code, stmt)
            }
            None => out += &format!("\nL_{}: {}", hx(*pc), stmt),
        }
    }
    if falls {
        out += &format!("\n  {}f_{}(c); return;", spill, hx(end));
    } else {
        out += &format!("\n  {}return;", spill);
    }
    if f.has_br {
        out += "\nL_dispatch: switch (jt) {";
        let cases: Vec<i64> = match &tables.targets {
            Some(t) => t.iter().cloned().collect(),
            None => lines.iter().map(|l| l.0).collect(),
        };
        for pc in cases {
            out += &format!("\n  case 0x{}ULL: goto L_{};", hx(pc), hx(pc));
        }
        out += &format!("\n  default: {}call_indirect(c, jt); return; }}", spill);
    }
    out += "\n}";
    if two {
        let body = if catcher {
            format!("nro_catch_call(c, u_{});", e)
        } else {
            format!("u_{}(c, 0);", e)
        };
        out += &format!("\nvoid f_{}(Ctx *c) {{ {} }}", e, body);
    }
    if falls {
        env.want(end);
    }
    let n = lines.len();
    let jt = (tables.sites, tables.decoded, tables.targets.is_some());
    (out, n, bad.len(), pads.iter().map(|&lp| (lp, entry)).collect(), jt)
}

/// lift every function of main into outdir.
pub fn lift_main(im: &Image, outdir: &Path, log: &mut dyn FnMut(String)) -> Result<(), String> {
    let t0 = std::time::Instant::now();
    let el = || t0.elapsed().as_secs_f64();
    let info = parse_main_eh(im, log)?;
    let mut set: HashSet<i64> = im.compute_starts().into_iter().collect();
    set.extend(info.starts.iter().cloned());
    set.extend(info.fde_starts.iter().cloned());
    let mut starts: Vec<i64> = set.into_iter().collect();
    starts.sort_unstable();
    log(format!("function entries: {}  ({:.0}s)", starts.len(), el()));
    fs::create_dir_all(outdir).map_err(|e| format!("{}: {}", outdir.display(), e))?;
    let cx = Ctx {
        im,
        starts: &starts,
        eh: &info,
    };
    let mut known: HashSet<i64> = starts.iter().cloned().collect();
    let mut pending: Vec<i64> = starts.clone();
    let mut all_funcs: Vec<i64> = Vec::new();
    let (mut total, mut bad) = (0usize, 0usize);
    let in_text = |a: i64| im.base <= a && a < im.text_end() && (a & 3) == 0;
    while !pending.is_empty() {
        pending.sort_unstable();
        let results: Vec<(usize, usize, Vec<i64>)> = pending
            .par_chunks(400)
            .map(|part| {
                let (mut plt, mut env) = (Plt::new(), FullEnv::new(im, im.game));
                let (mut n, mut b) = (0, 0);
                for &a in part {
                    let (_, k, kb, _, _) = lift_function(&cx, &mut plt, &mut env, a);
                    n += k;
                    b += kb;
                }
                (n, b, env.wanted)
            })
            .collect();
        let mut new: HashSet<i64> = HashSet::new();
        for (n, b, wanted) in results {
            total += n;
            bad += b;
            new.extend(wanted.into_iter().filter(|w| !known.contains(w) && in_text(*w)));
        }
        all_funcs.extend(pending.iter().cloned());
        log(format!(
            "discovery: {} functions, {} extra branch targets  ({:.0}s)",
            pending.len(),
            new.len(),
            el()
        ));
        known.extend(new.iter().cloned());
        pending = new.into_iter().collect();
    }
    all_funcs.sort_unstable();
    if !im.fps_counters.is_empty() {
        // every address of fps_counters.txt must be a site the patch finds (a typo, or a site whose form changed, fails here)
        let listed = &im.fps_counters;
        let found: HashSet<i64> = all_funcs
            .par_iter()
            .filter(|&&a| a < im.orig_text_end())
            .flat_map_iter(|&a| fps::sites(im, a, extent(&starts, a, im.orig_text_end())).into_iter().map(|s| s.store).filter(|s| listed.contains(s)))
            .collect();
        let mut missing: Vec<String> = listed.iter().filter(|a| !found.contains(a)).map(|a| hx(*a)).collect();
        if !missing.is_empty() {
            missing.sort();
            return Err(format!("fps_counters.txt: not a counter site of main: {}", missing.join(" ")));
        }
        log(format!("fps counters: {} sites move by the game time due above 60 fps (lifter/fps_counters.txt of the game)", listed.len()));
    }
    const BUCKET: i64 = 0xC000; // one output file per 48 KB of guest code: file contents stay stable across runs
    let mut buckets: BTreeMap<i64, Vec<i64>> = BTreeMap::new();
    for &a in &all_funcs {
        buckets.entry((a - im.base) / BUCKET).or_default().push(a);
    }
    let jobs: Vec<(String, Vec<i64>)> = buckets.into_iter().map(|(b, e)| (format!("c_{:04x}.c", b), e)).collect();
    let written: Vec<Result<(String, bool, Vec<(i64, i64)>, [usize; 4]), String>> = jobs
        .par_iter()
        .map(|(name, entries)| {
            let (mut plt, mut env) = (Plt::new(), FullEnv::new(im, im.game));
            let mut texts = Vec::with_capacity(entries.len());
            let mut resume = Vec::new();
            let mut jt = [0usize; 4];
            for &a in entries {
                let (t, _, _, r, (sites, decoded, ok)) = lift_function(&cx, &mut plt, &mut env, a);
                texts.push(t);
                resume.extend(r);
                jt = [jt[0] + sites, jt[1] + decoded, jt[2] + (sites > 0) as usize, jt[3] + ok as usize];
            }
            let content = format!(
                "/* generated by recomp_eh.py -- do not edit */\n#include \"runtime.h\"\n#include \"rt_ext.h\"\n#include \"funcs.h\"\n\n{}\n",
                texts.join("\n\n")
            );
            let changed = crate::util::write_if_changed(&outdir.join(name), content.as_bytes()).map_err(|e| format!("{}: {}", name, e))?;
            Ok((name.clone(), changed, resume, jt))
        })
        .collect();
    let (mut files, mut changed, mut resume, mut jt) = (Vec::new(), 0, Vec::new(), [0usize; 4]);
    for r in written {
        let (name, ch, res, j) = r?;
        files.push(name);
        changed += ch as usize;
        resume.extend(res);
        for k in 0..4 {
            jt[k] += j[k];
        }
    }
    // a pad lifted twice (it is also a branch target lifted on its own): the outer function
    resume.sort_unstable();
    let mut first: BTreeMap<i64, i64> = BTreeMap::new();
    for (lp, e) in resume {
        first.entry(lp).or_insert(e);
    }
    let all_set: HashSet<i64> = all_funcs.iter().cloned().collect();
    let catchers: HashSet<i64> = info.catchers.iter().filter(|c| all_set.contains(c)).cloned().collect();
    let mut f = String::from("/* generated by recomp_eh.py -- do not edit */\n");
    f += "void nro_catch_call(Ctx *c, void (*body)(Ctx *, uint64_t));\n";
    for a in &all_funcs {
        f += &format!("void f_{}(Ctx *c);\n", hx(*a));
    }
    if im.game {
        let mut ov: Vec<&str> = HOST_OVERRIDES.iter().map(|o| o.1).collect();
        ov.sort_unstable();
        ov.dedup();
        for n in ov {
            f += &format!("void h_{}(Ctx *c);\n", n);
        }
    }
    let mut us: Vec<i64> = first
        .values()
        .cloned()
        .chain(catchers.iter().cloned())
        .collect::<HashSet<_>>()
        .into_iter()
        .collect();
    us.sort_unstable();
    for a in us {
        f += &format!("void u_{}(Ctx *c, uint64_t rp);\n", hx(a));
    }
    if !im.fps_counters.is_empty() {
        // games/standin/runtime/game_shim_eh.c; without counters (a stand-in) funcs.h has none of them
        f += "uint32_t fps_ci(Ctx *c, uint64_t key, uint64_t field, uint32_t wb, int k, int sign);\n";
        f += "int fps_cf(Ctx *c, uint64_t key, uint64_t field, float w, int sign);\n";
        f += "float fps_fs(Ctx *c, uint64_t key, uint64_t field);\n";
    }
    if fps::census_on() {
        // the census build: every counter site reports its store (games/standin/runtime/game_shim_eh.c), and the list of the sites
        f += "void fps_census(Ctx *c, uint64_t site, uint64_t field, uint64_t v, int code);\n";
        let mut t = String::from("# store function load op kind field (lifter/fps.rs; SBBUILD_FPS_CENSUS=1)\n");
        for &a in &all_funcs {
            if a >= im.orig_text_end() {
                continue;
            }
            for s in fps::sites(im, a, extent(&starts, a, im.orig_text_end())) {
                let k = match s.kind {
                    fps::Kind::Int { size, delta } => format!("int{}{:+}", size * 8, delta),
                    fps::Kind::IntReg { size } => format!("int{}+reg", size * 8),
                    fps::Kind::F1 { delta } => format!("f32{:+}", delta),
                    fps::Kind::FReg => "f32+reg".to_string(),
                };
                t += &format!("{} {} {} {} {} [x{} {:+}]\n", hx(s.store), hx(a), hx(s.load), hx(s.op), k, s.base, s.off);
            }
        }
        fs::write(outdir.join("fps_sites.txt"), t).map_err(|e| e.to_string())?;
        log(format!("fps census: every counter site reports its store (fps_sites.txt)"));
    }
    fs::write(outdir.join("funcs.h"), f).map_err(|e| e.to_string())?;
    let mut t = String::from("/* generated by recomp_eh.py -- do not edit */\n#include \"runtime.h\"\n#include \"funcs.h\"\n\n");
    t += "const FnEntry fn_table[] = {\n";
    for a in &all_funcs {
        t += &format!("  {{ 0x{}ULL, f_{} }},\n", hx(*a), hx(*a));
    }
    t += &format!("}};\nconst int fn_table_count = {};\n", all_funcs.len());
    t += "\n/* landing pad -> the function to call as fn(c, landing pad); sorted by address */\n";
    t += "typedef struct { uint64_t lp; void (*fn)(Ctx *, uint64_t); } NroResume;\n";
    t += "const NroResume resume_table_main[] = {\n";
    for (lp, e) in &first {
        t += &format!("  {{ 0x{}ULL, u_{} }},\n", hx(*lp), hx(*e));
    }
    t += &format!("  {{ 0, 0 }}\n}};\nconst int resume_count_main = {};\n", first.len());
    fs::write(outdir.join("table.c"), t).map_err(|e| e.to_string())?;
    fs::write(outdir.join("imports.c"), imports_c(im)).map_err(|e| e.to_string())?;
    let mut keep: HashSet<String> = files.iter().cloned().collect();
    keep.insert("table.c".into());
    keep.insert("imports.c".into());
    if let Ok(rd) = fs::read_dir(outdir) {
        for e in rd.flatten() {
            let n = e.file_name().to_string_lossy().to_string();
            if n.ends_with(".c") && !keep.contains(&n) {
                let _ = fs::remove_file(e.path());
            }
        }
    }
    let missing = info.pads.iter().filter(|lp| !first.contains_key(lp)).count();
    log(format!(
        "functions: {}   files: {} ({} rewritten)   instructions: {}   not translated: {}   ({:.0}s)",
        all_funcs.len(),
        files.len(),
        changed,
        total,
        bad,
        el()
    ));
    log(format!(
        "jump tables: {} of {} br sites decoded; {} of {} functions with a br switch over their tables' targets only, {} keep every instruction{}",
        jt[1],
        jt[0],
        jt[3],
        jt[2],
        jt[2] - jt[3],
        if super::jumptable::on() { "" } else { " (SBBUILD_JUMP_TABLES=0)" }
    ));
    log(format!(
        "resume entries: {} landing pads ({} pads of the tables are in no lifted function), {} functions through nro_catch_call",
        first.len(),
        missing,
        catchers.len()
    ));
    Ok(())
}

/// every dynamic symbol by index: name, and whether this module defines it
fn imports_c(im: &Image) -> String {
    let nsym = (im.strtab - im.symtab) / 24;
    let mut f = String::from("/* generated by recomp.py -- do not edit */\n#include \"runtime.h\"\n\nconst DynSym dyn_syms[] = {\n");
    for i in 0..nsym {
        let (name_off, _, shndx, value) = im.sym(i);
        f += &format!("  {{ \"{}\", 0x{:x}ULL, {} }},\n", im.sym_name(name_off), value, if shndx != 0 { 1 } else { 0 });
    }
    f += &format!("}};\nconst int dyn_sym_count = {};\n", nsym);
    f
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::util::hex;
    use sha2::{Digest, Sha256};

    /// the committed stand-in main (testdata/fake_main) as `sbbuild nso2elf` and `sbbuild lift --no-patches` make it: the
    /// conversion's report and ELF, every file of the lift and the counts it logs
    #[test]
    fn lift_fake_main() {
        assert!(!fps::census_on(), "SBBUILD_FPS_CENSUS=1 adds the census to the lift: run the tests without it");
        let nso = fs::read(Path::new(env!("CARGO_MANIFEST_DIR")).join("testdata/fake_main/main.nso")).unwrap();
        let c = crate::nso::nso2elf(&nso).unwrap();
        let mut m = format!("{}\n{}  main.elf\n", c.report.join("\n"), hex(&Sha256::digest(&c.elf)));
        let dir = std::env::temp_dir().join(format!("sbbuild-lift-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let mut log = Vec::new();
        lift_main(&Image::main(c.elf), &dir, &mut |l| log.push(l)).unwrap();
        let mut names: Vec<String> = fs::read_dir(&dir).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
        names.sort();
        for n in names {
            m += &format!("{}  {}\n", hex(&Sha256::digest(fs::read(dir.join(&n)).unwrap())), n);
        }
        for l in &log {
            // without the "(3s)" each step took
            let t = match l.rfind(" (") {
                Some(i) if l.ends_with("s)") && l[i + 2..l.len() - 2].bytes().all(|b| b.is_ascii_digit()) => l[..i].trim_end(),
                _ => l,
            };
            m += t;
            m += "\n";
        }
        if fs::read_to_string(crate::golden::path("lift_main.txt")).map_or(false, |g| g == m) || std::env::var_os("SBBUILD_BLESS").is_some() {
            let _ = fs::remove_dir_all(&dir);
        } else {
            eprintln!("{}the lift is kept in {}: diff -r it with an older build's `sbbuild lift <ELF> <dir> --no-patches`", m, dir.display());
        }
        crate::golden::check("lift_main.txt", &m);
    }

    #[test]
    fn lift_code_cave_hooks_and_literal_pool() {
        let nso = fs::read(Path::new(env!("CARGO_MANIFEST_DIR")).join("testdata/fake_main/main.nso")).unwrap();
        let mut elf = crate::nso::nso2elf(&nso).unwrap().elf;
        let orig_im = Image::main(elf.clone());
        let orig_starts = orig_im.compute_starts();
        // Pick a real function in fake_main with room for a mid-function B detour
        let hook_fn = *orig_starts
            .iter()
            .find(|&&a| extent(&orig_starts, a, orig_im.orig_text_end()) - a >= 0x20)
            .expect("fake_main function with >= 0x20 bytes");
        let hook_pc = hook_fn + 8;
        let mid_return = hook_pc + 4;
        let base = orig_im.base;
        let cave1 = orig_im.orig_text_end(); // 0x7100018a30
        let cave2_pre = cave1 + 0xd0; // backward-branch target before cave2_entry
        let cave2_entry = cave2_pre + 12; // tests `goto L_<entry>;` when reachable PCs start before entry

        let enc_b = |pc: i64, dst: i64| -> u32 { 0x14000000 | ((((dst - pc) >> 2) as u32) & 0x03ffffff) };
        let enc_bl = |pc: i64, dst: i64| -> u32 { 0x94000000 | ((((dst - pc) >> 2) as u32) & 0x03ffffff) };
        let enc_cbz_x = |rt: u32, pc: i64, dst: i64| -> u32 { 0xb4000000 | (((((dst - pc) >> 2) as u32) & 0x7ffff) << 5) | rt };
        let enc_cbnz_x = |rt: u32, pc: i64, dst: i64| -> u32 { 0xb5000000 | (((((dst - pc) >> 2) as u32) & 0x7ffff) << 5) | rt };
        let enc_ldr_s_lit = |rt: u32, pc: i64, dst: i64| -> u32 { 0x1c000000 | (((((dst - pc) >> 2) as u32) & 0x7ffff) << 5) | rt };

        // Cave 1 at cave1:
        //   +0x00: cbz x0, +0x18 (skip over inline literal pool)
        //   +0x04: b +0x18 (also skips over inline literal pool)
        //   +0x08..+0x14: inline literal pool (float 1.0f, bogus out-of-range B, bogus out-of-range BL, bogus mrs tpidr)
        //   +0x18: ldr s0, [pc, #-0x10] (loads float 1.0f from +0x08)
        //   +0x1c: bl cave2_entry
        //   +0x20: b mid_return (tail-call back into mid-function in original .text)
        let lit_float = cave1 + 0x08;
        let lit_tpidr = cave1 + 0x14;
        let cave1_words: [u32; 9] = [
            enc_cbz_x(0, cave1 + 0x00, cave1 + 0x18),
            enc_b(cave1 + 0x04, cave1 + 0x18),
            0x3f800000, // 1.0f (data)
            0x14ffffff, // looks like B way outside .text (data: must not be lifted)
            0x94ffffff, // looks like BL way outside .text (data: must not be lifted)
            0xd53bd040, // looks like mrs x0, tpidr_el0 (data: must not be lifted)
            enc_ldr_s_lit(0, cave1 + 0x18, lit_float),
            enc_bl(cave1 + 0x1c, cave2_entry),
            enc_b(cave1 + 0x20, mid_return),
        ];
        // Cave 2 at cave2_pre (after a zero gap from cave1+0x24..cave2_pre):
        //   cave2_pre+0: add x0, x0, #7
        //   cave2_pre+4: mrs x1, tpidr_el0  (reachable)
        //   cave2_pre+8: ret
        //   cave2_entry+0: cbnz x0, cave2_pre
        //   cave2_entry+4: mov w0, #99
        //   cave2_entry+8: ret
        let cave2_words: [u32; 6] = [
            0x91001c00, // add x0, x0, #7
            0xd53bd041, // mrs x1, tpidr_el0
            0xd65f03c0, // ret
            enc_cbnz_x(0, cave2_entry, cave2_pre),
            0x52800c60, // movz w0, #99
            0xd65f03c0, // ret
        ];
        let to_bytes = |ws: &[u32]| -> Vec<u8> { ws.iter().flat_map(|w| w.to_le_bytes()).collect() };
        let mods: Vec<crate::pchtxt::Mod> = vec![(
            "cave.pchtxt".into(),
            "Code Cave".into(),
            vec![
                (hook_pc - base, enc_b(hook_pc, cave1).to_le_bytes().to_vec(), "cave.pchtxt:1".into()),
                (cave1 - base, to_bytes(&cave1_words), "cave.pchtxt:2".into()),
                (cave2_pre - base, to_bytes(&cave2_words), "cave.pchtxt:3".into()),
            ],
        )];
        crate::pchtxt::apply(&mut elf, &mods, &mut |_| {}).unwrap();

        let im = Image::main(elf);
        assert_eq!(im.orig_text_size, orig_im.orig_text_size);
        assert_eq!(im.text_size, (cave2_entry + 12) - base);

        let dir = std::env::temp_dir().join(format!("sbbuild-cave-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let mut log = Vec::new();
        lift_main(&im, &dir, &mut |l| log.push(l)).unwrap();

        // Zero unimplemented words (literal pool and zero gap were not lifted as instructions)
        assert!(log.iter().any(|l| l.contains("not translated: 0")), "unexpected unimpl in log: {:?}", log);
        let funcs_h = fs::read_to_string(dir.join("funcs.h")).unwrap();
        assert!(funcs_h.contains(&format!("void f_{}(Ctx *c);", hx(cave1))));
        assert!(funcs_h.contains(&format!("void f_{}(Ctx *c);", hx(cave2_entry))));
        assert!(funcs_h.contains(&format!("void f_{}(Ctx *c);", hx(mid_return))));

        // Inspect lifted C for cave1 and cave2_entry
        let mut all_c = String::new();
        for e in fs::read_dir(&dir).unwrap().flatten() {
            let n = e.file_name().to_string_lossy().into_owned();
            if n.starts_with("c_") && n.ends_with(".c") {
                all_c += &fs::read_to_string(e.path()).unwrap();
            }
        }
        // Cave 1 skips the literal pool labels, loads lit_float via rdv, calls cave2_entry, and jumps back to mid_return
        assert!(!all_c.contains(&format!("L_{}:", hx(lit_float))));
        assert!(!all_c.contains(&format!("L_{}:", hx(lit_tpidr))));
        assert!(all_c.contains(&format!("rdv(0x{}ULL, 4)", hx(lit_float))));
        assert!(all_c.contains(&format!("f_{}(c);", hx(cave2_entry))));
        assert!(all_c.contains(&format!("f_{}(c); return; }}", hx(mid_return))));
        // Original .text functions stop at orig_text_end (never bleed into cave1)
        assert_eq!(all_c.matches(&format!("L_{}:", hx(cave1))).count(), 1);
        // Cave 2 emits `goto L_<cave2_entry>;` because cave2_pre < cave2_entry is reachable
        let cave2_pos = all_c.find(&format!("void f_{}(Ctx *c)", hx(cave2_entry))).expect("cave2_entry lifted");
        let cave2_body = &all_c[cave2_pos..all_c.len().min(cave2_pos + 600)];
        assert!(cave2_body.contains(&format!("goto L_{};", hx(cave2_entry))), "missing entry jump in {}", cave2_body);
        assert!(cave2_body.contains(&format!("L_{}:", hx(cave2_pre))));

        let _ = fs::remove_dir_all(&dir);
    }
}
