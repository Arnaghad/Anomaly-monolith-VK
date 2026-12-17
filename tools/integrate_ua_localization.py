#!/usr/bin/env python3
"""Integrate Ukrainian localization and replace Russian assets in Anomaly 1.5.3.

Combines:
- Engine DXML / Modded Exes overlay (`anomaly-monolith-vk/gamedata/`)
- `Ukrainizator Anomaly v16-02-25` (XML text + world/item textures)
- `UA Localization GAMMA-095_v3.21_(26.10.26)_Trend` (voices, radio music,
  updated cigarette/alcohol textures & XML strings, Modded Exes XMLs)
- `UA-Voices` (63 additional Ukrainian voice lines remapped from `human_ukr/` to `human/`)
- Targeted de-russification fixes for Vanilla Anomaly 1.5.3 assets not covered
  directly by filename (`drink_cigar0.dds`, `drink_cigar2.dds`, `bandit_4`,
  `build_1`/`build_3`, `ambient/special/*radio*`, `radio_music_*`,
  and surgical `ui_icon_equipment.dds` cell patching).
"""

from __future__ import annotations

import argparse
import ctypes
import glob
import io
import os
import re
import shutil
import struct
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path


# ---------------------------------------------------------------------------
# Minimal X-Ray XDB reader (LZHUF FAT + LZO1X file data)
# ---------------------------------------------------------------------------
_N = 4096
_F = 60
_THRESHOLD = 2
_N_CHAR = 256 - _THRESHOLD + _F
_T = _N_CHAR * 2 - 1
_R = _T - 1
_MAX_FREQ = 0x4000
_D_CODE = (
    [0] * 32 + [1] * 16 + [2] * 16 + [3] * 16 + [4] * 8 + [5] * 8 + [6] * 8
    + [7] * 8 + [8] * 8 + [9] * 8 + [10] * 8 + [11] * 8 + [12] * 4 + [13] * 4
    + [14] * 4 + [15] * 4 + [16] * 4 + [17] * 4 + [18] * 4 + [19] * 4
    + [20] * 4 + [21] * 4 + [22] * 4 + [23] * 4 + [24] * 2 + [25] * 2
    + [26] * 2 + [27] * 2 + [28] * 2 + [29] * 2 + [30] * 2 + [31] * 2
    + [32] * 2 + [33] * 2 + [34] * 2 + [35] * 2 + [36] * 2 + [37] * 2
    + [38] * 2 + [39] * 2 + [40] * 2 + [41] * 2 + [42] * 2 + [43] * 2
    + [44] * 2 + [45] * 2 + [46] * 2 + [47] * 2 + list(range(48, 64))
)
_D_LEN = [3] * 32 + [4] * 48 + [5] * 64 + [6] * 48 + [7] * 48 + [8] * 16


def _decode_lzhuf(src: bytes) -> bytes:
    textsize = struct.unpack_from("<I", src, 0)[0]
    pos, n_src, getbuf, getlen = 4, len(src), 0, 0

    def getbit() -> int:
        nonlocal getbuf, getlen, pos
        while getlen <= 8:
            b = src[pos] if pos < n_src else 0
            pos += 1
            getbuf = (getbuf | (b << (8 - getlen))) & 0xFFFF
            getlen += 8
        i = (getbuf >> 15) & 1
        getbuf = (getbuf << 1) & 0xFFFF
        getlen -= 1
        return i

    def getbyte() -> int:
        nonlocal getbuf, getlen, pos
        while getlen <= 8:
            b = src[pos] if pos < n_src else 0
            pos += 1
            getbuf = (getbuf | (b << (8 - getlen))) & 0xFFFF
            getlen += 8
        i = (getbuf >> 8) & 0xFF
        getbuf = (getbuf << 8) & 0xFFFF
        getlen -= 8
        return i

    freq = [0] * (_T + 1)
    prnt = [0] * (_T + _N_CHAR)
    son = [0] * _T
    for i in range(_N_CHAR):
        freq[i] = 1
        son[i] = i + _T
        prnt[i + _T] = i
    i, j = 0, _N_CHAR
    while j <= _R:
        freq[j] = freq[i] + freq[i + 1]
        son[j] = i
        prnt[i] = prnt[i + 1] = j
        i += 2
        j += 1
    freq[_T] = 0xFFFF
    prnt[_R] = 0

    def reconst() -> None:
        j2 = 0
        for ii in range(_T):
            if son[ii] >= _T:
                freq[j2] = (freq[ii] + 1) >> 1
                son[j2] = son[ii]
                j2 += 1
        ii, j2 = 0, _N_CHAR
        while j2 < _T:
            k = ii + 1
            f = freq[j2] = freq[ii] + freq[k]
            k = j2 - 1
            while k >= 0 and f < freq[k]:
                k -= 1
            k += 1
            ln = j2 - k
            if ln > 0:
                freq[k + 1 : k + 1 + ln] = freq[k : k + ln]
                son[k + 1 : k + 1 + ln] = son[k : k + ln]
            freq[k] = f
            son[k] = ii
            ii += 2
            j2 += 1
        for ii in range(_T):
            k = son[ii]
            if k >= _T:
                prnt[k] = ii
            else:
                prnt[k] = prnt[k + 1] = ii

    def update(c: int) -> None:
        if freq[_R] == _MAX_FREQ:
            reconst()
        c = prnt[c + _T]
        while True:
            freq[c] += 1
            k = freq[c]
            ln = c + 1
            if k > freq[ln]:
                while k > freq[ln + 1]:
                    ln += 1
                freq[c] = freq[ln]
                freq[ln] = k
                ii = son[c]
                prnt[ii] = ln
                if ii < _T:
                    prnt[ii + 1] = ln
                jj = son[ln]
                son[ln] = ii
                prnt[jj] = c
                if jj < _T:
                    prnt[jj + 1] = c
                son[c] = jj
                c = ln
            c = prnt[c]
            if c == 0:
                break

    text_buf = bytearray([0x20] * _N)
    out = bytearray()
    r = _N - _F
    count = 0
    while count < textsize:
        c = son[_R]
        while c < _T:
            c = son[c + getbit()]
        c -= _T
        update(c)
        if c < 256:
            out.append(c)
            text_buf[r] = c
            r = (r + 1) & (_N - 1)
            count += 1
        else:
            b = getbyte()
            c2 = _D_CODE[b] << 6
            j2 = _D_LEN[b] - 2
            while j2 > 0:
                b = ((b << 1) | getbit()) & 0xFF
                j2 -= 1
            pos_d = c2 | (b & 0x3F)
            ii = (r - pos_d - 1) & (_N - 1)
            jj = c - 255 + _THRESHOLD
            for kk in range(jj):
                ch = text_buf[(ii + kk) & (_N - 1)]
                out.append(ch)
                text_buf[r] = ch
                r = (r + 1) & (_N - 1)
                count += 1
    return bytes(out)


