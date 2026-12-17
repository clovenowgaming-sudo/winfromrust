//! Tiny in-memory filesystem (RAM drive "C:\") shared by File Explorer,
//! the Downloader (saves fetched bodies) and Notepad (open/save).
//! Paths are full byte strings like b"C:\\WINDOWS\\README.TXT";
//! directories are entries whose path has no file extension part.

use core::ptr::addr_of_mut;

use crate::vga;
use crate::window::Window;

pub const ENTRY_DIR: u8 = 1;
pub const ENTRY_FILE: u8 = 2;
const MAX_ENTRIES: usize = 32;
const MAX_DATA: usize = 2048;
const MAX_PATH: usize = 48;

#[derive(Clone, Copy)]
pub struct FileEntry {
    pub path: [u8; MAX_PATH],
    pub path_len: u8,
    pub kind: u8,
    pub data: [u8; MAX_DATA],
    pub data_len: u16,
}

const EMPTY_ENTRY: FileEntry = FileEntry {
    path: [0; MAX_PATH],
    path_len: 0,
    kind: 0,
    data: [0; MAX_DATA],
    data_len: 0,
};

const fn make_dir(path: &[u8]) -> FileEntry {
    let mut e = EMPTY_ENTRY;
    let mut i = 0usize;
    while i < path.len() && i < MAX_PATH {
        e.path[i] = path[i];
        i += 1;
    }
    e.path_len = i as u8;
    e.kind = ENTRY_DIR;
    e
}

const fn make_file(path: &[u8], data: &[u8]) -> FileEntry {
    let mut e = EMPTY_ENTRY;
    let mut i = 0usize;
    while i < path.len() && i < MAX_PATH {
        e.path[i] = path[i];
        i += 1;
    }
    e.path_len = i as u8;
    e.kind = ENTRY_FILE;
    let mut j = 0usize;
    while j < data.len() && j < MAX_DATA {
        e.data[j] = data[j];
        j += 1;
    }
    e.data_len = j as u16;
    e
}

static mut ENTRIES: [FileEntry; MAX_ENTRIES] = [
    make_dir(b"C:\\"),
    make_dir(b"C:\\WINDOWS"),
    make_dir(b"C:\\WINDOWS\\SYSTEM32"),
    make_file(
        b"C:\\WINDOWS\\SYSTEM32\\KERNEL.SYS",
        b"WinFromRust kernel (C+ASM) + Rust WM.\nLoaded by GRUB Multiboot.\n",
    ),
    make_file(
        b"C:\\WINDOWS\\README.TXT",
        b"Welcome to WinFromRust OS 0.2.0\n\
This is a from-scratch hobby OS.\n\
Kernel: C + Assembly. Window manager: Rust.\n\
Open the Browser and try http://example.com/\n",
    ),
    make_dir(b"C:\\USERS"),
    make_dir(b"C:\\USERS\\PLAYER"),
    make_file(
        b"C:\\USERS\\PLAYER\\DEMO.JS",
        b"var name = \"Player\";\n\
var score = 0;\n\
var i = 0;\n\
while (i < 5) { score = score + (i * 10); i = i + 1; }\n\
print(\"Score for \" + name);\n\
print(score);\n",
    ),
    make_file(
        b"C:\\USERS\\PLAYER\\NOTES.TXT",
        b"TODO list\n\
- Beat the DOOM raycaster (F1 > DOOM)\n\
- Place blocks in Minecraft demo\n\
- Download a web page (Downloader app)\n",
    ),
    make_dir(b"C:\\DOWNLOADS"),
    make_dir(b"C:\\GAMES"),
    make_file(
        b"C:\\GAMES\\DOOM-README.TXT",
        b"DOOM Raycaster (this OS)\n\
A raycasting FPS written from scratch in Rust,\n\
inspired by revolt-style corridor shooters.\n\
Original DOOM assets/WAD are copyrighted and are\n\
NOT included. Move: WASD/arrows, SPACE shoot.\n",
    ),
    make_dir(b"C:\\HORIZON"),
    make_file(
        b"C:\\HORIZON\\README.TXT",
        b"About Horizon (horizon-rust/horizon)\n\
Minecraft 26.3 rewritten in Rust: a native 64-bit\n\
game for Windows/Linux/macOS using Vulkan/DX12.\n\
It needs YOUR OWN copy of Minecraft Java 26.3.\n\
Its binary cannot run inside this 32-bit VGA OS.\n\
Here you get the launcher shell + a built-in demo.\n\
Upstream: github.com/horizon-rust/horizon\n",
    ),
    make_file(
        b"C:\\HORIZON\\HORIZON.TXT",
        b"Horizon status: launcher shell installed.\n\
Real Horizon binary: NOT installed (needs a 64-bit\n\
host OS with Vulkan GPU + your Minecraft files).\n",
    ),
    make_file(
        b"C:\\AUTOEXEC.TXT",
        b"WinFromRust autoexec notes:\n\
Network: QEMU -nic user,model=e1000\n\
Browser needs DNS/TCP - see Downloader app.\n",
    ),
    EMPTY_ENTRY, EMPTY_ENTRY, EMPTY_ENTRY, EMPTY_ENTRY,
    EMPTY_ENTRY, EMPTY_ENTRY, EMPTY_ENTRY, EMPTY_ENTRY,
    EMPTY_ENTRY, EMPTY_ENTRY, EMPTY_ENTRY, EMPTY_ENTRY,
    EMPTY_ENTRY, EMPTY_ENTRY, EMPTY_ENTRY, EMPTY_ENTRY,
];

