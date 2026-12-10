//! A `.nup` package (https://github.com/a55uka/nup, SPEC.md): the player's own game, unencrypted, in one file that can
//! hold the base game with its updates and DLC. It needs no keys: verify reads it as it is, and convert writes its exefs
//! and romfs into targets/, as for an extracted dump folder or an NSP/XCI.

use crate::game::{EXEFS, TITLE_BASE_ID, TITLE_MASK};
use sha2::{Digest, Sha256};
use std::collections::BTreeMap;
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::Arc;

const SUPER_SIZE: usize = 0x80;
const PKG_SIZE: usize = 0x40;
const DIR_SIZE: usize = 0x18;
const FILE_SIZE: usize = 0x50;
const NONE: u32 = 0xFFFF_FFFF;
const KIND_BASE: u8 = 0;
const KIND_UPDATE: u8 = 1;
const STANDALONE_UPDATE: u8 = 0x01;

/// True if `path` has a `.nup` extension (case-insensitive).
pub fn is_nup_file(path: &Path) -> bool {
    path.extension()
        .and_then(|e| e.to_str())
        .map(|e| e.eq_ignore_ascii_case("nup"))
        .unwrap_or(false)
}

/// One file of a package: where its bytes are in the `.nup`, and how they are stored.
#[derive(Clone)]
pub struct Entry {
    src: Arc<PathBuf>,
    pub size: u64,
    extent_offset: u64,
    extent_size: u64,
    sha256: [u8; 32],
    zstd: bool,
}

impl Entry {
    /// stream the file's bytes (decompressed) into `out`, checking its SHA-256 on the way
    pub fn copy_to(&self, out: &mut dyn Write) -> Result<(), String> {
        let name = || self.src.display().to_string();
        let mut f = File::open(self.src.as_path()).map_err(|e| format!("{}: {}", name(), e))?;
        f.seek(SeekFrom::Start(self.extent_offset)).map_err(|e| format!("{}: {}", name(), e))?;
        let extent = f.take(self.extent_size);
        let mut h = Sha256::new();
        let mut buf = vec![0u8; 1 << 20];
        let mut done = 0u64;
        let mut pump = |r: &mut dyn Read| -> Result<(), String> {
            loop {
                let n = r.read(&mut buf).map_err(|e| format!("{}: {}", name(), e))?;
                if n == 0 {
                    return Ok(());
                }
                done += n as u64;
                if done > self.size {
                    return Err(format!("{}: a file is longer than its record says (corrupt package)", name()));
                }
                h.update(&buf[..n]);
                out.write_all(&buf[..n]).map_err(|e| e.to_string())?;
            }
        };
        if self.zstd {
            let mut d = ruzstd::decoding::StreamingDecoder::new(extent).map_err(|e| format!("{}: zstd: {}", name(), e))?;
            pump(&mut d)?;
        } else {
            let mut r = extent;
            pump(&mut r)?;
        }
        if done != self.size || h.finalize().as_slice() != self.sha256 {
            return Err(format!("{}: a file's contents do not match its SHA-256 (corrupt or cut-short package)", name()));
        }
        Ok(())
    }

    pub fn read(&self) -> Result<Vec<u8>, String> {
        let mut v = Vec::with_capacity(self.size as usize);
        self.copy_to(&mut v)?;
        Ok(v)
    }

    pub fn sha256_hex(&self) -> String {
        crate::util::hex(&self.sha256)
    }
}

/// A package record of a `.nup`: the base game, an update or a DLC, with its exefs and romfs files.
pub struct Package {
    pub title_id: u64,
    pub version: u32,
    pub kind: u8,
    pub flags: u8,
    pub exefs: BTreeMap<String, Entry>,
    pub romfs: BTreeMap<String, Entry>,
}

fn u32_at(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes(b[o..o + 4].try_into().unwrap())
}
fn u64_at(b: &[u8], o: usize) -> u64 {
    u64::from_le_bytes(b[o..o + 8].try_into().unwrap())
}