def parse_xdb(path: Path) -> dict[str, tuple[int, int, int]]:
    entries: dict[str, tuple[int, int, int]] = {}
    with path.open("rb") as f:
        sz = path.stat().st_size
        pos = 0
        while pos + 8 <= sz:
            f.seek(pos)
            cid, csize = struct.unpack("<II", f.read(8))
            if (cid & 0x7FFFFFFF) == 1:
                raw = _decode_lzhuf(f.read(csize)) if (cid & 0x80000000) else f.read(csize)
                p = 0
                while p + 2 <= len(raw):
                    ent_sz = struct.unpack_from("<H", raw, p)[0]
                    p += 2
                    if p + ent_sz > len(raw):
                        break
                    sr, sc, _crc = struct.unpack_from("<III", raw, p)
                    ptr = struct.unpack_from("<I", raw, p + ent_sz - 4)[0]
                    name = (
                        raw[p + 12 : p + ent_sz - 4]
                        .rstrip(b"\x00")
                        .decode("cp1251", errors="replace")
                        .replace("\\", "/")
                        .lower()
                    )
                    if ptr != 0:
                        entries[name] = (sr, sc, ptr)
                    p += ent_sz
                break
            pos += 8 + csize
    return entries


def read_xdb_file(path: Path, entry: tuple[int, int, int], lzo) -> bytes:
    sr, sc, ptr = entry
    with path.open("rb") as f:
        f.seek(ptr)
        data = f.read(sc)
    if sr == sc:
        return data
    dst = ctypes.create_string_buffer(sr)
    out_len = ctypes.c_size_t(sr)
    rc = lzo.lzo1x_decompress_safe(data, sc, dst, ctypes.byref(out_len), None)
    if rc != 0:
        raise RuntimeError(f"LZO decompress failed (rc={rc}) for {path}")
    return dst.raw[: out_len.value]


# ---------------------------------------------------------------------------
# Integration helpers
# ---------------------------------------------------------------------------
class Stats:
    def __init__(self, dry_run: bool) -> None:
        self.dry_run = dry_run
        self.copied: dict[str, int] = {}
        self.generated: list[str] = []

    def copy(self, src: Path, dst: Path, category: str) -> None:
        self.copied[category] = self.copied.get(category, 0) + 1
        if self.dry_run:
            return
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)

    def copy_tree(self, src_dir: Path, dst_dir: Path, category: str, lowercase_files: bool = False) -> None:
        if not src_dir.is_dir():
            return
        for dp, dn, fn in os.walk(src_dir):
            dn[:] = [d for d in dn if d != ".vscode"]
            rel_dir = Path(dp).relative_to(src_dir)
            for name in fn:
                out_name = name.lower() if lowercase_files else name
                self.copy(Path(dp) / name, dst_dir / rel_dir / out_name, category)


