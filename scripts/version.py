# PlatformIO pre-build script: sets FW_VERSION from the VERSION file.
# RC_RELEASE=1 builds exactly that version (CI does, on main and tags). Anything else is a
# development build of it, such as 0.1.0-dev.1a2b3c4, which the release then replaces.
# RC_UPDATE_URL and RC_UPDATE_KEY_HEX point a test build at another manifest and key.
import os
import pathlib
import subprocess

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

version = pathlib.Path(env["PROJECT_DIR"], "VERSION").read_text().strip()
if os.environ.get("RC_RELEASE") != "1":
    try:
        commit = subprocess.check_output(
            ["git", "describe", "--always", "--dirty=+", "--exclude=*"],
            cwd=env["PROJECT_DIR"], stderr=subprocess.DEVNULL,
        ).decode().strip()
    except Exception:
        commit = "local"
    version += "-dev." + commit

env.Append(CPPDEFINES=[("FW_VERSION", env.StringifyMacro(version))])
for name in ("UPDATE_URL", "UPDATE_KEY_HEX"):
    value = os.environ.get("RC_" + name)
    if value:
        print(f"TEST BUILD: {name} = {value[:60]}")
        env.Append(CPPDEFINES=[(name, env.StringifyMacro(value))])
print(f"Firmware version: {version}")
