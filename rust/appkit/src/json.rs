//! A small JSON reader and writer. Anything can come in: depth and size are limited, and a bad file is an error,
//! never a crash.

use std::fmt::Write;

#[derive(Clone, Debug, PartialEq)]
pub enum Json {
    Null,
    Bool(bool),
    Num(f64),
    Str(String),
    Arr(Vec<Json>),
    /// Keeps the order of the file, so an app that writes back keys it doesn't know leaves them where they were.
    Obj(Vec<(String, Json)>),
}

pub const MAX_BYTES: usize = 16 << 20;
const MAX_DEPTH: u32 = 64;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Bad {
    pub at: usize,
    pub what: &'static str,
}

impl Json {
    pub fn parse(text: &str) -> Result<Json, Bad> {
        let mut p = Parser { s: text.trim_start_matches('\u{feff}').as_bytes(), at: 0 };
        if p.s.len() > MAX_BYTES {
            return p.bad("too large");
        }
        let v = p.value(0)?;
        p.space();
        if p.at != p.s.len() {
            return p.bad("text after the end");
        }
        Ok(v)
    }

    pub fn obj() -> Json {
        Json::Obj(Vec::new())
    }

    /// The value of a key, or `Null`. Chains safely: `j.get("a").get("b").str()`.
    pub fn get(&self, key: &str) -> &Json {
        match self {
            Json::Obj(o) => o.iter().find(|(k, _)| k == key).map_or(&Json::Null, |(_, v)| v),
            _ => &Json::Null,
        }
    }

    /// Adds or replaces a key of an object. Does nothing on other kinds.
    pub fn set(&mut self, key: &str, value: impl Into<Json>) {
        if let Json::Obj(o) = self {
            let value = value.into();
            match o.iter_mut().find(|(k, _)| k == key) {
                Some((_, v)) => *v = value,
                None => o.push((key.to_string(), value)),
            }
        }
    }

    pub fn remove(&mut self, key: &str) {
        if let Json::Obj(o) = self {
            o.retain(|(k, _)| k != key);
        }
    }

    pub fn str(&self) -> Option<&str> {
        if let Json::Str(s) = self { Some(s) } else { None }
    }
    pub fn num(&self) -> Option<f64> {
        if let Json::Num(n) = self { Some(*n) } else { None }
    }
    /// A whole number that fits, or `None`.
    pub fn int(&self) -> Option<i64> {
        self.num().filter(|n| n.fract() == 0.0 && n.abs() < 9e15).map(|n| n as i64)
    }
    pub fn bool(&self) -> Option<bool> {
        if let Json::Bool(b) = self { Some(*b) } else { None }
    }
    /// The items of an array; empty for anything else.
    pub fn arr(&self) -> &[Json] {
        if let Json::Arr(a) = self { a } else { &[] }
    }
    pub fn entries(&self) -> &[(String, Json)] {
        if let Json::Obj(o) = self { o } else { &[] }
    }
    pub fn is_null(&self) -> bool {
        matches!(self, Json::Null)
    }

    /// Two-space indents and Windows line ends, so the file reads well in Notepad.
    pub fn pretty(&self) -> String {
        let mut out = String::new();
        self.write(&mut out, Some(0));
        out.push_str("\r\n");
        out
    }

    pub fn compact(&self) -> String {
        let mut out = String::new();
        self.write(&mut out, None);
        out
    }

    fn write(&self, out: &mut String, indent: Option<usize>) {
        let line = |out: &mut String, level: usize| {
            if indent.is_some() {
                out.push_str("\r\n");
                out.extend(std::iter::repeat_n("  ", level));
            }
        };
        let level = indent.unwrap_or(0);
        let inner = indent.map(|l| l + 1);
        match self {
            Json::Null => out.push_str("null"),
            Json::Bool(b) => out.push_str(if *b { "true" } else { "false" }),
            Json::Num(n) if n.is_finite() => _ = write!(out, "{n}"),
            Json::Num(_) => out.push_str("null"),
            Json::Str(s) => write_str(out, s),
            Json::Arr(a) if a.is_empty() => out.push_str("[]"),
            Json::Obj(o) if o.is_empty() => out.push_str("{}"),
            Json::Arr(a) => {
                out.push('[');
                for (i, v) in a.iter().enumerate() {
                    if i > 0 {
                        out.push(',');
                    }
                    line(out, level + 1);
                    v.write(out, inner);
                }
                line(out, level);
                out.push(']');
            }
            Json::Obj(o) => {
                out.push('{');
                for (i, (k, v)) in o.iter().enumerate() {
                    if i > 0 {
                        out.push(',');
                    }
                    line(out, level + 1);
                    write_str(out, k);
                    out.push_str(if indent.is_some() { ": " } else { ":" });
                    v.write(out, inner);
                }
                line(out, level);
                out.push('}');
            }
        }
    }
}