/// Read a `.nup`'s superblock and table of contents (SPEC.md 2 and 3); file contents are read later, only when needed.
pub fn read_packages(path: &Path) -> Result<Vec<Package>, String> {
    let name = path.display();
    let bad = |what: &str| format!("{}: not a valid .nup package ({})", name, what);
    let mut f = File::open(path).map_err(|e| format!("{}: {}", name, e))?;
    let file_len = f.metadata().map_err(|e| format!("{}: {}", name, e))?.len();
    let mut sb = [0u8; SUPER_SIZE];
    f.read_exact(&mut sb).map_err(|_| bad("too small"))?;
    if &sb[..3] != b"NUP" {
        return Err(bad("no NUP magic"));
    }
    if sb[3] != 1 {
        return Err(format!("{}: NUP format version {} is newer than this setup reads (1)", name, sb[3]));
    }
    let header_size = u16::from_le_bytes([sb[4], sb[5]]) as u64;
    let (toc_off, toc_size, blob_off, size) = (u64_at(&sb, 0x08), u64_at(&sb, 0x10), u64_at(&sb, 0x38), u64_at(&sb, 0x40));
    let (pkg_count, flags) = (u32_at(&sb, 0x48) as usize, u32_at(&sb, 0x4C));
    if header_size < SUPER_SIZE as u64 || toc_off != header_size || blob_off % 16 != 0 || toc_off.checked_add(toc_size).map_or(true, |e| e > blob_off) {
        return Err(bad("bad header"));
    }
    if size != file_len {
        return Err(format!(
            "{}: the file is {} bytes, its header says {} (cut short while copying?)",
            name, file_len, size
        ));
    }
    if flags != 0 || pkg_count == 0 {
        return Err(bad("unknown header flags, or no packages"));
    }
    if toc_size > 1 << 31 {
        return Err(bad("table of contents too large"));
    }
    let mut toc = vec![0u8; toc_size as usize];
    f.seek(SeekFrom::Start(toc_off)).map_err(|e| format!("{}: {}", name, e))?;
    f.read_exact(&mut toc).map_err(|_| bad("table of contents cut short"))?;
    if Sha256::digest(&toc).as_slice() != &sb[0x18..0x38] {
        return Err(bad("table of contents SHA-256 mismatch"));
    }
    if toc.len() < 0x30 || &toc[..4] != b"TOC\x01" || u32_at(&toc, 4) as usize != pkg_count {
        return Err(bad("bad table of contents"));
    }
    let (dir_count, file_count) = (u64_at(&toc, 0x08) as usize, u64_at(&toc, 0x10) as usize);
    let (pool_off, pool_size) = (u64_at(&toc, 0x18) as usize, u64_at(&toc, 0x20) as usize);
    let dirs_at = 0x30 + pkg_count * PKG_SIZE;
    let files_at = dir_count
        .checked_mul(DIR_SIZE)
        .and_then(|n| n.checked_add(dirs_at))
        .ok_or_else(|| bad("bad counts"))?;
    let children_at = file_count
        .checked_mul(FILE_SIZE)
        .and_then(|n| n.checked_add(files_at))
        .ok_or_else(|| bad("bad counts"))?;
    if children_at > toc.len() || pool_off.checked_add(pool_size).map_or(true, |e| e > toc.len()) {
        return Err(bad("records outside the table of contents"));
    }
    let pool = &toc[pool_off..pool_off + pool_size];
    let name_of = |rec: &[u8]| -> Result<String, String> {
        let (o, l) = (u32_at(rec, 0) as usize, u32_at(rec, 4) as usize);
        let s = pool.get(o..o.saturating_add(l)).ok_or_else(|| bad("name outside the string pool"))?;
        let s = std::str::from_utf8(s).map_err(|_| bad("a name is not UTF-8"))?;
        // names are labels, never paths (SPEC.md 6.1)
        if s.is_empty() || s == "." || s == ".." || s.contains(['/', '\\', '\0']) || s.contains(':') {
            return Err(format!("{}: unsafe file name {:?} in the package", name, s));
        }
        Ok(s.to_string())
    };
    let src = Arc::new(path.to_path_buf());
    let dir_rec = |i: usize| &toc[dirs_at + i * DIR_SIZE..dirs_at + (i + 1) * DIR_SIZE];
    let file_entry = |i: usize| -> Result<Entry, String> {
        let r = &toc[files_at + i * FILE_SIZE..files_at + (i + 1) * FILE_SIZE];
        let (fsize, ext_off, ext_size, codec) = (u64_at(r, 0x08), u64_at(r, 0x10), u64_at(r, 0x18), r[0x40]);
        if codec > 1 {
            return Err(format!("{}: compression {} is not one this setup reads (raw or zstd)", name, codec));
        }
        if ext_size > 0 && (ext_off < blob_off || ext_off.checked_add(ext_size).map_or(true, |e| e > file_len)) {
            return Err(bad("a file's data lies outside the package"));
        }
        if codec == 0 && ext_size != fsize {
            return Err(bad("a stored file's size does not match"));
        }
        Ok(Entry {
            src: src.clone(),
            size: fsize,
            extent_offset: ext_off,
            extent_size: ext_size,
            sha256: r[0x20..0x40].try_into().unwrap(),
            zstd: codec == 1,
        })
    };
    // every file below dir `d`, as "a/b/c" paths
    let walk = |d: u32| -> Result<BTreeMap<String, Entry>, String> {
        let mut out = BTreeMap::new();
        let mut stack: Vec<(usize, String, usize)> = vec![(d as usize, String::new(), 0)];
        while let Some((di, prefix, depth)) = stack.pop() {
            if di >= dir_count || depth > 64 {
                return Err(bad("bad directory tree"));
            }
            let rec = dir_rec(di);
            let (first, count) = (u32_at(rec, 8) as usize, u32_at(rec, 12) as usize);
            for slot in first..first.saturating_add(count) {
                let at = children_at + slot * 4;
                let node = toc
                    .get(at..at + 4)
                    .map(|b| u32_at(b, 0) as usize)
                    .ok_or_else(|| bad("child outside the table"))?;
                if node < dir_count {
                    stack.push((node, format!("{}{}/", prefix, name_of(dir_rec(node))?), depth + 1));
                } else if node - dir_count < file_count {
                    let fi = node - dir_count;
                    let rec = &toc[files_at + fi * FILE_SIZE..files_at + (fi + 1) * FILE_SIZE];
                    out.insert(format!("{}{}", prefix, name_of(rec)?), file_entry(fi)?);
                } else {
                    return Err(bad("child outside the table"));
                }
            }
        }
        Ok(out)
    };
    let mut pkgs = Vec::with_capacity(pkg_count);
    for i in 0..pkg_count {
        let r = &toc[0x30 + i * PKG_SIZE..0x30 + (i + 1) * PKG_SIZE];
        let kind = r[0x18];
        if kind >= 5 {
            return Err(bad("unknown package kind"));
        }
        let sub = |d: u32| if d == NONE { Ok(BTreeMap::new()) } else { walk(d) };
        pkgs.push(Package {
            title_id: u64_at(r, 0),
            version: u32_at(r, 0x14),
            kind,
            flags: r[0x19],
            exefs: sub(u32_at(r, 0x0C))?,
            romfs: sub(u32_at(r, 0x10))?,
        });
    }
    Ok(pkgs)
}

