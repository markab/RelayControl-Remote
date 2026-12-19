#!/usr/bin/env bash
#
# Makes the key that releases are signed with, once, and writes its public half into
# src/update_key.h (commit that). A remote only installs updates signed with it. Lose it and
# every remote needs flashing over USB with a new key; leak it and someone who can also change
# the published files could install firmware. So keep a copy in your password manager, and
# never commit it (*.pem is gitignored).
#
# Usage: tools/make_signing_key.sh

set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
key="${RCR_SIGNING_KEY_FILE:-${HOME}/.relaycontrol-remote/signing_key.pem}"

if [[ -e "${key}" ]]; then
	echo "${key} already exists; using it, not replacing it"
else
	mkdir -p "$(dirname "${key}")"
	chmod 700 "$(dirname "${key}")"
	(umask 077; openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "${key}")
	echo "Made ${key}"
fi

public="$(openssl pkey -in "${key}" -pubout -outform DER | xxd -p | tr -d '\n')"
python3 - "${root}/src/update_key.h" "${public}" <<'PY'
import re, sys
path, public = sys.argv[1:]
text = open(path).read()
text, n = re.subn(r'(#define UPDATE_KEY_HEX )"[0-9a-f]*"', lambda m: f'{m[1]}"{public}"', text)
assert n == 1, "src/update_key.h has no UPDATE_KEY_HEX line"
open(path, "w").write(text)
PY
echo "Wrote its public half to src/update_key.h"
echo
echo "Next: save a copy in your password manager, then give it to GitHub:"
echo "  gh secret set RCR_SIGNING_KEY --repo markab/RelayControl-Remote < ${key}"
