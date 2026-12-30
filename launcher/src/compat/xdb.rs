//! X-Ray DB/XDB file tables, following CLocatorAPI::LoadArchive and
//! tools/integrate_ua_localization.py. Seek over the (often multi-GB) payload.
use anyhow::{Result, bail, ensure};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::Path;

const MAX_TABLE: usize = 32 * 1024 * 1024;

fn u32le(bytes: &[u8]) -> u32 {
    u32::from_le_bytes(bytes[..4].try_into().unwrap())
}

fn directory(path: &Path) -> Result<Vec<u8>> {
    let mut file = File::open(path)?;
    let len = file.metadata()?.len();
    let mut offset = 0;
    let mut table = None;
    while offset + 8 <= len {
        let mut header = [0; 8];
        file.read_exact(&mut header)?;
        let id = u32le(&header);
        let size = u32le(&header[4..]) as usize;
        offset += 8 + size as u64;
        ensure!(offset <= len, "truncated XDB chunk");
        match id & 0x7fff_ffff {
            kind @ (1 | 666) => {
                ensure!(size <= MAX_TABLE, "oversized XDB index");
                let mut data = vec![0; size];
                file.read_exact(&mut data)?;
                if id >> 31 != 0 {
                    data = decode(&data)?;
                }
                if kind == 1 {
                    table = Some(data);
                    continue;
                }
                for line in String::from_utf8_lossy(&data).lines() {
                    let Some((key, value)) = line.split_once('=') else {
                        continue;
                    };
                    let value = value
                        .split(';')
                        .next()
                        .unwrap()
                        .trim()
                        .trim_matches('"')
                        .replace('\\', "/")
                        .to_ascii_lowercase();
                    match key.trim().to_ascii_lowercase().as_str() {
                        "auto_load" if matches!(value.as_str(), "false" | "0" | "off" | "no") => {
                            return Ok(Vec::new());
                        }
                        "entry_point" => ensure!(
                            matches!(
                                value.trim_end_matches('/'),
                                "gamedata" | "$fs_root$/gamedata" | "$game_data$"
                            ),
                            "unsupported XDB entry_point"
                        ),
                        _ => {}
                    }
                }
            }
            _ => {
                file.seek(SeekFrom::Start(offset))?;
            }
        }
    }
    table.ok_or_else(|| anyhow::anyhow!("missing XDB index"))
}

// Vanilla file tables use Windows-1251. Some newer packs use UTF-8.
fn filename(bytes: &[u8]) -> String {
    if let Ok(name) = std::str::from_utf8(bytes) {
        return name.to_owned();
    }
    const HIGH: &str = "ЂЃ‚ѓ„…†‡€‰Љ‹ЊЌЋЏђ‘’“”•–—�™љ›њќћџ\u{a0}ЎўЈ¤Ґ¦§Ё©Є«¬\u{ad}®Ї°±Ііґµ¶·ё№є»јЅѕї";
    bytes
        .iter()
        .map(|&b| match b {
            0..=127 => b as char,
            128..=191 => HIGH.chars().nth(usize::from(b - 128)).unwrap_or('�'),
            _ => char::from_u32(0x410 + u32::from(b - 192)).unwrap(),
        })
        .collect()
}

pub(super) fn visit(path: &Path, mut on_file: impl FnMut(&str)) -> Result<()> {
    let data = directory(path)?;
    let mut rest = data.as_slice();
    while !rest.is_empty() {
        ensure!(rest.len() >= 2, "truncated XDB entry");
        let length = u16::from_le_bytes([rest[0], rest[1]]) as usize;
        ensure!(
            (17..1024).contains(&length) && length <= rest.len() - 2,
            "invalid XDB entry"
        );
        let record = &rest[2..2 + length];
        rest = &rest[2 + length..];
        if u32le(&record[length - 4..]) == 0 {
            continue; // directories
        }
        let mut name = filename(&record[12..length - 4]).replace('\\', "/");
        name.make_ascii_lowercase();
        on_file(name.trim_end_matches('\0'));
    }
    Ok(())
}

// Adaptive Huffman tree used by X-Ray's LZHUF codec. Each internal node
// stores the index of its left child, with the right child in the next slot.
const SYMBOLS: usize = 314;
const NODES: usize = SYMBOLS * 2 - 1;
const ROOT: usize = NODES - 1;

struct Tree {
    weight: [u16; NODES + 1],
    child: [usize; NODES],
    parent: [usize; NODES + SYMBOLS],
}

