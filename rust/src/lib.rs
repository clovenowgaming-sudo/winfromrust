//! WinFromRust OS - Rust window manager (no_std staticlib).
//!
//! The C kernel owns boot, interrupts and drivers; this crate owns
//! the desktop: windows, Start menu, taskbar and clock. It is
//! compiled for i686-unknown-linux-gnu with panic=abort and the
//! pentium4/SSE2 baseline (SSE is enabled by the kernel before
//! wm_init runs), then linked into the kernel ELF.

#![no_std]

mod browser;
mod desktop;
mod doom;
mod fs;
mod js;
mod mc;
mod net;
mod vga;
mod window;

use core::arch::asm;
use core::panic::PanicInfo;
use core::ptr::addr_of_mut;

use desktop::Desktop;

static mut DESKTOP: Desktop = Desktop::new();

fn desktop() -> &'static mut Desktop {
    unsafe { &mut *addr_of_mut!(DESKTOP) }
}

/// Referenced by core's unwind tables (DW.ref.rust_eh_personality)
/// even with panic=abort; with panic=abort this is never called,
/// it only needs to exist for the final ld link of the kernel.
#[no_mangle]
pub extern "C" fn rust_eh_personality() {}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        unsafe {
            asm!("cli");
            asm!("hlt");
        }
    }
}

/// Called once from kmain (include/wm.h). Draws the initial desktop.
#[no_mangle]
pub extern "C" fn wm_init() {
    desktop().init();
}

/// Called for every key press; `key` follows the protocol in
/// include/keyboard.h (ASCII > 0, special keys negative).
#[no_mangle]
pub extern "C" fn wm_handle_key(key: i32) {
    desktop().handle_key(key);
}

/// Called from the main loop when PS/2 mouse packets arrive.
#[no_mangle]
pub extern "C" fn wm_mouse_move(dx: i32, dy: i32, buttons: i32) {
    desktop().handle_mouse(dx, dy, buttons);
}

/// Called every main-loop iteration with the PIT tick count (100 Hz).
#[no_mangle]
pub extern "C" fn wm_tick(ticks: u32) {
    desktop().tick(ticks);
}

/// 0 = running, 1 = user chose "Shut Down" in the Start menu.
#[no_mangle]
pub extern "C" fn wm_state() -> i32 {
    if desktop().is_halted() {
        1
    } else {
        0
    }
}