/// The game's program from one or more `.nup` files (the base game, and its update when the update is the build this
/// port handles): its exefs, and its romfs with the update's files over the base's.
pub struct NupSet {
    pub exefs: BTreeMap<String, Entry>,
    pub romfs: BTreeMap<String, Entry>,
    /// what was picked, for the log: "base 0100CF5010FEC000 v0"
    pub picked: String,
}

fn main_build_id(p: &Package) -> Option<String> {
    let main = p.exefs.get("main")?.read().ok()?;
    (main.len() >= 0x54 && &main[..4] == b"NSO0").then(|| crate::util::hex(&main[0x40..0x54]))
}

impl NupSet {
    pub fn open(files: &[PathBuf]) -> Result<Self, String> {
        let mut progs: Vec<Package> = Vec::new();
        let mut others = 0;
        for f in files {
            for p in read_packages(f)? {
                if (p.kind == KIND_BASE || p.kind == KIND_UPDATE) && p.title_id & TITLE_MASK == TITLE_BASE_ID & TITLE_MASK {
                    progs.push(p);
                } else {
                    others += 1;
                }
            }
        }
        if progs.is_empty() {
            return Err(format!(
                "no {:016X} game in the .nup ({} package(s) of other titles or DLC): give the .nup of this game",
                TITLE_BASE_ID, others
            ));
        }
        // the base first, then updates oldest to newest
        progs.sort_by_key(|p| (p.kind, p.version));
        let base = progs.iter().position(|p| p.kind == KIND_BASE);
        // the program whose main is the build this port handles; else the newest, and verify says what it is
        let want = EXEFS.first().and_then(|e| e.3);
        let pick = progs
            .iter()
            .rposition(|p| want.is_some() && main_build_id(p).as_deref() == want)
            .unwrap_or(progs.len() - 1);
        let p = &progs[pick];
        if p.kind == KIND_UPDATE && base.is_none() && p.romfs.is_empty() {
            return Err(format!(
                "the .nup holds only an update of {:016X} (v{}): give the base game's .nup too",
                TITLE_BASE_ID, p.version
            ));
        }
        let mut romfs = BTreeMap::new();
        if p.kind == KIND_UPDATE {
            // an update's tree over the base's (SPEC.md, appendix A: path shadowing)
            if let Some(b) = base {
                romfs.extend(progs[b].romfs.iter().map(|(k, v)| (k.clone(), v.clone())));
            }
        }
        romfs.extend(p.romfs.iter().map(|(k, v)| (k.clone(), v.clone())));
        let kind = match (p.kind, p.flags & STANDALONE_UPDATE != 0) {
            (KIND_BASE, _) => "base",
            (_, true) => "update (standalone)",
            _ => "update",
        };
        Ok(Self {
            exefs: p.exefs.clone(),
            romfs,
            picked: format!("{} {:016X} v{}", kind, p.title_id, p.version),
        })
    }

