//! DOOM-style raycaster (written from scratch in Rust).
//! This is an original corridor shooter inspired by the genre:
//! the copyrighted DOOM game data (WAD files, sprites, sounds) is
//! NOT included or reproduced here. Rendering uses VGA text cells:
//! one character column per ray, shaded by distance, with a HUD.

use core::ptr::addr_of_mut;

use crate::vga;
use crate::window::Window;

const MAP_W: usize = 16;
const MAP_H: usize = 16;
const SCALE: i32 = 1024; // sub-units per map cell

const MAP: &[&[u8]] = &[
    b"################",
    b"#..............#",
    b"#.##.#####.....#",
    b"#..............#",
    b"#.####.#####.#.#",
    b"#....#.....#.#.#",
    b"#.##.#.###.#...#",
    b"#..#.#...#.#.###",
    b"#..#.#.#.#.....#",
    b"#..#.#.#.#####.#",
    b"#....#.....#...#",
    b"#.########.#.#.#",
    b"#..........#.#.#",
    b"#.#####.##.#.#.#",
    b"#.....#....#...#",
    b"################",
];

const DIR_X: [i32; 16] = [
    256, 237, 181, 98, 0, -98, -181, -237,
    -256, -237, -181, -98, 0, 98, 181, 237,
];
const DIR_Y: [i32; 16] = [
    0, 98, 181, 237, 256, 237, 181, 98,
    0, -98, -181, -237, -256, -237, -181, -98,
];

// Enemy locations (cell centres, in SCALE units).
const ENEMY_POS: [(i32, i32); 3] = [
    (12 * 1024 + 512, 3 * 1024 + 512),
    (8 * 1024 + 512, 12 * 1024 + 512),
    (3 * 1024 + 512, 9 * 1024 + 512),
];

static mut ENEMY_HP: [u8; 3] = [2, 2, 2];

fn enemy_hp(id: usize) -> u8 {
    unsafe { (*addr_of_mut!(ENEMY_HP))[id] }
}

fn reset_enemies() {
    let hp = unsafe { &mut *addr_of_mut!(ENEMY_HP) };
    hp[0] = 2;
    hp[1] = 2;
    hp[2] = 2;
}

fn alive_enemies() -> u16 {
    let mut n = 0u16;
    let mut i = 0usize;
    while i < 3 {
        if enemy_hp(i) > 0 {
            n += 1;
        }
        i += 1;
    }
    n
}

fn is_wall(cx: i32, cy: i32) -> bool {
    if cx < 0 || cy < 0 || cx >= MAP_W as i32 || cy >= MAP_H as i32 {
        return true;
    }
    MAP[cy as usize][cx as usize] == b'#'
}

fn reset(win: &mut Window) {
    win.px = 2560;
    win.py = 2560;
    win.pa = 0;
    win.hp = 100;
    win.ammo = 50;
    win.score = 0;
    win.misc = 0;
    win.mode = 1;
    reset_enemies();
}

/// March one ray; returns (distance in SCALE units, enemy id or -1).
fn cast_ray(win: &Window, t: i32) -> (i32, i32) {
    let dir = (win.pa & 15) as usize;
    let dx = DIR_X[dir];
    let dy = DIR_Y[dir];
    // Ray direction = forward + right * (t / 32), in 1/256 units.
    let rx = dx * 32 - dy * t;
    let ry = dy * 32 + dx * t;
    let inc_x = rx / 512;
    let inc_y = ry / 512;
    let mut x = win.px;
    let mut y = win.py;
    let mut samples: i32 = 0;
    while samples < 640 {
        samples += 1;
        x += inc_x;
        y += inc_y;
        let dist = samples * 16;
        // Enemy hit test (alive enemies only).
        let mut id = 0usize;
        while id < 3 {
            if enemy_hp(id) > 0 {
                let ex = x - ENEMY_POS[id].0;
                let ey = y - ENEMY_POS[id].1;
                if ex * ex + ey * ey < 70000 {
                    return (dist, id as i32);
                }
            }
            id += 1;
        }
        if is_wall(x >> 10, y >> 10) {
            return (dist, -1);
        }
    }
    (10240, -1)
}

