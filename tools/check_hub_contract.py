#!/usr/bin/env python3
"""Validate the repository payload against the CrossPoint Plugin Hub contract.

Mirrors the standalone-repository checks in crosspoint-plugin-hub's
tools/build_catalog.py and plugin.js installer so regressions are caught locally
before tagging a release.
"""

from __future__ import annotations

import html
import json
import re
import sys
from pathlib import Path

PLUGIN_DIR_SUFFIX = ".crosspoint-plugin"
PLUGIN_ID_RE = re.compile(r"^[a-z0-9][a-z0-9-]{0,63}$")
VERSION_RE = re.compile(r"^\d+\.\d+\.\d+$")
SHORT_ALIAS_RE = re.compile(r"^([a-z]{1,6})~([0-9]+)\.jso$")

MAX_FILES = 64
MAX_PATH_LEN = 180
MAX_FILE_BYTES = 8 * 1024 * 1024
MAX_TOTAL_BYTES = 16 * 1024 * 1024
MAX_DETAILS_SOURCE_BYTES = 16 * 1024
MAX_DETAILS_HTML_BYTES = 24 * 1024


def fail(msg: str) -> None:
    print(f"FAIL [Plugin Hub contract]: {msg}", file=sys.stderr)
    sys.exit(1)


def fat_key(rel: str) -> str:
    parts = [p.lstrip(" ").rstrip(". ").lower() for p in rel.split("/")]
    if any(not p or p in (".", "..") for p in parts):
        fail(f"unsafe FAT path component in {rel!r}")
    return "/".join(parts)


def render_details_html(markdown: str) -> str:
    """Exact subset renderer from crosspoint-plugin-hub/tools/build_catalog.py."""
    def inline(text: str) -> str:
        rendered = html.escape(text.strip(), quote=False)
        rendered = re.sub(r"`([^`]+)`", r"\1", rendered)
        rendered = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", rendered)
        rendered = re.sub(r"(?<!\*)\*([^*]+)\*(?!\*)", r"<em>\1</em>", rendered)
        return rendered

    output: list[str] = []
    paragraph: list[str] = []
    in_list = False

    def flush_p() -> None:
        nonlocal paragraph
        if paragraph:
            output.append(f"<p>{inline(' '.join(paragraph))}</p>")
            paragraph = []

    def close_ul() -> None:
        nonlocal in_list
        if in_list:
            output.append("</ul>")
            in_list = False

    for raw in markdown.splitlines():
        line = raw.strip()
        if not line:
            flush_p()
            close_ul()
            continue
        m = re.match(r"^(#{1,3})\s+(.+)$", line)
        if m:
            flush_p()
            close_ul()
            lvl = len(m.group(1))
            output.append(f"<h{lvl}>{inline(m.group(2))}</h{lvl}>")
            continue
        if line.startswith("- "):
            flush_p()
            if not in_list:
                output.append("<ul>")
                in_list = True
            output.append(f"<li>{inline(line[2:])}</li>")
            continue
        close_ul()
        paragraph.append(line)

    flush_p()
    close_ul()
    return "\n".join(output).strip() + "\n"