fn entries() -> &'static mut [FileEntry; MAX_ENTRIES] {
    unsafe { &mut *addr_of_mut!(ENTRIES) }
}

pub fn fs_init() {
    // Entries are const-initialised; nothing to do at boot.
}

pub fn entry_path_slice(entry: &FileEntry) -> &[u8] {
    &entry.path[..entry.path_len as usize]
}

/// Parent directory of a path: "C:\\WINDOWS\\X" -> "C:\\WINDOWS",
/// "C:\\X" -> "C:\\", "C:\\" -> "C:\\".
pub fn parent_of(path: &[u8]) -> &[u8] {
    if path.len() <= 3 {
        return path;
    }
    let mut last: isize = -1;
    let mut i: usize = 0;
    while i < path.len() {
        if path[i] == b'\\' {
            last = i as isize;
        }
        i += 1;
    }
    if last < 0 {
        return path;
    }
    let last = last as usize;
    if last <= 2 {
        &path[..3]
    } else {
        &path[..last]
    }
}

pub fn name_of(path: &[u8]) -> &[u8] {
    let mut start = 0usize;
    let mut i = 0usize;
    while i < path.len() {
        if path[i] == b'\\' {
            start = i + 1;
        }
        i += 1;
    }
    &path[start..]
}

fn eq_trimmed(a: &[u8], b: &[u8]) -> bool {
    // Compare ignoring one trailing backslash (so "C:\\" == "C:").
    let mut alen = a.len();
    let mut blen = b.len();
    if alen > 1 && a[alen - 1] == b'\\' {
        alen -= 1;
    }
    if blen > 1 && b[blen - 1] == b'\\' {
        blen -= 1;
    }
    if alen != blen {
        return false;
    }
    let mut i = 0usize;
    while i < alen {
        if a[i] != b[i] {
            return false;
        }
        i += 1;
    }
    true
}

fn in_dir(entry: &FileEntry, dir: &[u8]) -> bool {
    if entry.path_len == 0 {
        return false;
    }
    let path = entry_path_slice(entry);
    // The root directory entry itself is listed in its parent view too.
    if entry.kind == ENTRY_DIR && eq_trimmed(path, dir) && dir.len() <= 3 {
        return false;
    }
    eq_trimmed(parent_of(path), dir)
}

pub fn count_dir(dir: &[u8]) -> usize {
    let mut count = 0usize;
    let mut pass = 0u8;
    while pass < 2 {
        let want = if pass == 0 { ENTRY_DIR } else { ENTRY_FILE };
        let mut i = 0usize;
        while i < MAX_ENTRIES {
            let e = &entries()[i];
            if e.kind == want && in_dir(e, dir) {
                count += 1;
            }
            i += 1;
        }
        pass += 1;
    }
    count
}