    /// the same tuple as `setup::romfs_manifest` and `RomFs::manifest`
    pub fn manifest(&self) -> ((usize, u64, String), std::collections::HashMap<String, u64>) {
        let sizes: std::collections::HashMap<String, u64> = self.romfs.iter().map(|(k, v)| (k.clone(), v.size)).collect();
        let mut lines: Vec<Vec<u8>> = sizes.iter().map(|(r, s)| format!("{}\t{}\n", r, s).into_bytes()).collect();
        lines.sort();
        let mut h = Sha256::new();
        for l in &lines {
            h.update(l);
        }
        ((sizes.len(), sizes.values().sum(), crate::util::hex(&h.finalize())), sizes)
    }

    /// write the program's exefs files into `dst`
    pub fn extract_exefs(&self, dst: &Path) -> Result<usize, String> {
        fs::create_dir_all(dst).map_err(|e| format!("{}: {}", dst.display(), e))?;
        for (name, e) in &self.exefs {
            if name.contains('/') {
                continue; // exefs is flat; anything in a subfolder is not a program file
            }
            write_whole(&dst.join(name), e)?;
        }
        Ok(self.exefs.len())
    }

    /// write the romfs into `dst`: a file already there with the right size is kept, so an interrupted run resumes
    pub fn extract_romfs(&self, dst: &Path, on_progress: &mut dyn FnMut(usize, usize, u64, u64)) -> Result<(usize, usize), String> {
        fs::create_dir_all(dst).map_err(|e| format!("{}: {}", dst.display(), e))?;
        let total_bytes: u64 = self.romfs.values().map(|e| e.size).sum();
        let (mut done_bytes, mut written) = (0u64, 0usize);
        for (i, (rel, e)) in self.romfs.iter().enumerate() {
            let to = dst.join(rel);
            if !fs::metadata(&to).map(|m| m.is_file() && m.len() == e.size).unwrap_or(false) {
                write_whole(&to, e)?;
                written += 1;
            }
            done_bytes += e.size;
            on_progress(i + 1, self.romfs.len(), done_bytes, total_bytes);
        }
        Ok((self.romfs.len(), written))
    }
}

