//! Reads zip files (stored and deflated entries). Everything is checked before a byte is handed out: names that
//! could leave the target folder, sizes, and each file's CRC.

use std::fmt;

/// Largest zip and largest total unpacked size this reader accepts.
#[derive(Clone, Copy)]
pub struct Limits {
    pub zip_bytes: usize,
    pub file_bytes: usize,
    pub total_bytes: usize,
    pub files: usize,
}

impl Default for Limits {
    fn default() -> Self {
        Limits { zip_bytes: 64 << 20, file_bytes: 128 << 20, total_bytes: 256 << 20, files: 4096 }
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum ZipError {
    NotAZip,
    CutOff,
    BadName,
    TooLarge,
    Unsupported,
    Damaged,
}

impl fmt::Display for ZipError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            ZipError::NotAZip => "This isn't a zip file.",
            ZipError::CutOff | ZipError::Damaged => "The zip file is damaged. Download it again.",
            ZipError::BadName => "The zip file holds a file name that isn't allowed.",
            ZipError::TooLarge => "The zip file is too large.",
            ZipError::Unsupported => "The zip file uses a format this app can't read.",
        })
    }
}

pub struct Entry {
    /// Relative path with `/` between folders, already checked by [`safe_name`].
    pub name: String,
    pub data: Vec<u8>,
}

/// Unpacks the whole zip in memory. Either every file is fine, or nothing is returned.
pub fn read(z: &[u8], limits: Limits) -> Result<Vec<Entry>, ZipError> {
    if z.len() > limits.zip_bytes {
        return Err(ZipError::TooLarge);
    }
    let end = find_end(z)?;
    let count = u16_at(z, end + 10)? as usize;
    let mut at = u32_at(z, end + 16)? as usize;
    if count > limits.files {
        return Err(ZipError::TooLarge);
    }
    let mut out: Vec<Entry> = Vec::new();
    let mut total = 0usize;
    for _ in 0..count {
        if u32_at(z, at)? != 0x0201_4b50 {
            return Err(ZipError::Damaged);
        }
        let flags = u16_at(z, at + 8)?;
        let method = u16_at(z, at + 10)?;
        let crc = u32_at(z, at + 16)?;
        let packed = u32_at(z, at + 20)? as usize;
        let size = u32_at(z, at + 24)? as usize;
        let name_len = u16_at(z, at + 28)? as usize;
        let skip = u16_at(z, at + 30)? as usize + u16_at(z, at + 32)? as usize;
        let local = u32_at(z, at + 42)? as usize;
        let name = slice(z, at + 46, name_len)?;
        at += 46 + name_len + skip;
        let name = std::str::from_utf8(name).map_err(|_| ZipError::BadName)?.replace('\\', "/");
        if name.ends_with('/') {
            safe_name(name.trim_end_matches('/'))?;
            continue;
        }
        safe_name(&name)?;
        if flags & 1 != 0 {
            return Err(ZipError::Unsupported); // encrypted
        }
        total = total.saturating_add(size);
        if size > limits.file_bytes || total > limits.total_bytes {
            return Err(ZipError::TooLarge);
        }
        if out.iter().any(|e| e.name.eq_ignore_ascii_case(&name)) {
            return Err(ZipError::BadName);
        }
        if u32_at(z, local)? != 0x0403_4b50 {
            return Err(ZipError::Damaged);
        }
        let start = local + 30 + u16_at(z, local + 26)? as usize + u16_at(z, local + 28)? as usize;
        let raw = slice(z, start, packed)?;
        let data = match method {
            0 if packed == size => raw.to_vec(),
            8 => inflate(raw, size)?,
            0 => return Err(ZipError::Damaged),
            _ => return Err(ZipError::Unsupported),
        };
        if crc32(&data) != crc {
            return Err(ZipError::Damaged);
        }
        out.push(Entry { name, data });
    }
    if out.is_empty() { Err(ZipError::NotAZip) } else { Ok(out) }
}

