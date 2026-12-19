# Releasing

The pipeline is `.github/workflows/build.yml`, and works the way RelayControl's does.

| Event | What happens |
|---|---|
| Any push or pull request | Tests, a development build, and a trial packaging with a throwaway key |
| A push to `main` | Also builds the release, signs it, and publishes the [installer](https://markab.github.io/RelayControl-Remote/) with the firmware and manifest beside it |
| A `v*` tag | Also cuts a GitHub Release with `firmware-amoled-175c.bin` and `merged-amoled-175c.bin` |

The installer and the remotes read the same file, `https://markab.github.io/RelayControl-Remote/amoled-175c/manifest.json`. What `main` publishes is what new installs get and remotes are offered. A remote never installs anything by itself.

## Setting up (once)

1. **Make the signing key.** It is separate from the controllers' key.

   ```bash
   tools/make_signing_key.sh
   ```

   This writes the private key to `~/.relaycontrol-remote/signing_key.pem`, outside the repository, and its public half to `src/update_key.h`. Save a copy of the private key in your password manager, and commit `src/update_key.h`.

2. **Give the key to GitHub:**

   ```bash
   gh secret set RCR_SIGNING_KEY --repo markab/RelayControl-Remote < ~/.relaycontrol-remote/signing_key.pem
   ```

   Until then, `main` builds but publishes nothing, and a tag fails.

3. **Switch on Pages:** Settings → Pages → Source: **GitHub Actions**, then:

   ```bash
   gh variable set PAGES_ENABLED --body true --repo markab/RelayControl-Remote
   ```

4. **Flash each remote once over USB** with a build that has the public key in it. Firmware without one can't update itself, and says so on its Device page.

## Cutting a release

1. Change `VERSION`. **This is the gate:** without a new version, a push to `main` publishes nothing a remote will install.
2. Check it locally:

   ```bash
   make -C test/host test sim && make -C tools/preview && RC_RELEASE=1 pio run && make -C test/host package
   ```

3. Try it on a remote, over USB.
4. Merge `develop` into `main` and push. The installer and remotes now offer it.
5. Tag it to match, such as `v0.1.0`, and push the tag. A tag that differs from `VERSION` fails.

## How an update is trusted

The manifest carries an ECDSA P‑256 signature over the board, version, size and SHA‑256 of the firmware (`rc_update_message` in `lib/rc_update`). The remote:

1. fetches the manifest over HTTPS, and refuses it unless it is for this board and signed with the key it was built with;
2. offers it only if its version is newer, so a signed older release can't be used to go back;
3. downloads into the firmware slot not in use, and switches to it only if its size and checksum match what was signed;
4. runs it on trial. If it crashes, loses power, or can't join Wi‑Fi within 2 minutes, the remote goes back to the version before.

Only the `sign` job sees the private key, and it runs nothing but `tools/package_release.py`.

This protects updates over Wi‑Fi. Someone holding the remote can still flash anything over USB.

**If the key is lost or leaks,** move the old file away, make a new one the same way, and flash every remote over USB. A leaked key alone isn't enough to install anything: the manifest also has to come from this Pages site.

## Versions

`VERSION` holds the number. Only CI on `main` and tags, or `RC_RELEASE=1`, builds exactly that. Every other build is a development build of it, such as `0.1.0-dev.1a2b3c4`, and is offered 0.1.0 when that is released.

## Trying an update without publishing

Build with another key and manifest address, which must be HTTPS with a publicly trusted certificate:

```bash
RC_UPDATE_KEY_HEX=<public key> RC_UPDATE_URL=https://example.com/amoled-175c/manifest.json pio run
```

`RCR_SIGNING_KEY_FILE=<test key> tools/package_release.py` then makes the files to serve from there.

## The installer page

`installer/` is published as it is, with ESP Web Tools mirrored into `installer/vendor/` by `tools/vendor_installer_deps.sh`, so the page runs no code from another site. It writes the firmware in pieces, around the saved settings. `merged-amoled-175c.bin` is the whole flash from offset 0, for esptool, and erases them.