fn try_move(win: &mut Window, dx: i32, dy: i32) {
    let speed = 160;
    let nx = win.px + dx * speed / 256;
    if !is_wall((nx >> 10), win.py >> 10) {
        win.px = nx;
    }
    let ny = win.py + dy * speed / 256;
    if !is_wall(win.px >> 10, ny >> 10) {
        win.py = ny;
    }
}

fn after_action(win: &mut Window) {
    win.misc = win.misc.wrapping_add(1);
    // Demons occasionally bite when you dawdle.
    if win.misc % 20 == 0 && alive_enemies() > 0 && win.hp > 5 {
        win.hp -= 5;
    }
    if win.hp == 0 {
        win.mode = 2;
    }
}

fn shoot(win: &mut Window) {
    if win.ammo == 0 {
        return;
    }
    win.ammo -= 1;
    let (_dist, enemy) = cast_ray(win, 0);
    if enemy >= 0 {
        let id = enemy as usize;
        let hp = unsafe { &mut *addr_of_mut!(ENEMY_HP) };
        if hp[id] > 0 {
            hp[id] -= 1;
            if hp[id] == 0 {
                win.score = win.score.wrapping_add(100);
            }
        }
    }
}

/// Returns true when the key was consumed by the game.
pub fn handle_key(win: &mut Window, key: i32) -> bool {
    match win.mode {
        0 => {
            // Menu
            if key == 13 || key == 32 {
                reset(win);
                return true;
            }
            false
        }
        2 => {
            if key == 13 || key == 32 {
                reset(win);
                return true;
            }
            false
        }
        _ => {
            let dir = (win.pa & 15) as usize;
            let fx = DIR_X[dir];
            let fy = DIR_Y[dir];
            let mut handled = true;
            match key {
                -1 | 119 | 87 => try_move(win, fx, fy),        // up / W
                -2 | 115 | 83 => try_move(win, -fx, -fy),      // down / S
                -3 => win.pa = (win.pa + 15) & 15,             // left turn
                -4 => win.pa = (win.pa + 1) & 15,              // right turn
                97 | 65 => try_move(win, fy, -fx),             // A strafe left
                100 | 68 => try_move(win, -fy, fx),            // D strafe right
                32 => shoot(win),                              // SPACE fire
                27 => win.mode = 0,                            // ESC menu
                _ => handled = false,
            }
            if handled && key != 27 {
                after_action(win);
            }
            handled
        }
    }
}

fn put_u16(x: usize, y: usize, mut v: u16, attr: u8) -> usize {
    let mut digits = [0u8; 6];
    let mut n = 0usize;
    if v == 0 {
        vga::put_char(x, y, b'0', attr);
        return x + 1;
    }
    while v > 0 && n < digits.len() {
        digits[n] = b'0' + (v % 10) as u8;
        v /= 10;
        n += 1;
    }
    let mut cx = x;
    while n > 0 {
        n -= 1;
        vga::put_char(cx, y, digits[n], attr);
        cx += 1;
    }
    cx
}

const MENU_LINES: &[&[u8]] = &[
    b"   D O O M   R A Y C A S T E R",
    b"",
    b"Rip and tear... in glorious text mode!",
    b"",
    b"Arrows / WASD ..... move and turn",
    b"A / D ............. strafe",
    b"SPACE ............. shoot",
    b"ESC ............... back to this menu",
    b"",
    b"Kill all 3 demons. Mind your HP:",
    b"they bite every few seconds.",
    b"",
    b"Press ENTER to start the hunt.",
];

const DEAD_LINES: &[&[u8]] = &[
    b"   YOU DIED",
    b"",
    b"The demons got you this time.",
    b"Press ENTER to try again.",
];