def main() -> None:
    repo_root = Path(sys.argv[1] if len(sys.argv) > 1 else ".").resolve()

    plugin_dirs = sorted(
        p for p in repo_root.iterdir()
        if p.is_dir() and p.name.endswith(PLUGIN_DIR_SUFFIX)
    )
    if len(plugin_dirs) != 1:
        fail(
            f"expected exactly 1 direct-child *{PLUGIN_DIR_SUFFIX} directory, "
            f"found {[p.name for p in plugin_dirs]}"
        )
    payload_dir = plugin_dirs[0]
    plugin_id = payload_dir.name[: -len(PLUGIN_DIR_SUFFIX)]
    if PLUGIN_ID_RE.fullmatch(plugin_id) is None:
        fail(f"unsafe plugin directory stem {plugin_id!r}")

    manifest_path = payload_dir / "manifest.json"
    if not manifest_path.is_file():
        fail(f"missing {manifest_path.relative_to(repo_root)}")

    raw_manifest = manifest_path.read_text(encoding="utf-8")
    try:
        manifest = json.loads(raw_manifest)
    except ValueError as exc:
        fail(f"invalid JSON in manifest.json: {exc}")
    if not isinstance(manifest, dict):
        fail("manifest.json root must be a JSON object")

    if manifest.get("name") != plugin_id:
        fail(f"manifest.name ({manifest.get('name')!r}) must match directory stem ({plugin_id!r})")

    version = manifest.get("version")
    if not isinstance(version, str) or VERSION_RE.fullmatch(version) is None:
        fail(f"manifest.version ({version!r}) must be MAJOR.MINOR.PATCH")

    for field in ("title", "description", "author"):
        val = manifest.get(field)
        if not isinstance(val, str) or not val.strip():
            fail(f"manifest.{field} must be a non-empty string")

    # Verify compatibility block (Plugin Hub schema) and ensure no nested "requires"
    # shadows top-level "requires" for dessen's literal substring Manifest.h parser.
    compat = manifest.get("compatibility")
    if compat is not None:
        if not isinstance(compat, dict):
            fail("manifest.compatibility must be a JSON object")
        fam = compat.get("firmware_family")
        if fam is not None and not (
            isinstance(fam, list) and all(isinstance(x, str) and x.strip() for x in fam)
        ):
            fail("compatibility.firmware_family must be a list of strings")
        api_min = compat.get("plugin_api_min")
        if api_min is not None and (type(api_min) is not int or api_min < 0):
            fail("compatibility.plugin_api_min must be a non-negative integer")
        rec = compat.get("recommended")
        if rec is not None:
            if not isinstance(rec, dict) or set(rec) - {"min_psram_mb"}:
                fail("compatibility.recommended only allows min_psram_mb")
            mb = rec.get("min_psram_mb")
            if mb is not None and (type(mb) is not int or not 0 <= mb <= 64):
                fail("compatibility.recommended.min_psram_mb must be 0..64")
        if "requires" in compat and raw_manifest.find('"requires"') > raw_manifest.find('"compatibility"'):
            fail('top-level "requires" must appear before "compatibility" for dessen Manifest.h')

    # Validate files allowlist
    files = manifest.get("files")
    if not isinstance(files, list) or not files or not all(isinstance(f, str) for f in files):
        fail("manifest.files must be a non-empty array of relative file paths")
    if len(files) > MAX_FILES:
        fail(f"manifest.files has {len(files)} entries (max {MAX_FILES})")
    if len(set(files)) != len(files):
        fail("manifest.files contains duplicate entries")
    if "manifest.json" not in files:
        fail("manifest.files must include manifest.json")
    if "device.json" not in files and "plugin.js" not in files:
        fail("manifest.files must include at least one of device.json or plugin.js")

    fat_seen: set[str] = set()
    total_bytes = 0
    for rel in files:
        if (
            not rel
            or rel.startswith("/")
            or rel.endswith("/")
            or "\\" in rel
            or ".." in rel.split("/")
            or len(rel) > MAX_PATH_LEN
        ):
            fail(f"unsafe relative file path in manifest.files: {rel!r}")
        fk = fat_key(rel)
        if fk in fat_seen:
            fail(f"FAT case/space collision for {rel!r}")
        fat_seen.add(fk)
        parts = fk.split("/")
        leaf = parts[-1]
        if leaf == "token.json":
            fail("manifest.files must not include token.json")
        m = SHORT_ALIAS_RE.match(leaf)
        if m and len(m.group(1)) + len(m.group(2)) + 1 <= 8:
            if "token".startswith(m.group(1)) or (len(parts) == 1 and "config".startswith(m.group(1))):
                fail(f"protected FAT short alias in manifest.files: {rel!r}")
        fp = payload_dir / rel
        if not fp.is_file():
            fail(f"declared file missing from {payload_dir.name}/: {rel}")
        sz = fp.stat().st_size
        if sz == 0:
            fail(f"declared file is empty: {rel}")
        if sz > MAX_FILE_BYTES:
            fail(f"file {rel!r} exceeds {MAX_FILE_BYTES} bytes ({sz})")
        total_bytes += sz

    if total_bytes > MAX_TOTAL_BYTES:
        fail(f"total payload size {total_bytes} exceeds {MAX_TOTAL_BYTES} bytes")

    # Reject file/directory collisions on FAT
    for fk in fat_seen:
        parts = fk.split("/")
        if any("/".join(parts[:i]) in fat_seen for i in range(1, len(parts))):
            fail(f"FAT file/directory collision involving {fk!r}")

    # Ensure no undeclared development files leaked into payload_dir
    actual_files = sorted(
        p.relative_to(payload_dir).as_posix()
        for p in payload_dir.rglob("*")
        if p.is_file()
    )
    undeclared = sorted(set(actual_files) - set(files))
    if undeclared:
        fail(f"undeclared files present inside {payload_dir.name}/: {undeclared}")

    # Validate DETAILS.md if declared
    if "DETAILS.md" in files:
        details_text = (payload_dir / "DETAILS.md").read_text(encoding="utf-8")
        src_bytes = len(details_text.encode("utf-8"))
        if src_bytes > MAX_DETAILS_SOURCE_BYTES:
            fail(f"DETAILS.md exceeds {MAX_DETAILS_SOURCE_BYTES} bytes ({src_bytes})")
        if re.search(r"\[[^\]]+\]\(https?://", details_text):
            fail("DETAILS.md contains Markdown [text](url) links (use plain URLs for Plugin Hub HTML renderer)")
        rendered = render_details_html(details_text)
        html_bytes = len(rendered.encode("utf-8"))
        if html_bytes > MAX_DETAILS_HTML_BYTES:
            fail(f"rendered DETAILS.md HTML exceeds {MAX_DETAILS_HTML_BYTES} bytes ({html_bytes})")

    print(
        f"OK [Plugin Hub contract]: {payload_dir.name} v{version} "
        f"({len(files)} files, {total_bytes // 1024} KiB)"
    )


if __name__ == "__main__":
    main()
