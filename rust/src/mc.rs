//! Minecraft Launcher (Horizon edition) shell + built-in voxel demo.
//!
//! The real Horizon client (github.com/horizon-rust/horizon) is a
//! native 64-bit program (Windows/Linux/macOS, Vulkan/DirectX 12)
//! that needs the player's own Minecraft Java 26.3 installation.
//! That binary cannot run in this 32-bit VGA text-mode OS, so this
//! module provides the launcher experience (status, folder,
//! requirements page) plus an original, tiny top-down voxel sandbox
//! demo that does run here. No Minecraft assets are included.

use core::ptr::addr_of_mut;

use crate::fs;
use crate::vga;
use crate::window::Window;

pub const WORLD_W: usize = 28;
pub const WORLD_H: usize = 14;

static mut WORLD: [u8; WORLD_W * WORLD_H] = [b','; WORLD_W * WORLD_H];
static mut WORLD_INIT: bool = false;

const BLOCK_CHARS: [u8; 5] = [b',', b'#', b'T', b'~', b's'];
const BLOCK_NAMES: &[&[u8]] = &[b"Grass", b"Stone", b"Wood", b"Water", b"Sand"];

const LAUNCHER_ITEMS: &[&[u8]] = &[
    b"Play built-in voxel demo",
    b"Open Horizon folder (C:\\HORIZON)",
    b"About Horizon (upstream project)",
    b"System requirements",
];

fn world_mut() -> &'static mut [u8; WORLD_W * WORLD_H] {
    unsafe { &mut *addr_of_mut!(WORLD) }
}

pub fn ensure_world() {
    let init = unsafe { *addr_of_mut!(WORLD_INIT) };
    if init {
        return;
    }
    let world = world_mut();
    let mut y = 0usize;
    while y < WORLD_H {
        let mut x = 0usize;
        while x < WORLD_W {
            let tile: u8 = if x >= 21 && x <= 23 {
                b'~' // little lake
            } else if x == 20 || x == 24 {
                b's' // sandy shore
            } else {
                let hash = x * 37 + y * 61 + x * y * 7;
                if hash % 19 == 0 {
                    b'T' // tree
                } else if hash % 29 == 0 {
                    b'#' // stone
                } else if y >= WORLD_H - 2 {
                    b's'
                } else {
                    b',' // grass
                }
            };
            world[y * WORLD_W + x] = tile;
            x += 1;
        }
        y += 1;
    }
    unsafe {
        *addr_of_mut!(WORLD_INIT) = true;
    }
}

fn tile_at(x: i32, y: i32) -> u8 {
    if x < 0 || y < 0 || x >= WORLD_W as i32 || y >= WORLD_H as i32 {
        return b'#';
    }
    world_mut()[(y as usize) * WORLD_W + x as usize]
}

fn set_tile(x: i32, y: i32, tile: u8) {
    if x < 0 || y < 0 || x >= WORLD_W as i32 || y >= WORLD_H as i32 {
        return;
    }
    world_mut()[(y as usize) * WORLD_W + x as usize] = tile;
}

const ABOUT_LINES: &[&[u8]] = &[
    b"Horizon - Minecraft 26.3 rewritten in Rust",
    b"Upstream: github.com/horizon-rust/horizon",
    b"Site:     playhorizon.dev",
    b"",
    b"What it is:",
    b"  A native 64-bit engine for Windows / Linux / macOS",
    b"  (Vulkan / DirectX 12, no JVM). It plays YOUR OWN",
    b"  copy of Minecraft Java 26.3: worlds, assets and",
    b"  saves come from your legal installation - the",
    b"  Horizon project ships no Mojang code or assets.",
    b"",
    b"Why the real binary is not inside this OS:",
    b"  - Horizon needs a 64-bit OS + GPU (Vulkan/DX12)",
    b"  - WinFromRust is 32-bit VGA text mode (no GPU API)",
    b"  - Minecraft files belong to Mojang/Microsoft",
    b"",
    b"So here: launcher shell + original voxel demo.",
    b"Press ENTER/Esc to go back to the launcher.",
];

