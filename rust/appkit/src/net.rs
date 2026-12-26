//! Fetches a file over HTTPS with what Windows has built in (WinHTTP): its certificates, its proxy settings.

use std::sync::atomic::{AtomicBool, Ordering::Relaxed};

use windows::Win32::Networking::WinHttp::*;
use windows::core::{PCWSTR, w};

use crate::sys::Wide;

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum NetError {
    /// No connection, no such server, or a bad certificate; the Windows error number.
    NoAnswer(u32),
    /// The server answered with something else than 200.
    Status(u32),
    TooLarge,
    /// `stop` was set.
    Stopped,
    BadAddress,
}

/// `https://host/path`. Plain `http` only for this PC itself (tests).
fn split(url: &str) -> Option<(bool, &str, u16, &str)> {
    let (tls, rest) = match url.strip_prefix("https://") {
        Some(r) => (true, r),
        None => (false, url.strip_prefix("http://")?),
    };
    let (host, path) = rest.split_at(rest.find('/')?);
    let (host, port) = match host.split_once(':') {
        Some((h, p)) => (h, p.parse().ok()?),
        None => (host, if tls { 443 } else { 80 }),
    };
    let plain = |b: u8| b.is_ascii_alphanumeric() || matches!(b, b'.' | b'-');
    let ok = !host.is_empty() && host.bytes().all(plain) && path.bytes().all(|b| b.is_ascii_graphic());
    (ok && (tls || host == "127.0.0.1")).then_some((tls, host, port, path))
}

struct Handle(*mut core::ffi::c_void);
impl Handle {
    fn new(h: *mut core::ffi::c_void) -> Result<Handle, NetError> {
        if h.is_null() { Err(last()) } else { Ok(Handle(h)) }
    }
}
impl Drop for Handle {
    fn drop(&mut self) {
        // SAFETY: made by WinHTTP and closed once.
        unsafe { _ = WinHttpCloseHandle(self.0) };
    }
}

fn last() -> NetError {
    NetError::NoAnswer(windows::core::Error::from_thread().code().0 as u32 & 0xFFFF)
}

/// The whole file, at most `max` bytes. `agent`: name and version of the app, nothing about the user. `headers`:
/// extra lines, each ending with `\r\n`. `progress` gets the bytes so far and the full size when the server says it.
/// Blocks: call it from a worker thread.
pub fn get(
    agent: &str,
    url: &str,
    headers: &str,
    max: usize,
    stop: &AtomicBool,
    progress: &mut dyn FnMut(usize, Option<usize>),
) -> Result<Vec<u8>, NetError> {
    let (tls, host, port, path) = split(url).ok_or(NetError::BadAddress)?;
    let (agent, host, path, headers) = (Wide::new(agent), Wide::new(host), Wide::new(path), Wide::new(headers));
    // SAFETY: all texts and buffers outlive the calls, sizes match, and the handles close in reverse order.
    unsafe {
        let access = if tls { WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY } else { WINHTTP_ACCESS_TYPE_NO_PROXY };
        let session = Handle::new(WinHttpOpen(agent.p(), access, PCWSTR::null(), PCWSTR::null(), 0))?;
        _ = WinHttpSetTimeouts(session.0, 10_000, 10_000, 15_000, 20_000);
        let server = Handle::new(WinHttpConnect(session.0, host.p(), port, 0))?;
        let flags = if tls { WINHTTP_FLAG_SECURE } else { WINHTTP_OPEN_REQUEST_FLAGS(0) };
        let none = PCWSTR::null();
        let r = Handle::new(WinHttpOpenRequest(server.0, w!("GET"), path.p(), none, none, std::ptr::null(), flags))?;
        let extra = headers.text().split(|&c| c == 0).next().filter(|h| !h.is_empty());
        WinHttpSendRequest(r.0, extra, None, 0, 0, 0).map_err(|_| last())?;
        WinHttpReceiveResponse(r.0, std::ptr::null_mut()).map_err(|_| last())?;
        match number(&r, WINHTTP_QUERY_STATUS_CODE).unwrap_or(0) {
            200 => {}
            s => return Err(NetError::Status(s)),
        }
        let size = number(&r, WINHTTP_QUERY_CONTENT_LENGTH).map(|n| n as usize);
        if size.is_some_and(|n| n > max) {
            return Err(NetError::TooLarge);
        }
        let mut out = Vec::new();
        let mut part = vec![0u8; 64 << 10];
        loop {
            if stop.load(Relaxed) {
                return Err(NetError::Stopped);
            }
            let mut n = 0;
            WinHttpReadData(r.0, part.as_mut_ptr().cast(), part.len() as u32, &mut n).map_err(|_| last())?;
            if n == 0 {
                if size.is_some_and(|s| out.len() < s) {
                    return Err(NetError::NoAnswer(ERROR_WINHTTP_CONNECTION_ERROR));
                }
                return Ok(out);
            }
            if out.len() + n as usize > max {
                return Err(NetError::TooLarge);
            }
            out.extend_from_slice(&part[..n as usize]);
            progress(out.len(), size);
        }
    }
}

