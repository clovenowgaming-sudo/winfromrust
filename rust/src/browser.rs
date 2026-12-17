//! Text-mode web browser + file downloader front-ends.
//! Page bytes come from the C HTTP client (kernel/net.c) into a
//! static buffer; this module renders HTML-ish content to the
//! 80x25 VGA text window (tags stripped, entities decoded,
//! script/style skipped) and handles the URL input fields.

use core::ptr::{addr_of, addr_of_mut};

use crate::net;
use crate::vga;
use crate::window::Window;

pub const PAGE_CAP: usize = 16384;
const DL_CAP: usize = 8192;

static mut PAGE: [u8; PAGE_CAP] = [0; PAGE_CAP];
static mut PAGE_LEN: usize = 0;
static mut CURRENT_URL: [u8; 256] = [0; 256];
static mut CURRENT_LEN: usize = 0;
static mut DL_BUF: [u8; DL_CAP] = [0; DL_CAP];

fn page_mut() -> &'static mut [u8; PAGE_CAP] {
    unsafe { &mut *addr_of_mut!(PAGE) }
}

fn page_slice() -> &'static [u8] {
    let len = unsafe { *addr_of!(PAGE_LEN) };
    let page = unsafe { &*addr_of!(PAGE) };
    &page[..len]
}

pub fn page_len() -> usize {
    unsafe { *addr_of!(PAGE_LEN) }
}

pub fn set_page_text(s: &[u8]) {
    let page = page_mut();
    let mut n = s.len();
    if n > PAGE_CAP {
        n = PAGE_CAP;
    }
    let mut i = 0usize;
    while i < n {
        page[i] = s[i];
        i += 1;
    }
    unsafe {
        *addr_of_mut!(PAGE_LEN) = n;
    }
}

pub fn set_current_url(s: &[u8]) {
    let url = unsafe { &mut *addr_of_mut!(CURRENT_URL) };
    let mut n = s.len();
    if n > url.len() {
        n = url.len();
    }
    let mut i = 0usize;
    while i < n {
        url[i] = s[i];
        i += 1;
    }
    unsafe {
        *addr_of_mut!(CURRENT_LEN) = n;
    }
}

pub fn copy_current_url(out: &mut [u8]) -> usize {
    let url = unsafe { &*addr_of!(CURRENT_URL) };
    let len = unsafe { *addr_of!(CURRENT_LEN) };
    let mut n = len;
    if n > out.len() {
        n = out.len();
    }
    let mut i = 0usize;
    while i < n {
        out[i] = url[i];
        i += 1;
    }
    n
}

pub fn current_url_slice() -> &'static [u8] {
    let url = unsafe { &*addr_of!(CURRENT_URL) };
    let len = unsafe { *addr_of!(CURRENT_LEN) };
    &url[..len]
}

pub fn download_buffer() -> &'static mut [u8; DL_CAP] {
    unsafe { &mut *addr_of_mut!(DL_BUF) }
}

/// Fetch `url` into the page buffer; on error the page shows an
/// explanation. Returns (status_or_error, body_len).
pub fn fetch(url: &[u8]) -> (i32, usize) {
    set_current_url(url);
    let page = page_mut();
    let (code, len) = net::http_get(url, page);
    if code > 0 {
        unsafe {
            *addr_of_mut!(PAGE_LEN) = len;
        }
        (code, len)
    } else {
        set_error_page(code);
        (code, 0)
    }
}

/// Fetch `url` into the download buffer (used by the Downloader app).
pub fn fetch_download(url: &[u8]) -> (i32, usize) {
    let buf = download_buffer();
    net::http_get(url, buf)
}