/// Only plain relative names Windows keeps as they are: no drive, no `..`, no reserved device names, no endings
/// Windows would silently drop.
pub fn safe_name(name: &str) -> Result<(), ZipError> {
    let ok_part = |p: &str| {
        let stem = p.split('.').next().unwrap_or("").trim_end();
        let device = ["CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"].iter().any(|d| stem.eq_ignore_ascii_case(d))
            || (stem.chars().count() == 4
                && stem.get(..3).is_some_and(|s| s.eq_ignore_ascii_case("COM") || s.eq_ignore_ascii_case("LPT")));
        !p.is_empty()
            && !p.ends_with(['.', ' '])
            && !device
            && !p.chars().any(|c| (c as u32) < 0x20 || matches!(c, ':' | '*' | '?' | '"' | '<' | '>' | '|' | '\\'))
    };
    if name.len() <= 200 && name.split('/').all(ok_part) { Ok(()) } else { Err(ZipError::BadName) }
}

fn slice(z: &[u8], at: usize, len: usize) -> Result<&[u8], ZipError> {
    at.checked_add(len).and_then(|end| z.get(at..end)).ok_or(ZipError::CutOff)
}
fn u16_at(z: &[u8], at: usize) -> Result<u16, ZipError> {
    slice(z, at, 2).map(|b| u16::from_le_bytes([b[0], b[1]]))
}
fn u32_at(z: &[u8], at: usize) -> Result<u32, ZipError> {
    slice(z, at, 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
}

/// The end record sits in the last 22 bytes, or earlier when the zip has a comment (at most 65,535 bytes).
fn find_end(z: &[u8]) -> Result<usize, ZipError> {
    let last = z.len().checked_sub(22).ok_or(ZipError::NotAZip)?;
    let first = last.saturating_sub(65_535);
    (first..=last).rev().find(|&i| z[i..].starts_with(b"PK\x05\x06")).ok_or(ZipError::NotAZip)
}

pub fn crc32(data: &[u8]) -> u32 {
    const TABLE: [u32; 256] = {
        let mut t = [0u32; 256];
        let mut i = 0;
        while i < 256 {
            let mut c = i as u32;
            let mut k = 0;
            while k < 8 {
                c = if c & 1 != 0 { 0xEDB8_8320 ^ (c >> 1) } else { c >> 1 };
                k += 1;
            }
            t[i] = c;
            i += 1;
        }
        t
    };
    !data.iter().fold(!0u32, |c, &b| TABLE[((c ^ b as u32) & 255) as usize] ^ (c >> 8))
}

// ---- deflate (RFC 1951) ----

struct Bits<'a> {
    data: &'a [u8],
    at: usize,
    buf: u32,
    have: u32,
}

impl Bits<'_> {
    fn take(&mut self, n: u32) -> Result<u32, ZipError> {
        while self.have < n {
            let b = *self.data.get(self.at).ok_or(ZipError::CutOff)?;
            self.at += 1;
            self.buf |= (b as u32) << self.have;
            self.have += 8;
        }
        let v = self.buf & ((1 << n) - 1);
        self.buf >>= n;
        self.have -= n;
        Ok(v)
    }
}

/// Canonical Huffman code: how many codes each length has, and the symbols in code order.
struct Huffman {
    count: [u16; 16],
    symbols: Vec<u16>,
}

impl Huffman {
    fn new(lengths: &[u8]) -> Result<Huffman, ZipError> {
        let mut count = [0u16; 16];
        for &l in lengths {
            count[l as usize] += 1;
        }
        count[0] = 0;
        let mut left = 1i32;
        for &c in &count[1..] {
            left = left * 2 - c as i32;
            if left < 0 {
                return Err(ZipError::Damaged);
            }
        }
        // An incomplete code is only allowed when it has one symbol at most (RFC 1951, 3.2.7).
        if left > 0 && count.iter().sum::<u16>() > 1 {
            return Err(ZipError::Damaged);
        }
        let mut offset = [0usize; 16];
        for i in 1..16 {
            offset[i] = offset[i - 1] + count[i - 1] as usize;
        }
        let mut symbols = vec![0u16; count.iter().sum::<u16>() as usize];
        for (s, &l) in lengths.iter().enumerate().filter(|(_, l)| **l != 0) {
            symbols[offset[l as usize]] = s as u16;
            offset[l as usize] += 1;
        }
        Ok(Huffman { count, symbols })
    }

    fn decode(&self, b: &mut Bits) -> Result<u16, ZipError> {
        let (mut code, mut first, mut index) = (0i32, 0i32, 0i32);
        for &c in &self.count[1..] {
            code |= b.take(1)? as i32;
            let c = c as i32;
            if code - first < c {
                return Ok(self.symbols[(index + code - first) as usize]);
            }
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        Err(ZipError::Damaged)
    }
}

const LEN_BASE: [u16; 29] =
    [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258];
const LEN_EXTRA: [u8; 29] = [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0];
const DIST_BASE: [u16; 30] = [
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577,
];
const CODE_ORDER: [usize; 19] = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15];

