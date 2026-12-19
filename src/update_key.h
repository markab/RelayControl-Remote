#pragma once
// The public half of the release signing key, written by tools/make_signing_key.sh. The remote
// only installs updates signed with the other half. Empty: no key yet, so no updates.
#ifndef UPDATE_KEY_HEX
#define UPDATE_KEY_HEX "3059301306072a8648ce3d020106082a8648ce3d03010703420004e3ec13f0af79ac9b7333118a834011b3654f9ef66f60fde7b230be4c9924e524a879b8cb37c21ba42d66e459dbf563a30a1e34cee6291383e9914a2d95425629"
#endif
