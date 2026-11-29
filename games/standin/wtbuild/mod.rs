//! The game this checkout builds: what wtbuild knows about one game only. The dump it accepts, the addresses the lifter
//! patches or sends to host functions (../runtime/game_shim_eh.c), and the runtime sources only this game needs.
//! tools/wtbuild/src/main.rs includes this file as `crate::game`.
//!
//! This is the stand-in: it accepts no dump and has no addresses. A project made from the template fills it in.

use crate::lifter::Image;

/// the folder under games/
pub const NAME: &str = "standin";

/// this game's own runtime sources (../runtime), built into the host runtime after the shared ones
pub const RUNTIME_SOURCES: &[&str] = &[];

/// data the game library exports to the runtime besides the tables every game has (../runtime/game_shim_eh.c)
pub const EXPORTS: &[&str] = &["game_fsr_w", "game_fsr_h", "game_fsr_phases", "game_mv_pairs"];

// ---- the one version this port handles
pub const VERSION: &str = "no game: games/standin/wtbuild/mod.rs names no dump yet";
/// the dump's exefs files: name, size, sha256, NSO build id. The first is main
pub const EXEFS: &[(&str, u64, &str, Option<&str>)] = &[];
/// the files of EXEFS a dump must have
pub const REQUIRED: &[&str] = &[];
/// a few RomFS files checked one by one: path, size, sha256
pub const ROMFS_FILES: &[(&str, u64, &str)] = &[];
/// the whole RomFS: file count, bytes, sha256 of its manifest (the verify step prints the one it found)
pub const ROMFS_MANIFEST: (usize, u64, &str) = (0, 0, "");

/// this main is the game the tables below are for (another program of the same application has other code)
pub fn is_game(_img: &[u8]) -> bool {
    false
}

/// game functions whose direct calls (BL) go to a host function instead: (address, name) calls h_<name>(Ctx *c)
pub const HOST_OVERRIDES: &[(i64, &str)] = &[];

/// instruction patches of main, checked against the words the binary has (im.patches), and its frame counters
pub fn patches(im: &mut Image) -> Result<(), String> {
    if !im.game {
        return Ok(());
    }
    im.fps_counters = counters();
    Ok(())
}

/// ../lifter/fps_counters.txt: the store address of every site of main whose add counts the game time due
pub fn counters() -> std::collections::HashSet<i64> {
    include_str!("../lifter/fps_counters.txt")
        .lines()
        .filter_map(|l| l.split_whitespace().next())
        .filter(|w| !w.starts_with('#'))
        .map(|w| i64::from_str_radix(w, 16).expect("fps_counters.txt: a hex store address"))
        .collect()
}