def patch_st_items_consumable(ua_xml: Path, gamma_xml: Path, dst_xml: Path, dry_run: bool) -> int:
    """Replace Russian-branded cigarette/alcohol strings in Ukrainizator's XML with GAMMA's."""
    target_ids = {
        "st_vodka2",
        "st_vodka2_descr",
        "st_vodka_quality",
        "st_vodka_quality_descr",
        "st_beer",
        "st_beer_descr",
        "st_cigarettes_russian",
        "st_cigarettes_russian_descr",
        "st_cigar1",
        "st_cigar1_descr",
        "st_cigar2",
        "st_cigar2_descr",
        "st_cigar3",
        "st_cigar3_descr",
        "st_vodka_1_radiated",
        "st_beer_large_1_radiated",
        "st_beer_large_2_radiated",
        "st_beer_1_radiated",
        "st_beer_2_radiated",
        "st_beer_can_1_radiated",
        "st_beer_can_2_radiated",
        "st_cigarettes_1_radiated",
    }
    gamma_txt = gamma_xml.read_bytes().decode("cp1251")
    gamma_map: dict[str, str] = {}
    for m in re.finditer(
        r'<string id="([^"]+)">\s*<text>(.*?)</text>\s*</string>',
        gamma_txt,
        re.S,
    ):
        if m.group(1) in target_ids:
            gamma_map[m.group(1)] = m.group(0)

    ua_txt = ua_xml.read_bytes().decode("cp1251")
    replaced = 0
    for sid, block in gamma_map.items():
        pat = re.compile(
            rf'<string id="{re.escape(sid)}">\s*<text>.*?</text>\s*</string>',
            re.S,
        )
        ua_txt, n = pat.subn(lambda _m, b=block: b, ua_txt, count=1)
        replaced += n
    if not dry_run:
        dst_xml.parent.mkdir(parents=True, exist_ok=True)
        dst_xml.write_bytes(ua_txt.encode("cp1251"))
    return replaced


def patch_ui_options(scripts_db: Path, lzo, dst_script: Path, dry_run: bool) -> None:
    entries = parse_xdb(scripts_db)
    raw = read_xdb_file(scripts_db, entries["scripts/ui_options.script"], lzo)
    txt = raw.decode("cp1251")
    old = '{ id= "localization"  \t\t\t \t\t\t ,type= "list"     ,val= 0  ,def= "eng"  ,curr= {curr_localization}    ,content= {{"eng"} , {"rus"}} \t\t,no_str= true\t\t,functor= {func_localization} \t\t},'
    new = '{ id= "localization"  \t\t\t \t\t\t ,type= "list"     ,val= 0  ,def= "ukr"  ,curr= {curr_localization}    ,content= {{"ukr"} , {"eng"}} \t\t,no_str= true\t\t,functor= {func_localization} \t\t},'
    if old not in txt:
        # Fallback regex match in case tabs/spaces differ slightly
        txt_new, n = re.subn(
            r'\{\s*id\s*=\s*"localization".*?content\s*=\s*\{\{"eng"\}\s*,\s*\{"rus"\}\}.*?\}',
            '{ id= "localization" ,type= "list" ,val= 0 ,def= "ukr" ,curr= {curr_localization} ,content= {{"ukr"} , {"eng"}} ,no_str= true ,functor= {func_localization} }',
            txt,
            count=1,
        )
        if n != 1:
            raise RuntimeError("Could not locate localization option line in Vanilla ui_options.script")
    else:
        txt_new = txt.replace(old, new, 1)

    # Coerce any lingering "rus" selection in user config / localization.ltx to "ukr"
    txt_new = txt_new.replace(
        'if (ini_loc:r_value("string_table","language") ~= val) then',
        'if (val == "rus") then val = "ukr" end\r\n\tif (ini_loc:r_value("string_table","language") ~= val) then',
        1,
    )
    txt_new = txt_new.replace(
        'local val = ini_loc:r_value("string_table","language") or axr_main.config:r_value(opt_section, "other/localization", 0)',
        'local val = ini_loc:r_value("string_table","language") or axr_main.config:r_value(opt_section, "other/localization", 0)\r\n\tif (val == "rus") then val = "ukr" end',
        1,
    )
    if not dry_run:
        dst_script.parent.mkdir(parents=True, exist_ok=True)
        dst_script.write_bytes(txt_new.encode("cp1251"))


