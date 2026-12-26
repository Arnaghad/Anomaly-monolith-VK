"""Check project binaries and deployment files for build-machine paths."""

import re
import sys
from pathlib import Path


# Catch drive-qualified directory trees, absolute sources and home directories.
# Vulkan URLs, relative __FILE__ values and system library names are valid.
BUILD_PATH = re.compile(
    rb"(?<![a-z0-9_./-])[a-z]:/[a-z0-9_. -]+/|"
    rb"(?<![a-z0-9_./-])(?:[a-z]:/(?!/)|/)(?:"
    rb"(?:home|users)/[^/\x00\r\n]+/|"
    rb"(?:[^/\x00\r\n]{1,128}/){0,24}(?:src/xr|src/layers/|build/xrr-deps/|anomaly-monolith-vk/))",
    re.I,
)


def has_build_path(path: Path) -> bool:
    data = path.read_bytes().replace(b"\\", b"/")
    if path.name.lower() == "fsgame.ltx":
        # Only the root and appended directory fields affect file lookup.
        for line in data.splitlines():
            fields = line.partition(b";")[0].split(b"|")
            for field in fields[2:4]:
                if re.match(rb"^(?:[a-zA-Z]:|/)", field.strip(b" \t\"'")):
                    return True
        return False
    if BUILD_PATH.search(data):
        return True
    if b"/\x00" in data:
        # Wide Windows literals are not necessarily aligned in a PE image.
        for wide in re.finditer(rb"(?:[\x20-\x7e]\x00){6,}", data):
            if BUILD_PATH.search(wide[0][::2]):
                return True
    return False


if __name__ == "__main__":
    failures = [p.name for p in map(Path, sys.argv[1:]) if has_build_path(p)]
    if failures:
        sys.exit("Build-machine path in " + ", ".join(failures)
                 + ". Use relative game directories and rebuild binaries and static dependencies with -ffile-prefix-map.")
