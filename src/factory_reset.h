#pragma once

// Erases everything saved on the remote: Wi-Fi, doors, access codes, settings and the setup
// hotspot's password. The firmware stays. Restart straight after, whatever it returns: nothing
// can be read or saved until then. False if some of it may still be there.
bool factory_reset_erase();