def generate_derussified_textures(
    anomaly_db: Path,
    gamma_gd: Path,
    dst_gd: Path,
    lzo,
    stats: Stats,
) -> None:
    """Generate de-russified drink_cigar0.dds, drink_cigar2.dds, and ui_icon_equipment.dds."""
    from PIL import Image, ImageDraw, ImageFont

    # Locate needed Vanilla DDSs from db/textures/*.db*
    want = {
        "textures/drink/drink_cigar0.dds": None,
        "textures/drink/drink_cigar2.dds": None,
        "textures/ui/ui_icon_equipment.dds": None,
    }
    for db_file in sorted((anomaly_db / "textures").glob("*.db*")):
        ents = parse_xdb(db_file)
        for k in list(want):
            if want[k] is None and k in ents:
                want[k] = read_xdb_file(db_file, ents[k], lzo)

    if any(v is None for v in want.values()):
        missing = [k for k, v in want.items() if v is None]
        raise RuntimeError(f"Missing vanilla DDS in db/textures: {missing}")

    if stats.dry_run:
        stats.generated.extend([
            "textures/drink/drink_cigar0.dds",
            "textures/drink/drink_cigar2.dds",
            "textures/ui/ui_icon_equipment.dds",
        ])
        return

    with tempfile.TemporaryDirectory() as tmp:
        tmp_p = Path(tmp)

        # 1. drink_cigar0.dds (Marlboro Ukrainian health warning)
        im0 = Image.open(io.BytesIO(want["textures/drink/drink_cigar0.dds"])).convert("RGBA")
        bg_w = im0.getpixel((100, 458))
        d0 = ImageDraw.Draw(im0)
        font_reg_path = "/usr/share/fonts/google-noto/NotoSans-Regular.ttf"
        font_bold_path = "/usr/share/fonts/google-noto/NotoSans-Bold.ttf"
        font_s = ImageFont.truetype(font_reg_path if os.path.exists(font_reg_path) else font_bold_path, 9)
        font_b = ImageFont.truetype(font_bold_path, 12)
        d0.rectangle((6, 463, 208, 494), fill=bg_w)
        d0.rectangle((304, 463, 506, 494), fill=bg_w)
        for cx in (107, 405):
            d0.text((cx, 470), "МОЗ УКРАЇНИ ПОПЕРЕДЖАЄ:", fill=(35, 35, 35, 255), font=font_s, anchor="mm")
            d0.text((cx, 484), "КУРІННЯ ШКОДИТЬ ЗДОРОВ'Ю", fill=(25, 25, 25, 255), font=font_b, anchor="mm")
        d0.rectangle((216, 330, 244, 494), fill=bg_w)
        txt_side = Image.new("RGBA", (158, 28), bg_w)
        ImageDraw.Draw(txt_side).text((79, 14), "КУРІННЯ ШКОДИТЬ ЗДОРОВ'Ю", fill=(30, 30, 30, 255), font=font_s, anchor="mm")
        im0.paste(txt_side.rotate(90, expand=True), (215, 334))
        c0_png = tmp_p / "drink_cigar0.png"
        c0_dds = dst_gd / "textures/drink/drink_cigar0.dds"
        c0_dds.parent.mkdir(parents=True, exist_ok=True)
        im0.save(c0_png)
        subprocess.run(
            ["magick", str(c0_png), "-define", "dds:compression=dxt1", "-define", "dds:mipmaps=0", str(c0_dds)],
            check=True,
        )
        stats.generated.append("textures/drink/drink_cigar0.dds")

        # 2. drink_cigar2.dds ("Джекпот 777" mapped from GAMMA slava.dds onto vanilla UV boxes)
        im2 = Image.open(io.BytesIO(want["textures/drink/drink_cigar2.dds"])).convert("RGBA")
        slava = Image.open(gamma_gd / "textures/usable_items/injectors/slava.dds").convert("RGBA")
        front_crop = slava.crop((1448, 1360, 1954, 1730)).rotate(90, expand=True).resize((215, 310), Image.Resampling.LANCZOS)
        flap_crop = slava.crop((1445, 1218, 1995, 1344)).resize((215, 85), Image.Resampling.LANCZOS)
        side_crop = slava.crop((1024, 1260, 1185, 1620)).resize((85, 310), Image.Resampling.LANCZOS)
        im2.paste(flap_crop, (297, 85))
        im2.paste(front_crop, (149, 202))
        im2.paste(side_crop, (22, 202))
        im2.paste(side_crop.rotate(180), (406, 202))
        c2_png = tmp_p / "drink_cigar2.png"
        c2_dds = dst_gd / "textures/drink/drink_cigar2.dds"
        im2.save(c2_png)
        subprocess.run(
            ["magick", str(c2_png), "-define", "dds:compression=dxt1", "-define", "dds:mipmaps=0", str(c2_dds)],
            check=True,
        )
        stats.generated.append("textures/drink/drink_cigar2.dds")

        # 3. ui_icon_equipment.dds (surgical 50x50 cell patch onto Vanilla 8192x4096 atlas)
        img_v = Image.open(io.BytesIO(want["textures/ui/ui_icon_equipment.dds"])).convert("RGBA")
        img_g = Image.open(gamma_gd / "textures/ui/ui_icon_equipment.dds").convert("RGBA")
        patch_cells = [
            (4, 60),   # cigarettes_russian -> Kozak
            (6, 60),   # cigar1 -> Chervona Kalyna
            (7, 60),   # cigar2 -> Jackpot 777
            (8, 60),   # cigar3 -> Invictus 13
            (1, 61),   # vodka2 -> Banderivka
            (6, 61),   # mineral_water top
            (6, 62),   # mineral_water bottom
            (13, 63),  # chocolate
            (14, 63),  # chocolate_p
        ]
        for gx, gy in patch_cells:
            box = (gx * 50, gy * 50, (gx + 1) * 50, (gy + 1) * 50)
            img_v.paste(img_g.crop(box), box)
        ui_png = tmp_p / "ui_icon_equipment.png"
        ui_dds = dst_gd / "textures/ui/ui_icon_equipment.dds"
        ui_dds.parent.mkdir(parents=True, exist_ok=True)
        img_v.save(ui_png)
        subprocess.run(
            ["magick", str(ui_png), "-define", "dds:compression=dxt5", "-define", "dds:mipmaps=0", str(ui_dds)],
            check=True,
        )
        stats.generated.append("textures/ui/ui_icon_equipment.dds")