pub fn draw_mc(win: &Window) {
    let inner_x = win.x + 1;
    let inner_y = win.y + 2;
    let max_x = win.x + win.w - 1;
    let border_bottom = win.y + win.h - 1;

    if win.mode == 2 {
        let mut row = inner_y;
        let mut i = 0usize;
        while i < ABOUT_LINES.len() && row < border_bottom {
            vga::text_clipped(inner_x, row, max_x, ABOUT_LINES[i],
                              vga::ATTR_WINDOW_BODY);
            row += 1;
            i += 1;
        }
        return;
    }

    if win.mode == 0 {
        // Launcher screen.
        let mut row = inner_y;
        let title = b"MINECRAFT LAUNCHER - Horizon Edition";
        vga::text_clipped(inner_x, row, max_x, title, vga::ATTR_WINDOW_BODY);
        row += 1;
        vga::text_clipped(inner_x, row, max_x,
                          b"WinFromRust build 0.2 (launcher shell)", vga::ATTR_WINDOW_BODY);
        row += 1;
        row += 1;
        let found = fs::exists(b"C:\\HORIZON\\README.TXT");
        let status: &[u8] = if found {
            b"Horizon folder C:\\HORIZON : FOUND (see README.TXT)"
        } else {
            b"Horizon folder C:\\HORIZON : missing"
        };
        vga::text_clipped(inner_x, row, max_x, status, vga::ATTR_WINDOW_BODY);
        row += 1;
        vga::text_clipped(inner_x, row, max_x,
                          b"Real Horizon binary: needs 64-bit host (see About)",
                          vga::ATTR_WINDOW_BODY);
        row += 2;
        let mut i = 0usize;
        while i < LAUNCHER_ITEMS.len() && row < border_bottom {
            let marker: &[u8] = if i == win.sel { b">" } else { b" " };
            vga::text_clipped(inner_x, row, max_x, marker, vga::ATTR_WINDOW_BODY);
            let start = if i == win.sel { inner_x + 1 } else { inner_x + 1 };
            let attr = if i == win.sel {
                vga::ATTR_MENU_SELECTED
            } else {
                vga::ATTR_WINDOW_BODY
            };
            if i == win.sel {
                vga::fill_rect(inner_x, row, win.w - 2, 1, b' ', attr);
            }
            vga::text_clipped(start + 1, row, max_x, LAUNCHER_ITEMS[i], attr);
            row += 1;
            i += 1;
        }
        if row < border_bottom {
            vga::text_clipped(inner_x, row, max_x,
                              b"Up/Down select, ENTER launch - built-in demo is playable",
                              vga::ATTR_WINDOW_BODY);
        }
        return;
    }

    // Play mode: the voxel demo.
    ensure_world();
    let mut row = inner_y;
    let mut y = 0usize;
    while y < WORLD_H && row < border_bottom - 2 {
        let mut x = 0usize;
        while x < WORLD_W {
            let mut tile = tile_at(x as i32, y as i32);
            if x as i32 == win.px && y as i32 == win.py {
                tile = b'@';
            }
            vga::put_char(inner_x + x, row, tile, vga::ATTR_WINDOW_BODY);
            x += 1;
        }
        row += 1;
        y += 1;
    }
    // HUD.
    if row < border_bottom {
        let mut line = [b' '; 76];
        let mut llen = 0usize;
        let mut push = |line: &mut [u8; 76], llen: &mut usize, b: u8| {
            if *llen < line.len() {
                line[*llen] = b;
                *llen += 1;
            }
        };
        let words: &[&[u8]] = &[b"Block: ", BLOCK_NAMES[win.sel.min(4)],
                                b"  Placed/removed score: "];
        let mut wi = 0usize;
        while wi < words.len() {
            let mut t = 0usize;
            while t < words[wi].len() {
                push(&mut line, &mut llen, words[wi][t]);
                t += 1;
            }
            wi += 1;
        }
        let mut score = win.score;
        if score == 0 {
            push(&mut line, &mut llen, b'0');
        } else {
            let mut digits = [0u8; 6];
            let mut nd = 0usize;
            while score > 0 && nd < digits.len() {
                digits[nd] = b'0' + (score % 10) as u8;
                score /= 10;
                nd += 1;
            }
            while nd > 0 {
                nd -= 1;
                push(&mut line, &mut llen, digits[nd]);
            }
        }
        vga::text_clipped(inner_x, row, max_x, &line[..llen],
                          vga::ATTR_WINDOW_BODY);
        row += 1;
    }
    if row < border_bottom {
        vga::text_clipped(inner_x, row, max_x,
                          b"WASD/arrows move, 1-5 pick block, SPACE place, E remove, ESC menu",
                          vga::ATTR_WINDOW_BODY);
    }
}

/// Face direction encoding: 0=up, 1=right, 2=down, 3=left.
fn try_step(win: &mut Window, dx: i32, dy: i32, face: i32) {
    let nx = win.px + dx;
    let ny = win.py + dy;
    win.pa = face;
    if nx < 0 || ny < 0 || nx >= WORLD_W as i32 || ny >= WORLD_H as i32 {
        return;
    }
    let tile = tile_at(nx, ny);
    if tile == b'#' || tile == b'T' {
        return; // solid: stone / tree trunk
    }
    win.px = nx;
    win.py = ny;
}

/// Returns true when the key was consumed by demo play.
pub fn handle_play_key(win: &mut Window, key: i32) -> bool {
    ensure_world();
    match key {
        -1 | 119 | 87 => try_step(win, 0, -1, 0),   // up / W
        -2 | 115 | 83 => try_step(win, 0, 1, 2),    // down / S
        -3 | 97 | 65 => try_step(win, -1, 0, 3),    // left / A
        -4 | 100 | 68 => try_step(win, 1, 0, 1),    // right / D
        49..=53 => win.sel = (key - 49) as usize,   // 1-5 select block
        32 => {
            // SPACE: place selected block in front.
            let (dx, dy) = face_delta(win.pa);
            let tx = win.px + dx;
            let ty = win.py + dy;
            if tx >= 0 && ty >= 0 && tx < WORLD_W as i32 && ty < WORLD_H as i32 {
                set_tile(tx, ty, BLOCK_CHARS[win.sel.min(4)]);
                win.score = win.score.wrapping_add(1);
            }
        }
        101 | 69 => {
            // E: remove block in front.
            let (dx, dy) = face_delta(win.pa);
            let tx = win.px + dx;
            let ty = win.py + dy;
            if tx >= 0 && ty >= 0 && tx < WORLD_W as i32 && ty < WORLD_H as i32 {
                set_tile(tx, ty, b',');
                if win.score > 0 {
                    win.score -= 1;
                }
            }
        }
        _ => return false,
    }
    true
}

fn face_delta(pa: i32) -> (i32, i32) {
    match pa & 3 {
        0 => (0, -1),
        1 => (1, 0),
        2 => (0, 1),
        _ => (-1, 0),
    }
}
