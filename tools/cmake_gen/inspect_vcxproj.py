#!/usr/bin/env python3
"""Deterministic .vcxproj inspector for xray-monolith CMake generation."""

from __future__ import annotations

import argparse
import os
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

NS = {"msb": "http://schemas.microsoft.com/developer/msbuild/2003"}


def cond_matches(cond: str | None, config: str, platform: str) -> bool:
    if not cond:
        return True
    target = f"{config}|{platform}"
    return target in cond or f"'{config}|" in cond


def pick_config(root: ET.Element, preferred: list[str], platform: str) -> str:
    configs: list[str] = []
    for pc in root.findall(".//msb:ProjectConfiguration", NS):
        cfg = pc.findtext("msb:Configuration", default="", namespaces=NS)
        plat = pc.findtext("msb:Platform", default="", namespaces=NS)
        if plat == platform and cfg:
            configs.append(cfg)
    for pref in preferred:
        if pref in configs:
            return pref
    return configs[0] if configs else preferred[0]


def inspect_vcxproj(path: Path, config_prefs: list[str], platform: str) -> dict:
    tree = ET.parse(path)
    root = tree.getroot()
    cfg = pick_config(root, config_prefs, platform)

    cl_compiles: list[str] = []
    excluded: list[str] = []
    pch_create: list[str] = []

    for item in root.findall(".//msb:ClCompile", NS):
        inc = item.attrib.get("Include")
        if not inc:
            continue
        is_excluded = False
        for ex in item.findall("msb:ExcludedFromBuild", NS):
            if cond_matches(ex.attrib.get("Condition"), cfg, platform) and (ex.text or "").strip().lower() == "true":
                is_excluded = True
                break
        if is_excluded:
            excluded.append(inc.replace("\\", "/"))
            continue
        for pch in item.findall("msb:PrecompiledHeader", NS):
            if cond_matches(pch.attrib.get("Condition"), cfg, platform) and (pch.text or "").strip() == "Create":
                pch_create.append(inc.replace("\\", "/"))
        cl_compiles.append(inc.replace("\\", "/"))

    defs: list[str] = []
    inc_dirs: list[str] = []
    forced_inc: list[str] = []
    deps: list[str] = []
    pch_header = ""
    cfg_type = ""
    lang_std = ""

    for pg in root.findall("msb:PropertyGroup", NS):
        if cond_matches(pg.attrib.get("Condition"), cfg, platform):
            ct = pg.findtext("msb:ConfigurationType", default="", namespaces=NS)
            if ct:
                cfg_type = ct.strip()

    for idg in root.findall("msb:ItemDefinitionGroup", NS):
        if not cond_matches(idg.attrib.get("Condition"), cfg, platform):
            continue
        cc = idg.find("msb:ClCompile", NS)
        if cc is not None:
            p = cc.findtext("msb:PreprocessorDefinitions", default="", namespaces=NS)
            if p:
                defs.extend([x for x in p.split(";") if x and "%(" not in x])
            i = cc.findtext("msb:AdditionalIncludeDirectories", default="", namespaces=NS)
            if i:
                inc_dirs.extend([x.replace("\\", "/") for x in i.split(";") if x and "%(" not in x])
            fi = cc.findtext("msb:ForcedIncludeFiles", default="", namespaces=NS)
            if fi:
                forced_inc.extend([x.replace("\\", "/") for x in fi.split(";") if x and "%(" not in x])
            ph = cc.findtext("msb:PrecompiledHeaderFile", default="", namespaces=NS)
            if ph:
                pch_header = ph.strip()
            ls = cc.findtext("msb:LanguageStandard", default="", namespaces=NS)
            if ls:
                lang_std = ls.strip()
        lk = idg.find("msb:Link", NS)
        if lk is not None:
            ad = lk.findtext("msb:AdditionalDependencies", default="", namespaces=NS)
            if ad:
                deps.extend([x for x in ad.split(";") if x and "%(" not in x])

    return {
        "path": str(path),
        "config": f"{cfg}|{platform}",
        "type": cfg_type,
        "lang": lang_std,
        "pch_header": pch_header,
        "pch_create": pch_create,
        "defs": defs,
        "inc_dirs": inc_dirs,
        "forced_inc": forced_inc,
        "deps": deps,
        "sources": cl_compiles,
        "excluded": excluded,
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("vcxproj", nargs="+", type=Path)
    ap.add_argument("--platform", default="x64")
    ap.add_argument("--configs", default="Release,Master,Mixed,Debug")
    args = ap.parse_args()
    prefs = [c.strip() for c in args.configs.split(",") if c.strip()]

    for p in args.vcxproj:
        info = inspect_vcxproj(p, prefs, args.platform)
        print(f"=== {info['path']} [{info['config']}] ({info['type']}, {info['lang']}) ===")
        print(f"  PCH: header={info['pch_header']!r} create={info['pch_create']}")
        print(f"  Defs: {info['defs']}")
        print(f"  IncDirs: {info['inc_dirs']}")
        if info["forced_inc"]:
            print(f"  ForcedInc: {info['forced_inc']}")
        if info["deps"]:
            print(f"  Deps: {info['deps']}")
        print(f"  Active sources ({len(info['sources'])}):")
        for s in info["sources"]:
            print(f"    {s}")
        if info["excluded"]:
            print(f"  Excluded ({len(info['excluded'])}): {info['excluded']}")
        print()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