_FROND_PLACEHOLDERS = (
    "textures/lfo/lfo_trees/trees_atp_b01_frond.dds",
    "textures/lfo/lfo_trees/trees_atp_birch_frond.dds",
    "textures/lfo/lfo_trees/trees_atp_frond.dds",
    "textures/lfo/lfo_trees/trees_atp_oak_frond.dds",
    "textures/lfo/lfo_trees/trees_atp_oak_frond2.dds",
    "textures/lfo/lfo_trees/trees_atp_oak_frond3.dds",
    "textures/lfo/lfo_trees/trees_atp_spruce_frond.dds",
)


def generate_proton_dxt1_frond_fixes(dst_gd: Path, stats: Stats) -> None:
    """Replace sub-4x4 DXT1 transparent frond stubs with 64x64 DXT5 (mips >= 4x4).

    Wine/GE-Proton d3dx11_43 loses 1-bit DXT1 punch-through alpha on 2x2/1x1
    textures, causing black intersecting planes on trees.
    """
    from PIL import Image

    if stats.dry_run:
        stats.generated.extend(_FROND_PLACEHOLDERS)
        return

    with tempfile.TemporaryDirectory() as tmp:
        tmp_p = Path(tmp)
        png_path = tmp_p / "transparent_64.png"
        dds_path = tmp_p / "transparent_64.dds"
        Image.new("RGBA", (64, 64), (0, 0, 0, 0)).save(png_path)
        subprocess.run(
            ["magick", str(png_path), "-define", "dds:compression=dxt5", "-define", "dds:mipmaps=4", str(dds_path)],
            check=True,
        )
        for rel in _FROND_PLACEHOLDERS:
            out_path = dst_gd / rel
            out_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(dds_path, out_path)
            stats.generated.append(rel)


# The loose localization files mask Anomaly's original posters and Bar sign in db/textures.
# Keep localized road signs, faction emblems and other unrelated textures.
_ORIGINAL_TEXTURES = (
    "prop/prop_bar_logo.dds",
    "prop/prop_poster_01.dds", "prop/prop_poster_02.dds", "prop/prop_poster_03.dds",
    "prop/prop_agit.dds", "prop/prop_paper.dds", "sign/sign_sportgr.dds",
    "wm/wm_board_a.dds", "wm/wm_pl_1.dds", "wm/wm_pl_3.dds",
)

_MENU = {
    "ukr": {
        "ui_mm_quit2windows": "Вийти з гри",
        "ui_mm_quit_windows_message": "Ви дійсно хочете вийти з гри?",
        "ui_mm_quit_game": "До головного меню",
        "ui_mm_quit_game_message": "Повернутися до головного меню?",
    },
    "eng": {
        "ui_mm_quit2windows": "Exit game",
        "ui_mm_quit_windows_message": "Are you sure you want to exit the game?",
        "ui_mm_quit_game": "Main menu",
        "ui_mm_quit_game_message": "Return to the main menu?",
    },
}


def patch_barman_name(value: str) -> str:
    value = value.replace("Бармен (Корчмар)", "Бармен")
    value = value.replace("Корчмар, в вашому напрямку", "Бармене, у вашому напрямку")
    value = value.replace("Корчмаря на Росток щомісяця відправляю", "Бармену на Росток щомісяця відправляю")
    endings = {"": "", "я": "а", "ю": "у", "ем": "ом", "і": "и", "ів": "ів"}

    def inflect(match: re.Match) -> str:
        noun = "бармен" + endings[match[1] or ""]
        return noun.capitalize() if match[0].istitle() else noun

    # PDA messages can place the speaker directly after a color token ($clr_1Корчмар).
    return re.sub(r"(?<![А-Яа-яІіЇїЄєҐґ])[Кк]орчмар(я|ю|ем|ів|і)?\b", inflect, value)


def patch_bar_name(value: str) -> str:
    value = re.sub(r"Бар \(Корчм[ау]\)", "Бар", value)
    value = value.replace("на вході Корчми", "на вході до Бару").replace("та Корчмі", "та в Барі")
    if "Обставив корчму" in value:
        value = value.replace("яка непомітно стала", "який непомітно став")
    value = value.replace("корчма «100 Рентгенів»", "Бар «100 Рентген»")
    value = re.sub(r"корчм(?=[аи] «100 Рентген»)", "Корчм", value)
    forms = {"а": "бар", "у": "бар", "и": "бару", "і": "барі", "ою": "баром"}

    def inflect(match: re.Match) -> str:
        name = forms[match[1]]
        return name.capitalize() if match[0].istitle() else name

    return re.sub(r"\b[Кк]орчм(а|у|и|і|ою)\b", inflect, value)


