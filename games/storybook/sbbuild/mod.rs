//! The game this checkout builds: what sbbuild knows about one game only. The dump it accepts, the addresses the lifter
//! patches or sends to host functions (../runtime/game_shim_eh.c), and the runtime sources only this game needs.
//! tools/sbbuild/src/main.rs includes this file as `crate::game`.
//!
//! Bayonetta Origins: Cereza and the Lost Demon (codename "Storybook").

use crate::lifter::Image;
use crate::util::{u16_at, u32_at, u64_at};

/// the folder under games/
pub const NAME: &str = "storybook";

/// this game's own runtime sources (../runtime), built into the host runtime after the shared ones
pub const RUNTIME_SOURCES: &[&str] = &["prompts.c", "pkz_dump.c"];

/// data the game library exports to the runtime besides the tables every game has (../runtime/game_shim_eh.c)
pub const EXPORTS: &[&str] = &["game_fsr_w", "game_fsr_h", "game_fsr_phases", "game_mv_pairs", "game_cutscene_fps", "game_cutscene_now"];

// ---- the one version this port handles
pub const DISPLAY_NAME: &str = "Bayonetta Origins: Cereza and the Lost Demon";
pub const UPDATE_LABEL: &str = "";
pub const VERSION: &str = "Bayonetta Origins: Cereza and the Lost Demon (0100CF5010FEC000, main build ID a1ce2940d813acab, nnSdk 13.3.2)";
/// Nintendo Switch Title IDs for Bayonetta Origins (base: 0100CF5010FEC000, update: 0100CF5010FEC800)
pub const TITLE_MASK: u64 = 0xFFFF_FFFF_FFFF_F000;
pub const TITLE_BASE_ID: u64 = 0x0100_CF50_10FE_C000;
pub const TITLE_UPDATE_ID: u64 = 0x0100_CF50_10FE_C800;

/// the dump's exefs files: name, size, sha256, NSO build id. The first is main
pub const EXEFS: &[(&str, u64, &str, Option<&str>)] = &[
    (
        "main",
        13071186,
        "eebf031e9a34e86f03c58432a62c5c1e57008db25dbbb326c31cf5f5949f8f96",
        Some("a1ce2940d813acaba84073fdcc103d09caf93ded"),
    ),
    (
        "sdk",
        5989236,
        "2a89fa1c0e677710e89ed29b578162affef530a0c9b8c93cda15d50a57a20d28",
        Some("357efc198e728cb5d55265aff304f03cfc9cc0e3"),
    ),
    (
        "rtld",
        7132,
        "8e08c8cf2e4d6b39d69643af10ce765d39c06860878224c68f8cafc45a2636aa",
        Some("567cdd4c5251494c5cd70822e3ccc740c190c2b2"),
    ),
    (
        "main.npdm",
        1588,
        "e83b8b13b49c9338b9a0ac774d34927ea0f5319021380cc1308e154f434d0b96",
        None,
    ),
];
/// the files of EXEFS a dump must have
pub const REQUIRED: &[&str] = &["main", "sdk", "main.npdm"];
/// a few RomFS files checked one by one: path, size, sha256
pub const ROMFS_FILES: &[(&str, u64, &str)] = &[
    (
        "shader_000.pkz",
        6683200,
        "50bd72daf80345f3748203804f41514d4f57efbef300b4ed5375ca73c558fdc9",
    ),
    (
        "root_000.pkz",
        1204608,
        "95de97468b0bd72174231595498a355f474f2eb51e3639a5dd934d2566d9f133",
    ),
    (
        "Text_000.pkz",
        2346816,
        "27331a89c45f1708480624e572d3d73a29aea3cd50544d74273bd52e1d7c35e2",
    ),
];
/// the whole RomFS: file count, bytes, sha256 of its manifest (the verify step prints the one it found)
pub const ROMFS_MANIFEST: (usize, u64, &str) = (
    231,
    3399790580,
    "c751efab467549cfb0895678c4e9a3accb2d9a8dc92410aa389a867cfa6b23da",
);