/// Index of the ordinal-th entry in `dir` (directories first), if any.
pub fn entry_at(dir: &[u8], ordinal: usize) -> Option<usize> {
    let mut remaining = ordinal;
    let mut pass = 0u8;
    while pass < 2 {
        let want = if pass == 0 { ENTRY_DIR } else { ENTRY_FILE };
        let mut i = 0usize;
        while i < MAX_ENTRIES {
            let e = &entries()[i];
            if e.kind == want && in_dir(e, dir) {
                if remaining == 0 {
                    return Some(i);
                }
                remaining -= 1;
            }
            i += 1;
        }
        pass += 1;
    }
    None
}

pub fn is_dir(idx: usize) -> bool {
    entries()[idx].kind == ENTRY_DIR
}

pub fn entry_path(idx: usize, out: &mut [u8]) -> usize {
    let e = &entries()[idx];
    let src = entry_path_slice(e);
    let mut i = 0usize;
    while i < src.len() && i < out.len() {
        out[i] = src[i];
        i += 1;
    }
    i
}

pub fn copy_entry_data(idx: usize, out: &mut [u8]) -> usize {
    let e = &entries()[idx];
    if e.kind != ENTRY_FILE {
        return 0;
    }
    let mut n = e.data_len as usize;
    if n > out.len() {
        n = out.len();
    }
    let mut i = 0usize;
    while i < n {
        out[i] = e.data[i];
        i += 1;
    }
    n
}

pub fn exists(path: &[u8]) -> bool {
    find_entry(path).is_some()
}

pub fn find_entry(path: &[u8]) -> Option<usize> {
    let mut i = 0usize;
    while i < MAX_ENTRIES {
        let e = &entries()[i];
        if e.path_len > 0 {
            let p = entry_path_slice(e);
            if p.len() == path.len() {
                let mut same = true;
                let mut j = 0usize;
                while j < p.len() {
                    if p[j] != path[j] {
                        same = false;
                        break;
                    }
                    j += 1;
                }
                if same {
                    return Some(i);
                }
            }
        }
        i += 1;
    }
    None
}

/// Create or overwrite a file with `data` (truncated to MAX_DATA).
pub fn write_file(path: &[u8], data: &[u8]) -> bool {
    if path.is_empty() || path.len() > MAX_PATH {
        return false;
    }
    if let Some(idx) = find_entry(path) {
        let e = &mut entries()[idx];
        if e.kind != ENTRY_FILE {
            return false;
        }
        let mut n = data.len();
        if n > MAX_DATA {
            n = MAX_DATA;
        }
        let mut i = 0usize;
        while i < n {
            e.data[i] = data[i];
            i += 1;
        }
        e.data_len = n as u16;
        return true;
    }
    let mut i = 0usize;
    while i < MAX_ENTRIES {
        if entries()[i].path_len == 0 {
            let e = &mut entries()[i];
            let mut j = 0usize;
            while j < path.len() {
                e.path[j] = path[j];
                j += 1;
            }
            e.path_len = path.len() as u8;
            e.kind = ENTRY_FILE;
            let mut n = data.len();
            if n > MAX_DATA {
                n = MAX_DATA;
            }
            let mut k = 0usize;
            while k < n {
                e.data[k] = data[k];
                k += 1;
            }
            e.data_len = n as u16;
            return true;
        }
        i += 1;
    }
    false
}

pub fn delete_entry(idx: usize) {
    let e = &mut entries()[idx];
    e.path_len = 0;
    e.kind = 0;
    e.data_len = 0;
}

pub fn total_files() -> usize {
    let mut count = 0usize;
    let mut i = 0usize;
    while i < MAX_ENTRIES {
        if entries()[i].kind == ENTRY_FILE {
            count += 1;
        }
        i += 1;
    }
    count
}