/// Inflates raw deflate data that must unpack to exactly `size` bytes.
pub fn inflate(data: &[u8], size: usize) -> Result<Vec<u8>, ZipError> {
    let mut b = Bits { data, at: 0, buf: 0, have: 0 };
    // Grows with the real data, so a false size can't reserve memory. Deflate packs at most about 1032 to 1.
    let mut out = Vec::with_capacity(size.min(data.len().saturating_mul(1032)));
    loop {
        let last = b.take(1)? == 1;
        match b.take(2)? {
            0 => {
                b.buf = 0;
                b.have = 0;
                let len = u16_at(data, b.at)?;
                if u16_at(data, b.at + 2)? != !len {
                    return Err(ZipError::Damaged);
                }
                if out.len() + len as usize > size {
                    return Err(ZipError::Damaged);
                }
                out.extend_from_slice(slice(data, b.at + 4, len as usize)?);
                b.at += 4 + len as usize;
            }
            1 => {
                let mut l = [8u8; 288];
                l[144..256].fill(9);
                l[256..280].fill(7);
                // Distance symbols 30 and 31 take part in the code but never appear in good data.
                block(&mut b, &mut out, size, &Huffman::new(&l)?, &Huffman::new(&[5; 32])?)?;
            }
            2 => {
                let (lit, dist) = read_codes(&mut b)?;
                block(&mut b, &mut out, size, &lit, &dist)?;
            }
            _ => return Err(ZipError::Damaged),
        }
        if last {
            return if out.len() == size { Ok(out) } else { Err(ZipError::Damaged) };
        }
    }
}

fn read_codes(b: &mut Bits) -> Result<(Huffman, Huffman), ZipError> {
    let lits = b.take(5)? as usize + 257;
    let dists = b.take(5)? as usize + 1;
    let codes = b.take(4)? as usize + 4;
    if lits > 286 || dists > 30 {
        return Err(ZipError::Damaged);
    }
    let mut l = [0u8; 19];
    for &slot in &CODE_ORDER[..codes] {
        l[slot] = b.take(3)? as u8;
    }
    let lens = Huffman::new(&l)?;
    let mut all = Vec::with_capacity(lits + dists);
    while all.len() < lits + dists {
        let (value, times) = match lens.decode(b)? {
            16 => (*all.last().ok_or(ZipError::Damaged)?, 3 + b.take(2)?),
            17 => (0, 3 + b.take(3)?),
            18 => (0, 11 + b.take(7)?),
            n => (n as u8, 1),
        };
        all.extend(std::iter::repeat_n(value, times as usize));
    }
    if all.len() != lits + dists || all[256] == 0 {
        return Err(ZipError::Damaged);
    }
    Ok((Huffman::new(&all[..lits])?, Huffman::new(&all[lits..])?))
}

fn block(b: &mut Bits, out: &mut Vec<u8>, size: usize, lit: &Huffman, dist: &Huffman) -> Result<(), ZipError> {
    loop {
        let s = lit.decode(b)? as usize;
        match s {
            0..=255 if out.len() < size => out.push(s as u8),
            0..=255 => return Err(ZipError::Damaged),
            256 => return Ok(()),
            _ => {
                let i = s - 257;
                let len = *LEN_BASE.get(i).ok_or(ZipError::Damaged)? as usize + b.take(LEN_EXTRA[i] as u32)? as usize;
                let d = dist.decode(b)? as usize;
                let extra = (d as u32 / 2).saturating_sub(1);
                let back = *DIST_BASE.get(d).ok_or(ZipError::Damaged)? as usize + b.take(extra)? as usize;
                if back > out.len() || out.len() + len > size {
                    return Err(ZipError::Damaged);
                }
                for _ in 0..len {
                    out.push(out[out.len() - back]);
                }
            }
        }
    }
}

