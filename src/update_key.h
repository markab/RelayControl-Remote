#pragma once
// The public half of the release signing key, written by tools/make_signing_key.sh. The remote
// only installs updates signed with the other half. Empty: no key yet, so no updates.
#ifndef UPDATE_KEY_HEX
#define UPDATE_KEY_HEX ""
#endif