/// Append a DIR-style listing of `dir` to a window's text buffer.
pub fn append_dir_listing(win: &mut Window, dir: &[u8]) {
    let mut pass = 0u8;
    while pass < 2 {
        let want = if pass == 0 { ENTRY_DIR } else { ENTRY_FILE };
        let mut i = 0usize;
        while i < MAX_ENTRIES {
            let e = &entries()[i];
            if e.kind == want && in_dir(e, dir) {
                let name = name_of(entry_path_slice(e));
                if e.kind == ENTRY_DIR {
                    win.append_str(b"[DIR] ");
                } else {
                    win.append_str(b"      ");
                }
                win.append_str(name);
                if e.kind == ENTRY_DIR {
                    win.append_str(b"\\");
                }
                win.append_str(b"\n");
            }
            i += 1;
        }
        pass += 1;
    }
}

/// Draw the explorer contents (box/title already drawn by Window::draw).
pub fn draw_explorer(win: &Window) {
    let inner_x = win.x + 1;
    let inner_y = win.y + 2;
    let max_x = win.x + win.w - 1;
    let max_y = win.y + win.h - 1;

    // Location line.
    vga::text_clipped(inner_x, inner_y, max_x, b"Location: ", vga::ATTR_WINDOW_BODY);
    vga::text_clipped(inner_x + 10, inner_y, max_x, win.path_slice(), vga::ATTR_WINDOW_BODY);

    let mut row = inner_y + 1;
    let hint_row = max_y - 1;
    let mut ordinal = 0usize;
    let mut pass = 0u8;
    while pass < 2 && row < hint_row {
        let want = if pass == 0 { ENTRY_DIR } else { ENTRY_FILE };
        let mut i = 0usize;
        while i < MAX_ENTRIES && row < hint_row {
            let e = &entries()[i];
            if e.kind == want && in_dir(e, win.path_slice()) {
                let marker: &[u8] = if ordinal == win.sel { b">" } else { b" " };
                let name = name_of(entry_path_slice(e));
                // Build one display line in a scratch buffer.
                let mut line = [b' '; 76];
                let mut llen = 0usize;
                let push = |line: &mut [u8; 76], llen: &mut usize, b: u8| {
                    if *llen < line.len() {
                        line[*llen] = b;
                        *llen += 1;
                    }
                };
                push(&mut line, &mut llen, marker[0]);
                push(&mut line, &mut llen, b' ');
                if e.kind == ENTRY_DIR {
                    let tag = b"[DIR]";
                    let mut t = 0usize;
                    while t < tag.len() {
                        push(&mut line, &mut llen, tag[t]);
                        t += 1;
                    }
                } else {
                    let tag = b"[FIL]";
                    let mut t = 0usize;
                    while t < tag.len() {
                        push(&mut line, &mut llen, tag[t]);
                        t += 1;
                    }
                }
                push(&mut line, &mut llen, b' ');
                let mut t = 0usize;
                while t < name.len() {
                    push(&mut line, &mut llen, name[t]);
                    t += 1;
                }
                if e.kind == ENTRY_DIR {
                    push(&mut line, &mut llen, b'\\');
                } else {
                    push(&mut line, &mut llen, b' ');
                    push(&mut line, &mut llen, b'(');
                    let mut size = e.data_len as usize;
                    let mut digits = [0u8; 8];
                    let mut nd = 0usize;
                    if size == 0 {
                        push(&mut line, &mut llen, b'0');
                    } else {
                        while size > 0 && nd < digits.len() {
                            digits[nd] = b'0' + (size % 10) as u8;
                            size /= 10;
                            nd += 1;
                        }
                        while nd > 0 {
                            nd -= 1;
                            push(&mut line, &mut llen, digits[nd]);
                        }
                    }
                    push(&mut line, &mut llen, b'B');
                    push(&mut line, &mut llen, b')');
                }
                vga::text_clipped(inner_x, row, max_x, &line[..llen],
                                  vga::ATTR_WINDOW_BODY);
                ordinal += 1;
                row += 1;
            }
            i += 1;
        }
        pass += 1;
    }

    if ordinal == 0 && row < hint_row {
        vga::text_clipped(inner_x, row, max_x, b"(empty folder)",
                          vga::ATTR_WINDOW_BODY);
    }
    if hint_row > inner_y {
        vga::text_clipped(inner_x, hint_row, max_x,
                          b"Enter open | Bksp parent | Del delete | F3 new file",
                          vga::ATTR_WINDOW_BODY);
    }
}