fn set_error_page(code: i32) {
    let mut buf = [0u8; 640];
    let mut len = 0usize;
    let mut push_str = |buf: &mut [u8; 640], len: &mut usize, s: &[u8]| {
        let mut i = 0usize;
        while i < s.len() && *len < buf.len() {
            buf[*len] = s[i];
            *len += 1;
            i += 1;
        }
    };
    push_str(&mut buf, &mut len, b"WinFromRust Browser\n\n");
    match code {
        -109 => {
            push_str(&mut buf, &mut len,
                     b"This address uses HTTPS (TLS).\n\
The TLS stack is not included in OS 0.2 yet, so the\n\
encrypted connection cannot be opened.\n\n\
Try the http:// version of the same site if it has one\n\
(for example http://example.com/ works over HTTP).\n");
        }
        -103 => {
            push_str(&mut buf, &mut len,
                     b"No network interface card found.\n\n\
Boot with an e1000 NIC, for example:\n\
  qemu-system-i386 -nic user,model=e1000 ...\n\
The make run / make smoke scripts already do this.\n");
        }
        -101 => {
            push_str(&mut buf, &mut len,
                     b"DNS lookup failed.\n\n\
The built-in resolver talks to 10.0.2.3 (QEMU user-net).\n\
Check the host name spelling, or try an IP-literal URL\n\
or http://example.com/ which is known to resolve.\n");
        }
        -102 => {
            push_str(&mut buf, &mut len,
                     b"TCP connection timed out.\n\n\
The server did not answer the SYN. In QEMU user-net,\n\
outbound connections go through the host NAT.\n");
        }
        -104 => {
            push_str(&mut buf, &mut len,
                     b"ARP timeout: the gateway (10.0.2.2) did not answer.\n\
In QEMU user-net this should be instant; check the NIC model\n\
is e1000 (-nic user,model=e1000).\n");
        }
        -105 => {
            push_str(&mut buf, &mut len,
                     b"The server reset the connection (TCP RST).\n");
        }
        -100 => {
            push_str(&mut buf, &mut len,
                     b"Invalid URL. Use the form http://host/path\n\
Example: http://example.com/\n");
        }
        _ => {
            push_str(&mut buf, &mut len, b"Network error, code: ");
            // append decimal code
            let mut value = 0i64 + code as i64;
            let mut digits = [0u8; 12];
            let mut nd = 0usize;
            if value < 0 {
                push_str(&mut buf, &mut len, b"-");
                value = -value;
            }
            if value == 0 {
                digits[nd] = b'0';
                nd += 1;
            }
            while value > 0 && nd < digits.len() {
                digits[nd] = b'0' + (value % 10) as u8;
                value /= 10;
                nd += 1;
            }
            while nd > 0 {
                nd -= 1;
                let b = digits[nd];
                push_str(&mut buf, &mut len, &[b]);
            }
            push_str(&mut buf, &mut len, b"\n");
        }
    }
    set_page_text(&buf[..len]);
}

// -- HTML-ish renderer ---------------------------------------------------------

struct Renderer {
    x: usize,
    start_y: usize,
    max_x: usize,
    max_y: usize,
    scroll: usize,
    draw: bool,
    cx: usize,
    cy: usize,
    line: usize,
}

impl Renderer {
    fn newline(&mut self) {
        self.cx = self.x;
        self.line += 1;
        if self.line == self.scroll {
            self.cy = self.start_y;
        } else if self.line > self.scroll {
            self.cy += 1;
        }
    }

    fn put(&mut self, b: u8) {
        if self.cx >= self.max_x {
            self.newline();
        }
        if self.draw && self.line >= self.scroll && self.cy < self.max_y {
            vga::put_char(self.cx, self.cy, b, vga::ATTR_WINDOW_BODY);
        }
        self.cx += 1;
    }

    fn space(&mut self) {
        if self.cx > self.x {
            self.put(b' ');
        }
    }
}

fn render_page(scroll: usize, draw: bool, x: usize, y: usize,
               max_x: usize, max_y: usize) -> usize {
    let page = page_slice();
    let mut r = Renderer {
        x,
        start_y: y,
        max_x,
        max_y,
        scroll,
        draw,
        cx: x,
        cy: y,
        line: 0,
    };
    let mut in_tag = false;
    let mut in_script = false;
    let mut pending_space = false;
    let mut tag = [0u8; 16];
    let mut tag_len = 0usize;
    let mut i = 0usize;

    while i < page.len() {
        let b = page[i];
        i += 1;
        if in_tag {
            if b == b'>' {
                let name = &tag[..tag_len];
                let (is_script, is_block) = classify_tag(name);
                if is_script {
                    in_script = !starts_with(name, b"/");
                }
                if is_block {
                    r.newline();
                    pending_space = false;
                }
                in_tag = false;
                tag_len = 0;
            } else if b != b' ' && b != b'\t' && b != b'\n' && b != b'\r' {
                if tag_len < tag.len() {
                    tag[tag_len] = lower(b);
                    tag_len += 1;
                }
            }
            continue;
        }
        if in_script {
            // Skip until the closing </script...> / </style...> tag.
            if b == b'<' {
                in_tag = true;
                tag_len = 0;
            }
            continue;
        }
        if b == b'<' {
            in_tag = true;
            tag_len = 0;
            pending_space = false;
            continue;
        }
        if b == b'&' {
            // Entity references: &amp; &lt; &gt; &quot; &#39; &nbsp;
            let decoded = decode_entity(page, i);
            if let Some((ch, consumed)) = decoded {
                if pending_space {
                    r.space();
                    pending_space = false;
                }
                if ch == b' ' {
                    pending_space = true;
                } else {
                    r.put(ch);
                }
                i += consumed;
                continue;
            }
            // Unknown entity: emit '&' literally.
            if pending_space {
                r.space();
                pending_space = false;
            }
            r.put(b'&');
            continue;
        }
        if b == b' ' || b == b'\t' || b == b'\r' || b == b'\n' {
            pending_space = true;
            continue;
        }
        if b >= 32 && b < 127 {
            if pending_space {
                r.space();
                pending_space = false;
            }
            r.put(b);
        }
    }
    r.line + 1
}