/// Builds small stored zips for tests of the update code.
#[doc(hidden)]
pub fn build_stored(files: &[(&str, &[u8])]) -> Vec<u8> {
    let (mut z, mut dir) = (Vec::new(), Vec::new());
    for (name, data) in files {
        let at = z.len() as u32;
        let mut head = Vec::new();
        head.extend_from_slice(&[20, 0, 0, 0, 0, 0, 0, 0, 0x21, 0x5c]);
        head.extend_from_slice(&crc32(data).to_le_bytes());
        head.extend_from_slice(&(data.len() as u32).to_le_bytes());
        head.extend_from_slice(&(data.len() as u32).to_le_bytes());
        head.extend_from_slice(&(name.len() as u16).to_le_bytes());
        head.extend_from_slice(&[0, 0]);
        z.extend_from_slice(b"PK\x03\x04");
        z.extend_from_slice(&head);
        z.extend_from_slice(name.as_bytes());
        z.extend_from_slice(data);
        dir.extend_from_slice(b"PK\x01\x02\x14\x00");
        dir.extend_from_slice(&head);
        dir.extend_from_slice(&[0; 10]);
        dir.extend_from_slice(&at.to_le_bytes());
        dir.extend_from_slice(name.as_bytes());
    }
    let (at, len, n) = (z.len() as u32, dir.len() as u32, files.len() as u16);
    z.extend_from_slice(&dir);
    z.extend_from_slice(b"PK\x05\x06\0\0\0\0");
    z.extend_from_slice(&n.to_le_bytes());
    z.extend_from_slice(&n.to_le_bytes());
    z.extend_from_slice(&len.to_le_bytes());
    z.extend_from_slice(&at.to_le_bytes());
    z.extend_from_slice(&[0, 0]);
    z
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::fsx::test_rng;

    /// Deflated and stored files in a folder, made with another program.
    const REAL: &[u8] = include_bytes!("../testdata/real.zip");

    #[test]
    fn reads_a_real_zip() {
        let e = read(REAL, Limits::default()).unwrap();
        let names: Vec<_> = e.iter().map(|e| e.name.as_str()).collect();
        assert_eq!(names, ["App/README.txt", "App/a.bin", "App/big.txt"]);
        assert_eq!(e[0].data, b"hello hello hello hello hello hello\n");
        assert_eq!(e[1].data, [1, 2, 3]);
        let big: String = (0..5000).map(|i| format!("line {i} {}\n", i * i % 977)).collect();
        assert!(e[2].data == big.as_bytes());
    }

    #[test]
    fn refuses_names_that_leave_the_folder() {
        for bad in [
            "../x",
            "a/../../x",
            "/x",
            "C:/x",
            "a//b",
            "",
            "nul",
            "a/COM1.txt",
            "x.",
            "x /y",
            "a:b",
            "..\\x",
            "\\\\s\\x",
            "a\nb",
        ] {
            let z = build_stored(&[("ok.txt", b"1"), (bad, b"2")]);
            assert_eq!(read(&z, Limits::default()).err(), Some(ZipError::BadName), "{bad}");
        }
        assert!(safe_name("App/My File-1.2.dll").is_ok());
    }

    #[test]
    fn refuses_two_files_with_one_name() {
        assert_eq!(read(&build_stored(&[("a", b"1"), ("A", b"2")]), Limits::default()).err(), Some(ZipError::BadName));
    }

    #[test]
    fn refuses_what_is_over_the_limits() {
        let small = Limits { file_bytes: 10, ..Default::default() };
        assert_eq!(read(REAL, small).err(), Some(ZipError::TooLarge));
        let few = Limits { files: 1, ..Default::default() };
        assert_eq!(read(REAL, few).err(), Some(ZipError::TooLarge));
        // A size that lies: 4 GB claimed for 3 bytes.
        let mut z = build_stored(&[("a", b"123")]);
        let dir = z.windows(4).position(|w| w == b"PK\x01\x02").unwrap();
        z[dir + 24..dir + 28].copy_from_slice(&u32::MAX.to_le_bytes());
        assert_eq!(read(&z, Limits::default()).err(), Some(ZipError::TooLarge));
    }

    #[test]
    fn damaged_and_cut_input_never_panics_or_passes() {
        for i in 0..REAL.len() {
            assert!(read(&REAL[..i], Limits::default()).is_err());
        }
        let good = read(REAL, Limits::default()).unwrap();
        let mut rng = test_rng(3);
        for _ in 0..3000 {
            let mut z = REAL.to_vec();
            for _ in 0..1 + rng() % 6 {
                let at = rng() as usize % z.len();
                z[at] = rng() as u8;
            }
            if let Ok(e) = read(&z, Limits::default()) {
                for f in e {
                    assert!(good.iter().any(|g| g.data == f.data), "wrong data was accepted");
                }
            }
        }
    }
}