fn number(r: &Handle, what: u32) -> Option<u32> {
    let (mut n, mut len) = (0u32, 4u32);
    // SAFETY: a 4-byte buffer for a number, as the flag asks.
    let ok = unsafe {
        WinHttpQueryHeaders(
            r.0,
            what | WINHTTP_QUERY_FLAG_NUMBER,
            PCWSTR::null(),
            Some((&raw mut n).cast()),
            &mut len,
            std::ptr::null_mut(),
        )
    };
    ok.ok().map(|_| n)
}

/// One answer per request for tests: `answer(path)` gives status and body; "/cut" ends one byte early. Returns the address.
#[cfg(test)]
pub fn test_server(answer: impl Fn(&str) -> (u32, Vec<u8>) + Send + 'static) -> String {
    use std::io::{Read, Write};
    let l = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
    let at = format!("http://{}", l.local_addr().unwrap());
    std::thread::spawn(move || {
        for s in l.incoming() {
            let Ok(mut s) = s else { return };
            let mut head = Vec::new();
            let mut b = [0u8; 1];
            while !head.ends_with(b"\r\n\r\n") && s.read(&mut b).is_ok_and(|n| n == 1) {
                head.push(b[0]);
            }
            let line = String::from_utf8_lossy(&head).into_owned();
            let path = line.split(' ').nth(1).unwrap_or("");
            let (status, body) = answer(path);
            let size = body.len() + (path == "/cut") as usize;
            let head = format!("HTTP/1.1 {status} X\r\nContent-Length: {size}\r\nConnection: close\r\n\r\n");
            _ = s.write_all(head.as_bytes()).and_then(|_| s.write_all(&body));
        }
    });
    at
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn addresses() {
        assert_eq!(split("https://a.b/c?d=e"), Some((true, "a.b", 443, "/c?d=e")));
        assert_eq!(split("http://127.0.0.1:80/x"), Some((false, "127.0.0.1", 80, "/x")));
        for bad in
            ["http://a.b/c", "http://127.0.0.1.evil.com/x", "ftp://a/b", "https:///x", "https://a", "https://a@b/c"]
        {
            assert_eq!(split(bad), None, "{bad}");
        }
    }

    #[test]
    fn gets_files_and_says_what_went_wrong() {
        let at = test_server(|p| match p {
            "/file" | "/cut" => (200, vec![7; 200_000]),
            _ => (404, b"no".to_vec()),
        });
        let stop = AtomicBool::new(false);
        let get = |p: &str, max| super::get("t/1", &format!("{at}{p}"), "X-A: b\r\n", max, &stop, &mut |_, _| {});
        assert_eq!(get("/file", 1 << 20).unwrap(), vec![7; 200_000]);
        assert_eq!(get("/cut", 1 << 20), Err(NetError::NoAnswer(12030)));
        assert_eq!(get("/file", 1000), Err(NetError::TooLarge));
        assert_eq!(get("/other", 1000), Err(NetError::Status(404)));
        stop.store(true, Relaxed);
        assert_eq!(get("/file", 1 << 20), Err(NetError::Stopped));
        stop.store(false, Relaxed);
        let gone = super::get("t/1", "http://127.0.0.1:1/x", "", 10, &stop, &mut |_, _| {});
        assert!(matches!(gone, Err(NetError::NoAnswer(_))));
    }
}
