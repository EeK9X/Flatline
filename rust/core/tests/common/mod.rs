//! For the tests that compare this version with the C++ one: made-up input that is the same on every run, and the
//! questions and answers.
#![allow(dead_code)] // Each test file uses its own part of it.

use std::fmt::Write as _;
use std::io::Write as _;
use std::process::{Command, Stdio};

pub struct Random(u64);

impl Random {
    /// FLATLINE_TEST_SEED tries another seed.
    pub fn new() -> Self {
        let seed = std::env::var("FLATLINE_TEST_SEED").ok().and_then(|text| text.parse().ok());
        Self(seed.unwrap_or(20_261_224) | 1)
    }

    pub fn next(&mut self) -> u64 {
        // xorshift64*
        self.0 ^= self.0 >> 12;
        self.0 ^= self.0 << 25;
        self.0 ^= self.0 >> 27;
        self.0.wrapping_mul(0x2545_F491_4F6C_DD1D) >> 11
    }

    /// From `low` to `high`, both included.
    pub fn int(&mut self, low: i64, high: i64) -> i64 {
        low + (self.next() % (high - low + 1) as u64) as i64
    }

    /// Three decimals.
    pub fn decimal(&mut self, low: i64, high: i64) -> f64 {
        self.int(low * 1000, high * 1000) as f64 / 1000.0
    }

    pub fn chance(&mut self, one_in: i64) -> bool {
        self.int(1, one_in) == 1
    }

    pub fn pick<'a, T>(&mut self, all: &'a [T]) -> &'a T {
        &all[self.next() as usize % all.len()]
    }

    pub fn some<'a>(&mut self, all: &[&'a str], most: i64) -> Vec<&'a str> {
        (0..self.int(0, most)).map(|_| *self.pick(all)).collect()
    }

    pub fn text(&mut self, letters: &str, most: i64) -> String {
        let letters: Vec<char> = letters.chars().collect();
        (0..self.int(0, most)).map(|_| *self.pick(&letters)).collect()
    }

    /// Changes a few letters, swaps the case of some, or cuts the text off.
    pub fn damage(&mut self, text: &str) -> String {
        let mut out: Vec<char> = text.chars().collect();
        for _ in 0..self.int(0, 3) {
            if out.is_empty() {
                break;
            }
            let at = self.next() as usize % out.len();
            match self.int(0, 5) {
                0 => out.truncate(at),
                1 => out[at] = *self.pick(&[' ', '=', '\n', '\r', '-', '0', '9', '|', '\\', '/', '#', 'x']),
                2 => out.insert(at, *self.pick(&[' ', '=', '\n', '-', '1', ',', ';', '\\'])),
                3 => drop(out.remove(at)),
                _ => {
                    out[at] = if out[at].is_ascii_lowercase() {
                        out[at].to_ascii_uppercase()
                    } else {
                        out[at].to_ascii_lowercase()
                    }
                }
            }
        }
        out.into_iter().collect()
    }
}

/// Answers print as the C++ side prints them: fields with a space between, texts in brackets.
pub struct Fields(pub String);

impl Fields {
    pub fn new() -> Self {
        Self(String::new())
    }
    pub fn raw(mut self, value: impl std::fmt::Display) -> Self {
        let gap = if self.0.is_empty() { "" } else { " " };
        let _ = write!(self.0, "{gap}{value}");
        self
    }
    pub fn flag(self, on: bool) -> Self {
        self.raw(u8::from(on))
    }
    pub fn text(self, text: impl std::fmt::Display) -> Self {
        self.raw(format_args!("[{text}]"))
    }
    pub fn number(self, n: f64) -> Self {
        self.raw(format_args!("{n:.6}"))
    }
}

#[derive(Default)]
pub struct Cases {
    questions: Vec<String>,
    answers: Vec<String>,
}

fn escape(text: &str) -> String {
    text.replace('\\', "\\\\").replace('\n', "\\n").replace('\r', "\\r").replace('\t', "\\t")
}

impl Cases {
    pub fn ask(&mut self, op: &str, args: &[&dyn std::fmt::Display], answer: impl std::fmt::Display) {
        let args: String = args.iter().map(|arg| format!("\t{}", escape(&arg.to_string()))).collect();
        self.questions.push(format!("{op}{args}"));
        self.answers.push(escape(&answer.to_string()));
    }

    /// Asks the C++ side everything and fails on the first few differences per operation.
    pub fn compare(&self, old: &str) {
        let mut child = Command::new(old).stdin(Stdio::piped()).stdout(Stdio::piped()).spawn().unwrap();
        let mut stdin = child.stdin.take().unwrap();
        let input = self.questions.join("\n") + "\n";
        let writer = std::thread::spawn(move || stdin.write_all(input.as_bytes()));
        let output = child.wait_with_output().unwrap();
        writer.join().unwrap().unwrap();
        let theirs: Vec<&str> = std::str::from_utf8(&output.stdout).unwrap().lines().collect();
        assert_eq!(theirs.len(), self.questions.len(), "the C++ side stopped early");

        let mut failed: std::collections::BTreeMap<&str, usize> = Default::default();
        for ((question, ours), theirs) in self.questions.iter().zip(&self.answers).zip(theirs) {
            if ours != theirs {
                let count = failed.entry(question.split('\t').next().unwrap()).or_default();
                *count += 1;
                if *count <= 3 {
                    println!("asked  {question}\n   C++ {theirs}\n  Rust {ours}");
                }
            }
        }
        println!("{} questions", self.questions.len());
        assert!(failed.is_empty(), "different answers: {failed:?}");
    }
}

pub fn joined(items: &[&str]) -> String {
    items.join("\u{1f}")
}