/// the module path at the start of main's rodata (the second PT_LOAD) names the project (PRJ_041.nss)
pub fn is_game(img: &[u8]) -> bool {
    let phoff = u64_at(img, 0x20) as usize;
    let ro = (0..u16_at(img, 0x38) as usize).map(|i| phoff + i * 0x38).filter(|&p| u32_at(img, p) == 1).nth(1);
    let Some(p) = ro else { return false };
    let off = u64_at(img, p + 8) as usize;
    let len = (u32_at(img, off + 4) as usize).min(0x200);
    img.get(off + 8..off + 8 + len).map_or(false, |s| s.ends_with(b"\\PRJ_041.nss"))
}

/// game functions whose direct calls (BL) go to a host function instead: (address, name) calls h_<name>(Ctx *c)
/// - 0x710146f1b4: main loop per-frame clock (clock x0 = 0x7101db5750, step s0, measured w1); switches the engine from
///   stock 30 fps (bit 23 of state_flags at 0x7101db5260 / mailbox 0x7104b27ed8) to 60..960 fps real-time pacing
/// - 0x71015835e0: nn::os::SignalLightEvent PLT stub (host_import 175); at return address 0x7100ff9ee0 in the main loop,
///   overrides cutscene present-interval request (0x71050ce170) and runs one alternating logic pass per frame above 30 fps
pub const HOST_OVERRIDES: &[(i64, &str)] = &[
    (0x710146f1b4, "frame_clock"),
    (0x71015835e0, "main_pass"),
    (0x71015555e4, "gfx_setup"),       // Hw::cGraphicDevice::initialize: grow RT heap for non-16:9 aspects
    (0x7101049220, "rt_pool_init"),    // main render-target pool setup: pass aspect-adjusted (w, h)
    (0x7101049350, "rt_targets_init"), // main render-target creation: pass aspect-adjusted (w, h)
    (0x710152840c, "cam_proj"),        // camera projection & frustum update: Hor+ (>16:9) / Vert+ (<16:9)
    (0x7101583f80, "win_dims"),        // synthetic BL hook at 0x71015572f8: swapchain & active screen dims
    (0x7101583f84, "crop_dims"),       // synthetic BL hook at 0x7100ffa9d0: per-frame window crop dims
    (0x7101583f88, "ui_ortho"),        // synthetic BL hook at 0x710100262c: 2D UI/movie ortho cameras
];

fn encode_bl(pc: i64, target: i64) -> Result<u32, String> {
    let diff = target - pc;
    if (diff & 3) != 0 || diff < -(1 << 27) || diff >= (1 << 27) {
        return Err(format!("BL out of range: {:#x} -> {:#x}", pc, target));
    }
    Ok(0x9400_0000 | (((diff >> 2) as u32) & 0x03ff_ffff))
}

fn patch_word(im: &mut Image, addr: i64, expected: u32, replacement: u32) -> Result<(), String> {
    let got = im.word(addr);
    if got != expected {
        return Err(format!(
            "patch {:#x}: expected word {:#010x}, found {:#010x}",
            addr, expected, got
        ));
    }
    im.patches.insert(addr, replacement);
    Ok(())
}

/// instruction patches of main, checked against the words the binary has (im.patches), and its frame counters
pub fn patches(im: &mut Image) -> Result<(), String> {
    if !im.game {
        return Ok(());
    }
    patch_word(im, 0x71015572f8, 0xb90063e8, encode_bl(0x71015572f8, 0x7101583f80)?)?;
    patch_word(im, 0x7100ffa9d0, 0x1a880139, encode_bl(0x7100ffa9d0, 0x7101583f84)?)?;
    patch_word(im, 0x710100262c, 0xb900b135, encode_bl(0x710100262c, 0x7101583f88)?)?;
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
