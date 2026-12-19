#!/usr/bin/env python3
"""Makes the release files in dist/ from a finished build (docs/RELEASING.md).

    dist/amoled-175c/firmware.bin    the app, for a remote updating itself and for the installer
    dist/amoled-175c/bootloader.bin, partitions.bin, boot_app0.bin
                                     the other pieces the web installer writes
    dist/amoled-175c/manifest.json   what the installer flashes, and what remotes check
    dist/firmware-amoled-175c.bin, merged-amoled-175c.bin
                                     for the GitHub Release; merged is the whole flash in one
                                     file, and erases the settings

Only needs Python and openssl: the job that holds the signing key runs nothing else.

Usage: RC_RELEASE=1 pio run && tools/package_release.py
"""
import argparse
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SLUG = "amoled-175c"
BOARD_NAME = "Waveshare ESP32-S3-Touch-AMOLED-1.75C"
REPO = "https://github.com/markab/RelayControl-Remote"
# As include/ and default_16MB.csv have them. Written as pieces, not as one image, because the
# saved Wi-Fi and doors (nvs, 0x9000) lie between them.
PARTS = [("bootloader.bin", 0x0), ("partitions.bin", 0x8000), ("boot_app0.bin", 0xE000), ("firmware.bin", 0x10000)]


def die(*lines):
    sys.exit("\n".join(lines))


def openssl(*args, **kw):
    return subprocess.run(["openssl", *map(str, args)], check=True, capture_output=True, **kw).stdout


def find(name, build):
    if (build / name).exists():
        return build / name
    if name == "boot_app0.bin":
        core = pathlib.Path(os.environ.get("PLATFORMIO_CORE_DIR", pathlib.Path.home() / ".platformio"))
        path = core / "packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"
        if path.exists():
            return path
    die(f"{name} not found in {build}: run 'RC_RELEASE=1 pio run' first")


def main():
    ap = argparse.ArgumentParser(description="Package a release into dist/")
    ap.add_argument("--build", type=pathlib.Path, default=ROOT / ".pio/build/amoled_175c")
    ap.add_argument("--dist", type=pathlib.Path, default=ROOT / "dist")
    ap.add_argument("--test", action="store_true", help="allow a development build and a key the firmware doesn't have")
    args = ap.parse_args()
    key = pathlib.Path(os.environ.get("RCR_SIGNING_KEY_FILE", pathlib.Path.home() / ".relaycontrol-remote/signing_key.pem"))
    if not key.exists():
        die(f"no signing key at {key}", "make one with tools/make_signing_key.sh, or set RCR_SIGNING_KEY_FILE")

    version = (ROOT / "VERSION").read_text().strip()
    if not re.fullmatch(r"\d{1,5}\.\d{1,5}\.\d{1,5}", version):
        die(f"VERSION is {version!r}, not three numbers")
    ref = os.environ.get("GITHUB_REF_NAME", "")
    if os.environ.get("GITHUB_REF_TYPE") == "tag" and ref != f"v{version}":
        die(f"tag {ref} doesn't match VERSION {version}: change VERSION or retag")

    firmware = find("firmware.bin", args.build).read_bytes()
    public = openssl("pkey", "-in", key, "-pubout", "-outform", "DER")
    # It must be the version it is offered as, or remotes would update in a loop or never again.
    # Looks for the line main.cpp prints at the start.
    reports = b"RelayControl-Remote " + version.encode() + (b"-dev." if args.test else b"\0")
    if reports not in firmware and not (args.test and reports[:-5] + b"\0" in firmware):
        die(f"the firmware doesn't report {version}: build it " + ("again" if args.test else "with RC_RELEASE=1"))
    if not args.test:
        if public.hex().encode() not in firmware:
            die("the firmware doesn't have this signing key's public half: every remote that installed",
                "it would refuse all later updates. Run tools/make_signing_key.sh, commit src/update_key.h, rebuild")

    out = args.dist / SLUG
    shutil.rmtree(args.dist, ignore_errors=True)
    out.mkdir(parents=True)
    merged = bytearray()
    for name, offset in PARTS:
        data = find(name, args.build).read_bytes()
        (out / name).write_bytes(data)
        if len(merged) > offset:
            die(f"{name} at {offset:#x} overlaps the piece before it")
        merged += b"\xff" * (offset - len(merged)) + data

    sha256 = hashlib.sha256(firmware).hexdigest()
    # Must match rc_update_message() in lib/rc_update.
    message = f"relaycontrol-remote update 1\n{SLUG}\n{version}\n{len(firmware)}\n{sha256}\n".encode()
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        (tmp / "message").write_bytes(message)
        (tmp / "public").write_bytes(public)
        signature = openssl("dgst", "-sha256", "-sign", key, tmp / "message")
        (tmp / "signature").write_bytes(signature)
        openssl("dgst", "-sha256", "-verify", tmp / "public", "-keyform", "DER", "-signature", tmp / "signature", tmp / "message")

    manifest = {
        "name": f"RelayControl-Remote for {BOARD_NAME}",
        "version": version,
        "board": SLUG,
        "new_install_prompt_erase": True,
        "builds": [{"chipFamily": "ESP32-S3", "parts": [{"path": n, "offset": o} for n, o in PARTS]}],
        "ota": {"path": "firmware.bin", "size": len(firmware), "sha256": sha256, "signature": signature.hex()},
        "notes_url": f"{REPO}/releases/tag/v{version}",
    }
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    shutil.copy(out / "firmware.bin", args.dist / f"firmware-{SLUG}.bin")
    (args.dist / f"merged-{SLUG}.bin").write_bytes(merged)
    print(f"packaged {SLUG} {version} ({len(firmware)} bytes, sha256 {sha256[:12]}...)")


if __name__ == "__main__":
    main()