def patch_game_text(data: bytes, language: str) -> bytes:
    """Change display text only. Keep string IDs, format tokens and item sections intact."""
    def patch(match: re.Match) -> str:
        if not match["id"]:  # XML comment
            return match[0]
        value = _MENU[language].get(match["id"], match["body"])
        if language == "ukr" and "корчм" in value.lower():
            value = patch_barman_name(patch_bar_name(value))
        # Some Ukrainian translations use гривні instead of RU. Handle the few
        # inflected phrases separately so the remaining prices can use a single K.
        for old, new in (
            ("1 електронна гривня", "1 K"), ("електронних гривень", "K"),
            ("готівковими гривнями", "готівкою"), ("в гривнях", "у K"),
            ("гривнів багацько", "купонів багацько"), ("гриваси при", "купони при"),
            ("за якісь гривні", "за якісь купони"), ("рублевих монет", "звичайних монет"),
            ("%s р.", "%s K"),
        ):
            value = value.replace(old, new)
        value = re.sub(r"(?<=\d)(?=гривень\b)", " ", value)
        value = re.sub(r"\b(?:RU|[Rr]o?ubles?|грн|ГРН|руб|гривень|гривеників|рублів|рубликів|Гривні)\b", "K", value)
        return match["start"] + value + "</text>"

    # Preserve the encoding, whitespace, comments, and original line endings.
    text = data.decode("cp1251", errors="surrogateescape")
    text = re.sub(r'<!--.*?-->|(?P<start><string\s+id="(?P<id>[^"]+)"\s*>\s*<text>)(?P<body>.*?)</text>',
                  patch, text, flags=re.S)
    return text.encode("cp1251", errors="surrogateescape")


def refresh_game_overrides(root: Path, localization_dirs: tuple[Path, ...]) -> None:
    """Apply the same overrides on fresh installs and existing staged game directories."""
    gd = root / "gamedata"
    lzo = ctypes.CDLL("liblzo2.so.2")
    changed = 0

    def write_override(path: Path, old: bytes, new: bytes) -> None:
        nonlocal changed
        if new != old:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(new)
            changed += 1

    # Read packed English strings and Lua scripts when no loose version exists.
    # Patch the loose version in preference to the archive on subsequent runs.
    for archive, prefix, suffix in (("configs", "configs/text/eng/", ".xml"), ("scripts", "scripts/", ".script")):
        db = root / "db/configs" / f"{archive}.db0"
        entries = parse_xdb(db) if db.is_file() else {}
        names = {name for name in entries if name.startswith(prefix) and name.endswith(suffix)
                 and "/" not in name[len(prefix):]}
        names.update(prefix + p.name for p in (gd / prefix).glob("*" + suffix))
        for name in sorted(names):
            path = gd / name
            old = path.read_bytes() if path.exists() else read_xdb_file(db, entries[name], lzo)
            if archive == "scripts":
                # Currency suffixes inside Lua strings, including repair prompts with newlines.
                new = re.sub(rb'(?<=") RU\b|(?<=%s) RU\b', b' K', old)
            else:
                new = patch_game_text(old, "eng")
            write_override(path, old, new)

    for path in (gd / "configs/text/ukr").glob("*.xml"):
        old = path.read_bytes()
        write_override(path, old, patch_game_text(old, "ukr"))

    # Confirm the original is available before removing any loose file.
    packed_textures = set()
    if any((gd / "textures" / name).is_file() for name in _ORIGINAL_TEXTURES):
        for db in (root / "db/textures").glob("textures.db*"):
            packed_textures.update(parse_xdb(db).keys() & {"textures/" + name for name in _ORIGINAL_TEXTURES})
    for name in _ORIGINAL_TEXTURES:
        if "textures/" + name not in packed_textures:
            continue
        path = gd / "textures" / name
        if not path.is_file():
            continue
        # Never remove a custom texture that differs from the localization packs.
        for source in localization_dirs:
            original = source / "textures" / name
            if original.is_file() and original.read_bytes() == path.read_bytes():
                path.unlink()
                changed += 1
                break
    print(f"Updated {changed} game text, script and texture overrides.")