fn write_str(out: &mut String, s: &str) {
    out.push('"');
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => _ = write!(out, "\\u{:04x}", c as u32),
            c => out.push(c),
        }
    }
    out.push('"');
}

impl From<&str> for Json {
    fn from(s: &str) -> Json {
        Json::Str(s.to_string())
    }
}
impl From<String> for Json {
    fn from(s: String) -> Json {
        Json::Str(s)
    }
}
impl From<bool> for Json {
    fn from(b: bool) -> Json {
        Json::Bool(b)
    }
}
impl From<i32> for Json {
    fn from(n: i32) -> Json {
        Json::Num(n.into())
    }
}
impl From<u32> for Json {
    fn from(n: u32) -> Json {
        Json::Num(n.into())
    }
}
impl From<f64> for Json {
    fn from(n: f64) -> Json {
        Json::Num(n)
    }
}
impl From<Vec<Json>> for Json {
    fn from(a: Vec<Json>) -> Json {
        Json::Arr(a)
    }
}

struct Parser<'a> {
    s: &'a [u8],
    at: usize,
}

impl Parser<'_> {
    fn bad<T>(&self, what: &'static str) -> Result<T, Bad> {
        Err(Bad { at: self.at, what })
    }
    fn peek(&self) -> u8 {
        self.s.get(self.at).copied().unwrap_or(0)
    }
    fn space(&mut self) {
        while matches!(self.peek(), b' ' | b'\t' | b'\r' | b'\n') {
            self.at += 1;
        }
    }
    fn eat(&mut self, word: &str) -> bool {
        let hit = self.s[self.at..].starts_with(word.as_bytes());
        if hit {
            self.at += word.len();
        }
        hit
    }

    fn value(&mut self, depth: u32) -> Result<Json, Bad> {
        if depth > MAX_DEPTH {
            return self.bad("nested too deep");
        }
        self.space();
        match self.peek() {
            b'{' => self.object(depth),
            b'[' => self.array(depth),
            b'"' => self.string().map(Json::Str),
            b'-' | b'0'..=b'9' => self.number(),
            _ if self.eat("true") => Ok(Json::Bool(true)),
            _ if self.eat("false") => Ok(Json::Bool(false)),
            _ if self.eat("null") => Ok(Json::Null),
            _ => self.bad("not a value"),
        }
    }

    fn object(&mut self, depth: u32) -> Result<Json, Bad> {
        self.at += 1;
        let mut out: Vec<(String, Json)> = Vec::new();
        self.space();
        if self.eat("}") {
            return Ok(Json::Obj(out));
        }
        loop {
            self.space();
            if self.peek() != b'"' {
                return self.bad("expected a name");
            }
            let key = self.string()?;
            self.space();
            if !self.eat(":") {
                return self.bad("expected :");
            }
            let v = self.value(depth + 1)?;
            out.push((key, v));
            self.space();
            if self.eat("}") {
                return Ok(Json::Obj(out));
            }
            if !self.eat(",") {
                return self.bad("expected , or }");
            }
        }
    }

    fn array(&mut self, depth: u32) -> Result<Json, Bad> {
        self.at += 1;
        let mut out = Vec::new();
        self.space();
        if self.eat("]") {
            return Ok(Json::Arr(out));
        }
        loop {
            out.push(self.value(depth + 1)?);
            self.space();
            if self.eat("]") {
                return Ok(Json::Arr(out));
            }
            if !self.eat(",") {
                return self.bad("expected , or ]");
            }
        }
    }

    fn number(&mut self) -> Result<Json, Bad> {
        let start = self.at;
        while matches!(self.peek(), b'0'..=b'9' | b'-' | b'+' | b'.' | b'e' | b'E') {
            self.at += 1;
        }
        let text = std::str::from_utf8(&self.s[start..self.at]).unwrap_or("");
        match text.parse::<f64>() {
            Ok(n) if n.is_finite() => Ok(Json::Num(n)),
            _ => self.bad("not a number"),
        }
    }

    fn hex4(&mut self) -> Option<u32> {
        let h = std::str::from_utf8(self.s.get(self.at..self.at + 4)?).ok()?;
        let v = u32::from_str_radix(h, 16).ok().filter(|_| !h.starts_with('+'))?;
        self.at += 4;
        Some(v)
    }

    fn string(&mut self) -> Result<String, Bad> {
        self.at += 1;
        let mut out = String::new();
        loop {
            let start = self.at;
            while self.at < self.s.len() && !matches!(self.s[self.at], b'"' | b'\\') {
                self.at += 1;
            }
            // The input was a &str and both stop bytes are ASCII, so every piece is whole characters.
            match std::str::from_utf8(&self.s[start..self.at]) {
                Ok(piece) => out.push_str(piece),
                Err(_) => return self.bad("not text"),
            }
            if self.at >= self.s.len() {
                return self.bad("text without an end");
            }
            self.at += 1;
            if self.s[self.at - 1] == b'"' {
                return Ok(out);
            }
            let c = self.peek();
            self.at += 1;
            out.push(match c {
                b'"' | b'\\' | b'/' => c as char,
                b'n' => '\n',
                b'r' => '\r',
                b't' => '\t',
                b'b' => '\u{8}',
                b'f' => '\u{c}',
                b'u' => {
                    let Some(hi) = self.hex4() else {
                        return self.bad("bad \\u");
                    };
                    let pair = (0xD800..0xDC00).contains(&hi) && self.eat("\\u");
                    let code = match (pair, pair.then(|| self.hex4()).flatten()) {
                        (true, Some(lo)) if (0xDC00..0xE000).contains(&lo) => {
                            0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00)
                        }
                        (true, None) => return self.bad("bad \\u"),
                        _ => hi,
                    };
                    char::from_u32(code).unwrap_or('\u{fffd}')
                }
                _ => return self.bad("bad escape"),
            });
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::fsx::test_rng;

    #[test]
    fn reads_and_writes_back() {
        let text = r#"{"a": [1, -2.5, 1e3], "b": {"c": "x\n\"\u00e9\ud83d\ude00"}, "d": null, "e": true}"#;
        let j = Json::parse(text).unwrap();
        assert_eq!(j.get("a").arr()[1].num(), Some(-2.5));
        assert_eq!(j.get("a").arr()[2].int(), Some(1000));
        assert_eq!(j.get("b").get("c").str(), Some("x\n\"é😀"));
        assert_eq!(j.get("nope").get("deeper").str(), None);
        assert_eq!(Json::parse(&j.pretty()).unwrap(), j);
        assert_eq!(Json::parse(&j.compact()).unwrap(), j);
    }

    #[test]
    fn set_keeps_unknown_keys_and_order() {
        let mut j = Json::parse(r#"{"x":1,"mine":2,"y":3}"#).unwrap();
        j.set("mine", 5);
        j.set("new", "n");
        assert_eq!(j.compact(), r#"{"x":1,"mine":5,"y":3,"new":"n"}"#);
    }

    #[test]
    fn refuses_broken_input() {
        for t in [
            "",
            "{",
            "[1,",
            "\"abc",
            "{\"a\"}",
            "tru",
            "1 2",
            "[1,]",
            "{\"a\":1,}",
            "\"\\u12\"",
            "\"\\q\"",
            "nan",
            "--1",
        ] {
            assert!(Json::parse(t).is_err(), "{t}");
        }
        let deep = "[".repeat(100_000);
        assert_eq!(Json::parse(&deep).unwrap_err().what, "nested too deep");
    }

    #[test]
    fn random_and_cut_input_never_panics() {
        let good = r#"{"a":[1,-2.5,1e3,{"q":"\ud83d\ude00é"}],"b":{"c":"x\n"},"d":null,"e":true}"#;
        for (i, _) in good.char_indices() {
            assert!(Json::parse(&good[..i]).is_err());
        }
        let mut rng = test_rng(7);
        for _ in 0..200_000 {
            let mut b = good.as_bytes().to_vec();
            for _ in 0..1 + rng() % 4 {
                let at = rng() as usize % b.len();
                b[at] = rng() as u8;
            }
            if let Ok(v) = Json::parse(&String::from_utf8_lossy(&b)) {
                assert_eq!(Json::parse(&v.compact()).as_ref(), Ok(&v));
            }
        }
    }
}