pub fn draw_doom(win: &Window) {
    let inner_x = win.x + 1;
    let inner_y = win.y + 2;
    let max_x = win.x + win.w - 1;
    let border_bottom = win.y + win.h - 1;

    if win.mode == 0 {
        let mut row = inner_y + 1;
        let mut i = 0usize;
        while i < MENU_LINES.len() && row < border_bottom {
            vga::text_clipped(inner_x + 2, row, max_x, MENU_LINES[i],
                              vga::ATTR_WINDOW_BODY);
            row += 1;
            i += 1;
        }
        return;
    }
    if win.mode == 2 {
        let mut row = inner_y + 2;
        let mut i = 0usize;
        while i < DEAD_LINES.len() && row < border_bottom {
            vga::text_clipped(inner_x + 2, row, max_x, DEAD_LINES[i],
                              vga::ATTR_WINDOW_BODY);
            row += 1;
            i += 1;
        }
        return;
    }

    // Playing: raycast view occupies all but the last two interior rows.
    let view_top = inner_y;
    let view_bottom = border_bottom - 2; // exclusive; HUD below
    let view_h = view_bottom.saturating_sub(view_top);
    let cols = win.w - 2;
    let center_row_offset = view_h >> 1;

    let mut col = 0usize;
    while col < cols {
        let t = col as i32 - (cols >> 1) as i32;
        let (dist, enemy) = cast_ray(win, t);
        let dist_q = dist >> 2; // now 256 units per cell
        let mut half = 1400 / if dist_q < 16 { 16 } else { dist_q };
        if half > (view_h >> 1) as i32 {
            half = (view_h >> 1) as i32;
        }
        let center = view_top + center_row_offset;
        let top = center.saturating_sub(half as usize);
        let top = if top < view_top { view_top } else { top };
        let mut bottom = center + half as usize;
        if bottom >= view_bottom {
            bottom = view_bottom - 1;
        }

        let (wall_ch, wall_attr): (u8, u8) = if dist_q <= 384 {
            (b'#', 0x4F)
        } else if dist_q <= 768 {
            (b'%', 0x46)
        } else if dist_q <= 1280 {
            (b'X', 0x56)
        } else {
            (b'+', 0x66)
        };

        let mut row = view_top;
        while row < view_bottom {
            if row < top {
                vga::put_char(inner_x + col, row, b' ', 0x10);
            } else if row <= bottom {
                if enemy >= 0 {
                    vga::put_char(inner_x + col, row, b'E', 0x0F);
                } else {
                    vga::put_char(inner_x + col, row, wall_ch, wall_attr);
                }
            } else {
                vga::put_char(inner_x + col, row, b'.', 0x20);
            }
            row += 1;
        }
        col += 1;
    }

    // Crosshair.
    let cross_x = inner_x + (cols >> 1);
    let cross_y = view_top + center_row_offset;
    if cross_y < view_bottom {
        vga::put_char(cross_x, cross_y, b'+', 0x0F);
    }

    // HUD.
    let hud1 = border_bottom - 2;
    let hud2 = border_bottom - 1;
    let attr = vga::ATTR_WINDOW_BODY;
    vga::text_clipped(inner_x, hud1, max_x, b"HP ", attr);
    let mut cx = put_u16(inner_x + 3, hud1, win.hp, attr);
    vga::text_clipped(cx + 1, hud1, max_x, b" AMMO ", attr);
    cx = put_u16(cx + 7, hud1, win.ammo, attr);
    vga::text_clipped(cx + 1, hud1, max_x, b" SCORE ", attr);
    cx = put_u16(cx + 8, hud1, win.score, attr);
    vga::text_clipped(cx + 1, hud1, max_x, b" DEMONS LEFT ", attr);
    put_u16(cx + 14, hud1, alive_enemies(), attr);
    let _ = SCALE;
    vga::text_clipped(inner_x, hud2, max_x,
                      b"Arrows/WASD move  SPACE shoot  ESC menu", attr);
}