def integrate(args: argparse.Namespace) -> None:
    from PIL import Image

    lzo = ctypes.CDLL("liblzo2.so.2")
    anomaly_dir = Path(args.anomaly_dir)
    anomaly_db = anomaly_dir / "db"
    anomaly_gd = anomaly_dir / "gamedata"
    monolith_gd = Path(args.monolith_dir) / "gamedata"
    ua_gd = Path(args.ukrainizator_dir) / "gamedata"
    gamma_gd = Path(args.gamma_dir) / "gamedata"
    uav_gd = Path(args.uavoices_dir) / "gamedata"

    stats = Stats(dry_run=not args.apply)

    # 1. Stage Monolith engine gamedata overlay first
    stats.copy_tree(monolith_gd, anomaly_gd, "monolith_engine_gamedata")

    # 2. Localization config & Ukrainian XML text
    if not stats.dry_run:
        loc_path = anomaly_gd / "configs/localization.ltx"
        loc_path.parent.mkdir(parents=True, exist_ok=True)
        loc_path.write_bytes(
            b"[string_table]\r\n        font_prefix                      =\r\n        language                         = ukr\r\n        no_native_input                  = true\r\n"
        )
    stats.generated.append("configs/localization.ltx")

    broken_addon_xmls = {"custom_crosshair_st_default.xml", "st_items_devices_exo.xml"}
    for xf in sorted((ua_gd / "configs/text/ukr").glob("*.xml")):
        if xf.name in broken_addon_xmls:
            continue
        stats.copy(xf, anomaly_gd / "configs/text/ukr" / xf.name, "text_ukr_base")
    if not stats.dry_run:
        rus_dir = anomaly_gd / "configs/text/rus"
        if rus_dir.exists():
            shutil.rmtree(rus_dir)
        for bad_name in broken_addon_xmls:
            bad_dst = anomaly_gd / "configs/text/ukr" / bad_name
            if bad_dst.exists():
                bad_dst.unlink()
    # Re-overlay Monolith's Ukrainian Modded Exes XMLs so engine options stay authoritative
    stats.copy_tree(monolith_gd / "configs/text/ukr", anomaly_gd / "configs/text/ukr", "text_ukr_monolith")
    n_rep = patch_st_items_consumable(
        ua_gd / "configs/text/ukr/st_items_consumable.xml",
        gamma_gd / "configs/text/ukr/st_items_consumable.xml",
        anomaly_gd / "configs/text/ukr/st_items_consumable.xml",
        stats.dry_run,
    )
    stats.generated.append(f"configs/text/ukr/st_items_consumable.xml ({n_rep} strings updated)")

    patch_ui_options(anomaly_db / "configs/scripts.db0", lzo, anomaly_gd / "scripts/ui_options.script", stats.dry_run)
    stats.generated.append("scripts/ui_options.script (ukr/eng default ukr)")

    # 3. Ukrainian voices (GAMMA + UA-Voices unique + bandit_4 / build_1 / build_3 coverage)
    for sub in ("characters_voice", "actor", "cutscenes/rus"):
        stats.copy_tree(gamma_gd / "sounds" / sub, anomaly_gd / "sounds" / sub, f"voices_gamma_{sub}")

    uav_voices_root = uav_gd / "sounds/characters_voice"
    for dp, _, fn in os.walk(uav_voices_root):
        for name in fn:
            src_f = Path(dp) / name
            rel = src_f.relative_to(uav_voices_root).as_posix()
            if rel.startswith("human_ukr/"):
                rel = "human/" + rel[len("human_ukr/") :]
            dst_f = anomaly_gd / "sounds/characters_voice" / rel
            gamma_equiv = gamma_gd / "sounds/characters_voice" / rel
            if not gamma_equiv.exists():
                stats.copy(src_f, dst_f, "voices_uavoices_unique")

    # Fill Vanilla bandit_4, build_1, build_3 from Ukrainian bandit_3/bandit_1 and stalker_1/stalker_3
    voices_db = parse_xdb(anomaly_db / "sounds/sounds_voices.db0")
    alias_sources = {
        "human/bandit_4/": ["human/bandit_3/", "human/bandit_2/", "human/bandit_1/"],
        "human/build_1/": ["human/stalker_1/", "human/stalker_3/"],
        "human/build_3/": ["human/stalker_3/", "human/stalker_1/"],
    }
    for k in sorted(voices_db):
        if not k.startswith("sounds/characters_voice/"):
            continue
        rel = k[len("sounds/characters_voice/") :]
        for prefix, donors in alias_sources.items():
            if rel.startswith(prefix):
                suffix = rel[len(prefix) :]
                dst_f = anomaly_gd / "sounds/characters_voice" / rel
                if (gamma_gd / "sounds/characters_voice" / rel).exists():
                    break
                for donor in donors:
                    cand = gamma_gd / "sounds/characters_voice" / (donor + suffix)
                    if cand.exists():
                        stats.copy(cand, dst_f, f"voices_alias_{prefix.strip('/')}")
                        break
                break

    # 4. Radio music, Freedom megaphones, guitar music, and ambient radio overrides
    for sub in (
        "radio/_channel_1",
        "radio/_channel_2",
        "radio/_channel_1_session",
        "radio/_channel_2_session",
        "radio/_playlist_1",
        "mlr/freedom",
        "music",
    ):
        stats.copy_tree(
            gamma_gd / "sounds" / sub,
            anomaly_gd / "sounds" / sub,
            f"audio_{sub.replace('/', '_')}",
            lowercase_files=(sub == "radio/_channel_1"),
        )

    # Override Russian ambient radio / meme playlist tracks in Vanilla DB
    ch1_tracks = sorted((gamma_gd / "sounds/radio/_channel_1").glob("*.ogg"))
    ch2_tracks = sorted((gamma_gd / "sounds/radio/_channel_2").glob("*.ogg"))
    bar_tracks = sorted((gamma_gd / "sounds/anomaly_radio_addon/barman_radio").glob("*.ogg"))
    ban_tracks = sorted((gamma_gd / "sounds/anomaly_radio_addon/bandit_radio").glob("*.ogg"))
    csky_tracks = sorted((gamma_gd / "sounds/anomaly_radio_addon/clear_sky_radio").glob("*.ogg"))
    pl_tracks = sorted((gamma_gd / "sounds/radio/_playlist_1").glob("*.ogg"))
    ambient_overrides = {
        "sounds/radio_music_1.ogg": ch1_tracks[0],
        "sounds/radio_music_2.ogg": ch2_tracks[0],
        "sounds/ambient/special/duty_base_radio_1.ogg": bar_tracks[0],
        "sounds/ambient/special/duty_base_radio_2.ogg": bar_tracks[1],
        "sounds/ambient/special/freedom_base_radio_1.ogg": ch2_tracks[1],
        "sounds/ambient/special/garbage_bandits_radio_1.ogg": ban_tracks[0],
        "sounds/ambient/special/marsh_radio_1.ogg": csky_tracks[0],
        "sounds/ambient/special/marsh_radio_2.ogg": csky_tracks[1],
        "sounds/radio/_playlist_1/cheeki_breeki.ogg": pl_tracks[0],
        "sounds/radio/_playlist_1/cheeki_breeki_but_a_bit_classy.ogg": pl_tracks[1],
    }
    for rel_dst, src_ogg in ambient_overrides.items():
        stats.copy(src_ogg, anomaly_gd / rel_dst, "audio_ambient_radio_override")

    # 5. Textures (world, props, signs, cigarettes, alcohol) + compatible UI + surgical icons
    stats.copy_tree(ua_gd / "textures", anomaly_gd / "textures", "textures_ukrainizator")
    for sub in ("decal", "door", "drink", "food", "item", "prop", "sign", "usable_items", "wm"):
        stats.copy_tree(gamma_gd / "textures" / sub, anomaly_gd / "textures" / sub, f"textures_gamma_{sub}")
    for rel_ui in (
        "textures/ui/ui_mm_faction_patches.dds",
        "textures/ui/guide/encyclopedia_factions.dds",
        "textures/ui/guide/encyclopedia_factions2.dds",
        "textures/ui/new_game/ui_new_game_factions.dds",
    ):
        stats.copy(gamma_gd / rel_ui, anomaly_gd / rel_ui, "textures_gamma_ui_compat")

    generate_derussified_textures(anomaly_db, gamma_gd, anomaly_gd, lzo, stats)
    generate_proton_dxt1_frond_fixes(anomaly_gd, stats)

    # 6. Validation when applied
    if not stats.dry_run:
        refresh_game_overrides(anomaly_dir, (ua_gd, gamma_gd))
        assert (anomaly_gd / "configs/axr_options.ltx").exists(), "axr_options.ltx must remain present!"
        assert not (anomaly_gd / "configs/text/rus").exists(), "configs/text/rus must not exist!"
        for rel in _FROND_PLACEHOLDERS:
            fp = anomaly_gd / rel
            assert fp.exists(), f"Missing frond fix: {fp}"
            raw = fp.read_bytes()
            fh, fw, _p, _d, fmips = struct.unpack_from("<IIIII", raw, 12)
            fourcc = raw[84:88].decode("ascii", errors="replace")
            assert (fw, fh, fourcc) == (64, 64, "DXT5") and fmips >= 5, f"Unexpected frond DDS header {rel}: {fw}x{fh} {fourcc} mips={fmips}"
            alpha_ext = Image.open(fp).convert("RGBA").getextrema()[3]
            assert alpha_ext == (0, 0), f"Non-zero alpha in {rel}: {alpha_ext}"
        loc_txt = (anomaly_gd / "configs/localization.ltx").read_text(encoding="ascii")
        assert "language                         = ukr" in loc_txt
        xml_files = sorted((anomaly_gd / "configs/text/ukr").glob("*.xml"))
        for xf in xml_files:
            txt = xf.read_bytes().decode("cp1251")
            txt = re.sub(r"<\?xml[^>]+\?>", "", txt)
            txt = re.sub(r"<!--.*?-->", "", txt, flags=re.S)
            txt = re.sub(r"&(?!amp;|lt;|gt;|quot;|apos;|#\d+;|#x[0-9a-fA-F]+;)", "&amp;", txt)
            ET.fromstring(f"<root>{txt}</root>")
        bad_case = [p.name for p in (anomaly_gd / "sounds/radio/_channel_1").glob("*.ogg") if p.name != p.name.lower()]
        assert not bad_case, f"Uppercase filenames in _channel_1: {bad_case}"
        print(f"Validation OK: {len(xml_files)} XML files valid CP1251 XML, 0 uppercase radio filenames.")

    print(f"Mode: {'DRY-RUN' if stats.dry_run else 'APPLIED'}")
    total = sum(stats.copied.values())
    print(f"Total copied files: {total}")
    for k, v in sorted(stats.copied.items()):
        print(f"  {k}: {v}")
    print("Generated / patched files:")
    for g in stats.generated:
        print(f"  {g}")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument("--dry-run", action="store_true")
    mode.add_argument("--apply", action="store_true")
    mode.add_argument("--refresh-overrides", action="store_true",
                      help="Update exit labels, currency, posters, the Bar sign and Ukrainian Bar and Barman names")
    p.add_argument("--anomaly-dir", default="/home/hturuta/Stalker/Anomaly")
    p.add_argument("--monolith-dir", default="/home/hturuta/Stalker/anomaly-monolith-vk")
    p.add_argument("--ukrainizator-dir", default="/home/hturuta/Stalker/Ukrainizator Anomaly v16-02-25")
    p.add_argument("--gamma-dir", default="/home/hturuta/Stalker/UA Localization GAMMA-095_v3.21_(26.10.26)_Trend")
    p.add_argument("--uavoices-dir", default="/home/hturuta/Stalker/UA-Voices")
    args = p.parse_args()
    if args.refresh_overrides:
        refresh_game_overrides(Path(args.anomaly_dir),
                               (Path(args.ukrainizator_dir) / "gamedata", Path(args.gamma_dir) / "gamedata"))
    else:
        integrate(args)


if __name__ == "__main__":
    main()
