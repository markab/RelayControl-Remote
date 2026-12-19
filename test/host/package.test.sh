#!/usr/bin/env bash
# Packages the last build with a throwaway key, then checks the result as a remote would:
# its own manifest reader, the signature, and the firmware's checksum. Needs a finished build.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
tmp="$(mktemp -d)"
trap 'rm -rf "${tmp}"' EXIT
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "${tmp}/key.pem" 2>/dev/null
openssl pkey -in "${tmp}/key.pem" -pubout -out "${tmp}/public.pem"
pack() { RCR_SIGNING_KEY_FILE="${tmp}/key.pem" GITHUB_REF_TYPE=branch ../../tools/package_release.py --dist "${tmp}/dist" "$@"; }
out="${tmp}/dist/amoled-175c"
verify() { openssl dgst -sha256 -verify "${tmp}/public.pem" -signature "${tmp}/sig" "${tmp}/message" >/dev/null 2>&1; }

pack --test
./build/update_message "${tmp}/sig" < "${out}/manifest.json" > "${tmp}/message"
verify || { echo "FAIL: the signature doesn't cover what the remote checks"; exit 1; }
sha="$(python3 -c 'import hashlib,sys;print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "${out}/firmware.bin")"
grep -qx "${sha}" "${tmp}/message" || { echo "FAIL: the checksum isn't the firmware's"; exit 1; }

# Any change to what is offered breaks the signature.
sed -E 's/("version": ")[0-9]+/\199/' "${out}/manifest.json" | ./build/update_message "${tmp}/sig" > "${tmp}/message"
grep -qE '^99\.' "${tmp}/message"
if verify; then echo "FAIL: a changed version still verifies"; exit 1; fi

# Without --test, a key this firmware doesn't have is refused.
if pack > /dev/null 2>&1; then echo "FAIL: packaged with a key the firmware doesn't have"; exit 1; fi
echo "package: ok"