fn classify_tag(name: &[u8]) -> (bool, bool) {
    // Returns (is_script_or_style, is_block_boundary).
    let stripped: &[u8] = if starts_with(name, b"/") {
        &name[1..]
    } else {
        name
    };
    let is_script = eq(name, b"script") || eq(name, b"style")
        || eq(stripped, b"script") || eq(stripped, b"style");
    let is_block = eq(stripped, b"br") || eq(stripped, b"p")
        || eq(stripped, b"div") || eq(stripped, b"li")
        || eq(stripped, b"h1") || eq(stripped, b"h2")
        || eq(stripped, b"h3") || eq(stripped, b"tr");
    (is_script, is_block)
}

fn decode_entity(page: &[u8], start: usize) -> Option<(u8, usize)> {
    // page[start] is just after '&'; consumed counts bytes after '&'
    // including the terminating ';'.
    let rest = &page[start..];
    let table: &[(&[u8], u8)] = &[
        (b"amp;", b'&'),
        (b"lt;", b'<'),
        (b"gt;", b'>'),
        (b"quot;", b'"'),
        (b"#39;", b'\''),
        (b"nbsp;", b' '),
    ];
    let mut t = 0usize;
    while t < table.len() {
        let (name, ch) = table[t];
        if rest.len() >= name.len() && eq(&rest[..name.len()], name) {
            return Some((ch, name.len()));
        }
        t += 1;
    }
    None
}

fn eq(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut i = 0usize;
    while i < a.len() {
        if a[i] != b[i] {
            return false;
        }
        i += 1;
    }
    true
}

fn starts_with(s: &[u8], prefix: &[u8]) -> bool {
    s.len() >= prefix.len() && eq(&s[..prefix.len()], prefix)
}

fn lower(b: u8) -> u8 {
    if b >= b'A' && b <= b'Z' {
        b + 32
    } else {
        b
    }
}

pub fn page_line_count() -> usize {
    render_page(0, false, 0, 0, 78, 0)
}

const HOME_LINES: &[&[u8]] = &[
    b"WinFromRust Browser (text mode)",
    b"",
    b"Press F8, type an http:// URL and press ENTER.",
    b"Try:  http://example.com/",
    b"",
    b"HTTP works over the built-in TCP/IP stack",
    b"(e1000 NIC + DNS + TCP, see kernel/net.c).",
    b"HTTPS needs a TLS stack, not included yet:",
    b"https:// pages show an explanation page instead.",
    b"",
    b"PgUp/PgDn scroll, F7 reloads, TAB switches apps.",
];

pub fn draw_browser(win: &Window) {
    let inner_x = win.x + 1;
    let mut top = win.y + 2;
    let max_x = win.x + win.w - 1;
    let status_row = win.y + win.h - 2;

    if win.mode == 1 {
        // URL editing line.
        vga::text_clipped(inner_x, top, max_x, b"URL: ", vga::ATTR_WINDOW_BODY);
        vga::text_clipped(inner_x + 5, top, max_x, &win.input[..win.input_len],
                          vga::ATTR_WINDOW_BODY);
        let cursor_x = inner_x + 5 + win.input_len;
        if cursor_x < max_x {
            vga::put_char(cursor_x, top, b'_', vga::ATTR_WINDOW_BODY);
        }
        top += 1;
    }

    if page_len() == 0 {
        let mut row = top;
        let mut i = 0usize;
        while i < HOME_LINES.len() && row < status_row {
            vga::text_clipped(inner_x, row, max_x, HOME_LINES[i],
                              vga::ATTR_WINDOW_BODY);
            row += 1;
            i += 1;
        }
    } else {
        render_page(win.scroll, true, inner_x, top, max_x, status_row);
    }

    let hint: &[u8] = if win.mode == 1 {
        b"Editing URL - ENTER go, ESC cancel"
    } else {
        b"F8 edit URL | F7 reload | PgUp/PgDn scroll"
    };
    vga::text_clipped(inner_x, status_row, max_x, hint, vga::ATTR_WINDOW_BODY);
}

pub fn draw_downloader(win: &Window) {
    let inner_x = win.x + 1;
    let inner_y = win.y + 2;
    let max_x = win.x + win.w - 1;
    let prompt_row = win.y + win.h - 2;

    // Log text above the prompt (last rows reserved).
    win.draw_buffer(&win.text[..win.text_len], inner_x, inner_y, max_x,
                    prompt_row, 0);

    vga::text_clipped(inner_x, prompt_row, max_x, b"URL> ", vga::ATTR_WINDOW_BODY);
    vga::text_clipped(inner_x + 5, prompt_row, max_x, &win.input[..win.input_len],
                      vga::ATTR_WINDOW_BODY);
    let cursor_x = inner_x + 5 + win.input_len;
    if cursor_x < max_x {
        vga::put_char(cursor_x, prompt_row, b'_', vga::ATTR_WINDOW_BODY);
    }
}