/// a file that is either whole or not there: written to `<name>.part`, then renamed
fn write_whole(to: &Path, e: &Entry) -> Result<(), String> {
    if let Some(p) = to.parent() {
        fs::create_dir_all(p).map_err(|err| format!("{}: {}", p.display(), err))?;
    }
    let mut part = to.as_os_str().to_owned();
    part.push(".part");
    let part = PathBuf::from(part);
    {
        let mut out = std::io::BufWriter::new(File::create(&part).map_err(|err| format!("{}: {}", part.display(), err))?);
        e.copy_to(&mut out)?;
        out.flush().map_err(|err| format!("{}: {}", part.display(), err))?;
    }
    fs::rename(&part, to).map_err(|err| format!("{}: {}", to.display(), err))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// a `.nup` laid out as SPEC.md says, written here for the test: each package is (title id, version, kind, exefs
    /// files, romfs files); `zstd` stores every file compressed
    fn build_nup(pkgs: &[(u64, u32, u8, &[(&str, &[u8])], &[(&str, &[u8])])], zstd: bool) -> Vec<u8> {
        struct D {
            name: String,
            children: Vec<u32>,
        }
        let mut dirs: Vec<D> = Vec::new();
        let mut files: Vec<(String, Vec<u8>)> = Vec::new();
        let mut recs = Vec::new();
        // dirs first get their indices, files get theirs; node ids are fixed once the dir count is known
        let mut pending: Vec<(usize, Vec<usize>)> = Vec::new(); // dir index, file indices
        for &(tid, ver, kind, exefs, romfs) in pkgs {
            let root = dirs.len();
            dirs.push(D {
                name: "root".into(),
                children: vec![],
            });
            let mut sub = |name: &str, list: &[(&str, &[u8])]| -> u32 {
                if list.is_empty() {
                    return NONE;
                }
                let d = dirs.len();
                dirs.push(D {
                    name: name.into(),
                    children: vec![],
                });
                let mut idx = Vec::new();
                for (n, b) in list {
                    idx.push(files.len());
                    files.push((n.to_string(), b.to_vec()));
                }
                pending.push((d, idx));
                dirs[root].children.push(d as u32);
                d as u32
            };
            let e = sub("exefs", exefs);
            let r = sub("romfs", romfs);
            recs.push((tid, ver, kind, root as u32, e, r));
        }
        let dc = dirs.len() as u32;
        for (d, idx) in pending {
            dirs[d].children.extend(idx.iter().map(|&i| dc + i as u32));
        }
        let mut pool = Vec::new();
        let mut intern = |s: &str| {
            let o = pool.len() as u32;
            pool.extend_from_slice(s.as_bytes());
            (o, s.len() as u32)
        };
        let toc_len_wo_pool =
            0x30 + pkgs.len() * PKG_SIZE + dirs.len() * DIR_SIZE + files.len() * FILE_SIZE + dirs.iter().map(|d| d.children.len() * 4).sum::<usize>();
        let mut toc = vec![0u8; 0x30];
        toc[..4].copy_from_slice(b"TOC\x01");
        toc[4..8].copy_from_slice(&(pkgs.len() as u32).to_le_bytes());
        toc[8..16].copy_from_slice(&(dirs.len() as u64).to_le_bytes());
        toc[16..24].copy_from_slice(&(files.len() as u64).to_le_bytes());
        for &(tid, ver, kind, root, e, r) in &recs {
            let mut p = [0u8; PKG_SIZE];
            p[0..8].copy_from_slice(&tid.to_le_bytes());
            p[8..12].copy_from_slice(&root.to_le_bytes());
            p[12..16].copy_from_slice(&e.to_le_bytes());
            p[16..20].copy_from_slice(&r.to_le_bytes());
            p[20..24].copy_from_slice(&ver.to_le_bytes());
            p[24] = kind;
            toc.extend_from_slice(&p);
        }
        let mut slot = 0u32;
        for d in &dirs {
            let (o, l) = intern(&d.name);
            let mut r = [0u8; DIR_SIZE];
            r[0..4].copy_from_slice(&o.to_le_bytes());
            r[4..8].copy_from_slice(&l.to_le_bytes());
            r[8..12].copy_from_slice(&slot.to_le_bytes());
            r[12..16].copy_from_slice(&(d.children.len() as u32).to_le_bytes());
            slot += d.children.len() as u32;
            toc.extend_from_slice(&r);
        }
        let stored: Vec<Vec<u8>> = files
            .iter()
            .map(|(_, b)| {
                if zstd {
                    ruzstd::encoding::compress_to_vec(&b[..], ruzstd::encoding::CompressionLevel::Fastest)
                } else {
                    b.clone()
                }
            })
            .collect();
        let toc_size = toc_len_wo_pool + files.iter().map(|(n, _)| n.len()).sum::<usize>() + dirs.iter().map(|d| d.name.len()).sum::<usize>();
        let blob_off = (SUPER_SIZE + toc_size + 15) & !15;
        let mut blob = Vec::new();
        for (i, (n, b)) in files.iter().enumerate() {
            let (o, l) = intern(n);
            let at = blob_off + blob.len();
            blob.extend_from_slice(&stored[i]);
            blob.resize((blob.len() + 15) & !15, 0);
            let mut r = [0u8; FILE_SIZE];
            r[0..4].copy_from_slice(&o.to_le_bytes());
            r[4..8].copy_from_slice(&l.to_le_bytes());
            r[8..16].copy_from_slice(&(b.len() as u64).to_le_bytes());
            r[16..24].copy_from_slice(&(at as u64).to_le_bytes());
            r[24..32].copy_from_slice(&(stored[i].len() as u64).to_le_bytes());
            r[32..64].copy_from_slice(&Sha256::digest(b));
            r[64] = zstd as u8;
            toc.extend_from_slice(&r);
        }
        for d in &dirs {
            for c in &d.children {
                toc.extend_from_slice(&c.to_le_bytes());
            }
        }
        let pool_off = toc.len() as u64;
        toc[0x18..0x20].copy_from_slice(&pool_off.to_le_bytes());
        toc[0x20..0x28].copy_from_slice(&(pool.len() as u64).to_le_bytes());
        toc.extend_from_slice(&pool);
        assert_eq!(toc.len(), toc_size);
        let mut out = vec![0u8; SUPER_SIZE];
        out[..4].copy_from_slice(b"NUP\x01");
        out[4..6].copy_from_slice(&0x80u16.to_le_bytes());
        out[6..8].copy_from_slice(&1u16.to_le_bytes());
        out[8..16].copy_from_slice(&0x80u64.to_le_bytes());
        out[16..24].copy_from_slice(&(toc.len() as u64).to_le_bytes());
        out[0x18..0x38].copy_from_slice(&Sha256::digest(&toc));
        out[0x38..0x40].copy_from_slice(&(blob_off as u64).to_le_bytes());
        out[0x48..0x4C].copy_from_slice(&(pkgs.len() as u32).to_le_bytes());
        out.extend_from_slice(&toc);
        out.resize(blob_off, 0);
        out.extend_from_slice(&blob);
        let size = out.len() as u64;
        out[0x40..0x48].copy_from_slice(&size.to_le_bytes());
        out
    }

    fn nso(build_id: &str) -> Vec<u8> {
        let mut v = vec![0u8; 0x100];
        v[..4].copy_from_slice(b"NSO0");
        for (i, b) in (0..build_id.len())
            .step_by(2)
            .map(|i| u8::from_str_radix(&build_id[i..i + 2], 16).unwrap())
            .enumerate()
        {
            v[0x40 + i] = b;
        }
        v
    }

    #[test]
    fn base_update_and_dlc_in_one_nup() {
        let dir = std::env::temp_dir().join(format!("sbbuild-nup-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let want = EXEFS[0].3.unwrap();
        let (good, other) = (nso(want), nso("00112233445566778899aabbccddeeff00112233"));
        let base_exefs: &[(&str, &[u8])] = &[("main", &good), ("main.npdm", b"META....")];
        let upd_exefs: &[(&str, &[u8])] = &[("main", &other)];
        let base_romfs: &[(&str, &[u8])] = &[("a.pkz", b"base-a"), ("sub", b"base-sub")];
        let upd_romfs: &[(&str, &[u8])] = &[("a.pkz", b"update-a"), ("new.bin", b"update-new")];
        let dlc_romfs: &[(&str, &[u8])] = &[("dlc.bin", b"dlc")];
        for zstd in [false, true] {
            let path = dir.join(format!("game-{}.nup", zstd));
            fs::write(
                &path,
                build_nup(
                    &[
                        (TITLE_BASE_ID, 0, KIND_BASE, base_exefs, base_romfs),
                        (TITLE_BASE_ID + 0x800, 0x10000, KIND_UPDATE, upd_exefs, upd_romfs),
                        (TITLE_BASE_ID + 0x1001, 0, 2, &[], dlc_romfs),
                    ],
                    zstd,
                ),
            )
            .unwrap();
            assert_eq!(read_packages(&path).unwrap().len(), 3);
            // the base is the build this port handles, so it is picked over the newer update, with the base's romfs
            let ns = NupSet::open(&[path.clone()]).unwrap();
            assert!(ns.picked.starts_with("base"), "{}", ns.picked);
            assert_eq!(ns.romfs.keys().collect::<Vec<_>>(), ["a.pkz", "sub"]);
            assert_eq!(ns.exefs["main"].read().unwrap(), good);
            let out = dir.join(format!("out-{}", zstd));
            assert_eq!(ns.extract_romfs(&out, &mut |_, _, _, _| {}).unwrap(), (2, 2));
            assert_eq!(fs::read(out.join("a.pkz")).unwrap(), b"base-a");
            assert_eq!(ns.extract_romfs(&out, &mut |_, _, _, _| {}).unwrap(), (2, 0));
            // resumes
        }
        // an update in a second .nup, the build this port handles: its files over the base's
        let base = dir.join("base.nup");
        let upd = dir.join("update.nup");
        fs::write(&base, build_nup(&[(TITLE_BASE_ID, 0, KIND_BASE, upd_exefs, base_romfs)], true)).unwrap();
        fs::write(&upd, build_nup(&[(TITLE_BASE_ID + 0x800, 0x10000, KIND_UPDATE, base_exefs, upd_romfs)], true)).unwrap();
        let ns = NupSet::open(&[base.clone(), upd.clone()]).unwrap();
        assert!(ns.picked.starts_with("update"), "{}", ns.picked);
        assert_eq!(ns.romfs.keys().collect::<Vec<_>>(), ["a.pkz", "new.bin", "sub"]);
        assert_eq!(ns.romfs["a.pkz"].read().unwrap(), b"update-a");
        assert!(matches!(crate::switch::classify_dump(&base, Some(&upd)), Ok(crate::switch::DumpSource::Nup(v)) if v.len() == 2));
        // a flipped byte in a file is caught by its SHA-256; one in the table of contents by the TOC's
        let mut b = fs::read(&base).unwrap();
        let n = u64_at(&b, 0x38) as usize + 2; // inside the first file's data
        b[n] ^= 1;
        let bad = dir.join("bad.nup");
        fs::write(&bad, &b).unwrap();
        let ns = NupSet::open(&[bad.clone()]).unwrap();
        assert!(ns.exefs.values().chain(ns.romfs.values()).any(|e| e.read().is_err()));
        b[n] ^= 1;
        b[0x90] ^= 1;
        fs::write(&bad, &b).unwrap();
        assert!(read_packages(&bad).err().unwrap().contains("SHA-256"));
        // a .nup of another game
        let other_game = dir.join("other.nup");
        fs::write(&other_game, build_nup(&[(0x0100_0000_0000_1000, 0, KIND_BASE, base_exefs, base_romfs)], false)).unwrap();
        assert!(NupSet::open(&[other_game]).is_err());
        fs::remove_dir_all(&dir).unwrap();
    }
}
