//! FFI wrapper for the C network stack (kernel/net.c, include/net.h).

use core::ptr::addr_of_mut;

extern "C" {
    fn net_http_get(url: *const u8, url_len: u32, out: *mut u8,
                    out_cap: u32, out_len: *mut u32) -> i32;
    fn net_state() -> u32;
    fn net_ping(ip: *const u8, ip_len: u32, elapsed: *mut u32) -> i32;
}

/// Fetch `url` into `out`. Returns (HTTP status or negative error, body len).
/// Negative codes: -100 bad URL, -101 DNS, -102 timeout, -103 no NIC,
/// -104 ARP, -105 TCP reset, -106 bad HTTP, -109 https (TLS) unsupported.
pub fn http_get(url: &[u8], out: &mut [u8]) -> (i32, usize) {
    let mut len: u32 = 0;
    let code = unsafe {
        net_http_get(url.as_ptr(), url.len() as u32, out.as_mut_ptr(),
                     out.len() as u32, addr_of_mut!(len) as *mut u32)
    };
    if code < 0 {
        (code, 0)
    } else {
        (code, len as usize)
    }
}

pub const NET_UP: u32 = 1;
pub const NET_DNS_OK: u32 = 2;
pub const NET_GATEWAY_KNOWN: u32 = 4;

pub fn state() -> u32 {
    unsafe { net_state() }
}

/// Ping a dotted IPv4 literal; returns round-trip in 10 ms ticks.
pub fn ping(ip: &[u8]) -> Option<u32> {
    let mut elapsed: u32 = 0;
    let rc = unsafe {
        net_ping(ip.as_ptr(), ip.len() as u32,
                 addr_of_mut!(elapsed) as *mut u32)
    };
    if rc == 0 {
        Some(elapsed)
    } else {
        None
    }
}