impl Tree {
    fn new() -> Self {
        let mut tree = Self {
            weight: [1; NODES + 1],
            child: [0; NODES],
            parent: [0; NODES + SYMBOLS],
        };
        tree.weight[NODES] = u16::MAX;
        for (i, slot) in tree.child[..SYMBOLS].iter_mut().enumerate() {
            *slot = NODES + i;
        }
        tree.build();
        tree
    }

    fn attach(&mut self, node: usize, child: usize) {
        self.child[node] = child;
        self.parent[child] = node;
        if child < NODES {
            self.parent[child + 1] = node;
        }
    }

    fn build(&mut self) {
        for node in SYMBOLS..NODES {
            let left = (node - SYMBOLS) * 2;
            let sum = self.weight[left] + self.weight[left + 1];
            let mut slot = node;
            while slot > 0 && self.weight[slot - 1] > sum {
                slot -= 1;
            }
            self.weight.copy_within(slot..node, slot + 1);
            self.child.copy_within(slot..node, slot + 1);
            self.weight[slot] = sum;
            self.child[slot] = left;
        }
        for i in 0..NODES {
            self.attach(i, self.child[i]);
        }
    }

    fn update(&mut self, symbol: usize) {
        if self.weight[ROOT] == 0x4000 {
            let mut dest = 0;
            for i in 0..NODES {
                if self.child[i] >= NODES {
                    self.child[dest] = self.child[i];
                    self.weight[dest] = self.weight[i].div_ceil(2);
                    dest += 1;
                }
            }
            self.build();
        }
        let mut node = self.parent[symbol];
        loop {
            self.weight[node] += 1;
            let mut dest = node;
            while self.weight[node] > self.weight[dest + 1] {
                dest += 1;
            }
            if dest != node {
                self.weight.swap(node, dest);
                let child = self.child[node];
                self.attach(node, self.child[dest]);
                self.attach(dest, child);
                node = dest;
            }
            if node == ROOT {
                break;
            }
            node = self.parent[node];
        }
    }
}

fn decode(data: &[u8]) -> Result<Vec<u8>> {
    ensure!(data.len() >= 4, "truncated LZHUF header");
    let len = u32le(data) as usize;
    ensure!(len <= MAX_TABLE, "oversized LZHUF index");
    let mut bit = 32;
    let mut read = |count: usize| -> Result<usize> {
        if bit + count > data.len() * 8 {
            bail!("truncated LZHUF stream");
        }
        let mut value = 0;
        for i in bit..bit + count {
            value = (value << 1) | usize::from((data[i / 8] >> (7 - i % 8)) & 1);
        }
        bit += count;
        Ok(value)
    };
    let mut tree = Tree::new();
    let mut out = Vec::with_capacity(len);
    while out.len() < len {
        let mut symbol = tree.child[ROOT];
        while symbol < NODES {
            symbol = tree.child[symbol + read(1)?];
        }
        tree.update(symbol);
        let code = symbol - NODES;
        if code < 256 {
            out.push(code as u8);
            continue;
        }
        // The first eight bits contain a variable-length distance prefix
        // and the start of the six low bits. The initial window is spaces.
        let byte = read(8)?;
        let (high, extra) = match byte {
            0..=31 => (0, 1),
            32..=79 => (1 + (byte - 32) / 16, 2),
            80..=143 => (4 + (byte - 80) / 8, 3),
            144..=191 => (12 + (byte - 144) / 4, 4),
            192..=239 => (24 + (byte - 192) / 2, 5),
            _ => (48 + byte - 240, 6),
        };
        let distance = 1 + (high << 6) + (((byte << extra) | read(extra)?) & 63);
        let count = code - 253;
        ensure!(count <= len - out.len(), "invalid LZHUF match");
        for _ in 0..count {
            let c = if distance > out.len() {
                b' '
            } else {
                out[out.len() - distance]
            };
            out.push(c);
        }
    }
    Ok(out)
}

#[test]
fn decodes_lzhuf_backreferences_and_rejects_bad_tables() {
    // Three literal bytes followed by a six-byte overlapping match.
    let sample = [9, 0, 0, 0, 230, 243, 185, 241, 224, 32];
    assert_eq!(decode(&sample).unwrap(), b"ABCABCABC");
    assert!(decode(&sample[..9]).is_err());
    assert!(decode(&u32::MAX.to_le_bytes()).is_err());
    assert_eq!(filename(&[0xca, 0xe8, 0xbf, 0xe2]), "Київ");
}
