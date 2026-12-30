//! Static checks matching xrRender_VK/dds/dds_loader.cpp. Only the header
//! and file length are needed, even for a texture with hundreds of mip levels.
use super::Issue;
use std::fs::File;
use std::io::Read;
use std::path::Path;

pub(super) fn check(path: &Path) -> Option<Issue> {
    let read = || -> std::io::Result<_> {
        let file = File::open(path)?;
        let len = file.metadata()?.len();
        let mut header = Vec::with_capacity(148);
        file.take(148).read_to_end(&mut header)?;
        Ok((header, len))
    };
    match read() {
        Ok((header, size)) => validate(&header, size).err(),
        Err(_) => Some(Issue::Unreadable),
    }
}

enum Layout {
    Pixels(u64),
    Blocks(u64),
}

use Layout::{Blocks, Pixels};

fn dxgi(code: u32) -> Result<Layout, Issue> {
    Ok(match code {
        2 => Pixels(16),
        10 | 11 => Pixels(8),
        26..=29 | 34 | 35 | 41 | 87 | 88 | 90 | 91 => Pixels(4),
        48 | 49 | 54 => Pixels(2),
        60 | 61 | 65 => Pixels(1),
        70..=72 | 79..=81 => Blocks(8),
        73..=78 | 82..=84 | 94..=99 => Blocks(16),
        _ => return Err(Issue::Format),
    })
}

fn legacy(header: &[u8], field: impl Fn(usize) -> u32) -> Result<Layout, Issue> {
    let flags = field(80);
    if flags & 4 != 0 {
        return Ok(match &header[84..88] {
            b"DXT1" | b"ATI1" | b"BC4U" | b"BC4S" => Blocks(8),
            b"DXT3" | b"DXT5" | b"ATI2" | b"BC5U" | b"BC5S" => Blocks(16),
            _ => match field(84) {
                34 | 112 | 114 => Pixels(4),
                36 | 113 => Pixels(8),
                111 => Pixels(2),
                116 => Pixels(16),
                _ => return Err(Issue::Format),
            },
        });
    }
    let bits = field(88);
    let red = field(92);
    if flags & 0x40 != 0
        && matches!(bits, 24 | 32)
        && field(96) == 0xff00
        && matches!((red, field(100)), (0xff, 0xff0000) | (0xff0000, 0xff))
    {
        return Ok(Pixels(u64::from(bits / 8)));
    }
    if flags & 0x20000 != 0 && red == 0xff {
        if bits == 8 {
            return Ok(Pixels(1));
        }
        if bits == 16 && flags & 1 != 0 && field(104) == 0xff00 {
            return Ok(Pixels(2));
        }
    }
    if flags & 2 != 0 && bits == 8 {
        return Ok(Pixels(1));
    }
    Err(Issue::Format)
}

fn validate(header: &[u8], size: u64) -> Result<(), Issue> {
    if size > 256 * 1024 * 1024 {
        return Err(Issue::TooLarge);
    }
    let field = |at| u32::from_le_bytes(header[at..at + 4].try_into().unwrap());
    if header.len() < 128
        || &header[..4] != b"DDS "
        || field(4) != 124
        || field(76) != 32
        || field(8) & 0x1007 != 0x1007
    {
        return Err(Issue::Header);
    }
    let (w, h) = (field(16), field(12));
    if !(1..=16384).contains(&w) || !(1..=16384).contains(&h) {
        return Err(Issue::Dimensions);
    }
    let (offset, layers, layout) = if field(80) & 4 != 0 && &header[84..88] == b"DX10" {
        if header.len() < 148 {
            return Err(Issue::Header);
        }
        let count = field(140).max(1);
        let cube = field(136) & 4 != 0;
        if field(132) != 3 || count > 256 || (cube && (count != 1 || w != h)) {
            return Err(Issue::Shape);
        }
        (148, if cube { 6 } else { count }, dxgi(field(128))?)
    } else {
        let cube = field(112) & 0x200 != 0;
        if (field(8) & 0x800000 != 0 && field(24) > 1)
            || (cube && (w != h || field(112) & 0xfc00 != 0xfc00 || field(108) & 8 == 0))
        {
            return Err(Issue::Shape);
        }
        (128, if cube { 6 } else { 1 }, legacy(header, field)?)
    };
    let levels = if field(8) & 0x20000 != 0 {
        field(28).clamp(1, w.max(h).ilog2() + 1)
    } else {
        1
    };
    let mut expected = offset;
    for mip in 0..levels {
        let x = u64::from((w >> mip).max(1));
        let y = u64::from((h >> mip).max(1));
        let bytes = match layout {
            Pixels(n) => x * y * n,
            Blocks(n) => x.div_ceil(4) * y.div_ceil(4) * n,
        };
        expected += bytes * u64::from(layers);
    }
    if size < expected {
        return Err(Issue::Truncated);
    }
    Ok(())
}

#[test]
fn checks_mip_sizes_formats_and_dimensions_like_r5() {
    fn set(h: &mut [u8], at: usize, value: u32) {
        h[at..at + 4].copy_from_slice(&value.to_le_bytes());
    }
    let mut header = [0; 148];
    header[..4].copy_from_slice(b"DDS ");
    for (at, v) in [
        (4, 124),
        (8, 0x21007),
        (12, 4),
        (16, 4),
        (28, 3),
        (76, 32),
        (80, 4),
        (132, 3),
        (128, 98),
    ] {
        set(&mut header, at, v);
    }
    header[84..88].copy_from_slice(b"DX10");
    assert_eq!(validate(&header, 148 + 48), Ok(())); // BC7, 3 mips
    assert_eq!(validate(&header, 148 + 47), Err(Issue::Truncated));
    assert_eq!(validate(&header[..128], 128), Err(Issue::Header));
    set(&mut header, 128, 255);
    assert_eq!(validate(&header, 300), Err(Issue::Format));
    set(&mut header, 128, 71);
    set(&mut header, 132, 4);
    assert_eq!(validate(&header, 300), Err(Issue::Shape));
    set(&mut header, 132, 3);
    set(&mut header, 16, 16385);
    assert_eq!(validate(&header, 300), Err(Issue::Dimensions));
    set(&mut header, 16, 4);
    assert_eq!(
        validate(&header, 256 * 1024 * 1024 + 1),
        Err(Issue::TooLarge)
    );
    set(&mut header, 136, 4);
    assert_eq!(validate(&header, 148 + 24 * 6), Ok(()));
    assert_eq!(validate(&header, 148 + 24 * 6 - 1), Err(Issue::Truncated));
    header[84..88].copy_from_slice(b"DXT5");
    assert_eq!(validate(&header, 128 + 48), Ok(()));
    header[84..88].copy_from_slice(b"DXT2");
    assert_eq!(validate(&header, 128 + 48), Err(Issue::Format));
}
