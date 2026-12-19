/* Reads a release manifest on stdin as the remote would. Prints the text its signature must
 * cover, or why the remote would refuse it. With an argument, writes the signature there. */
#include <stdio.h>

#include "rc_update.h"

int main(int argc, char **argv)
{
    static char json[4097];
    json[fread(json, 1, sizeof(json) - 1, stdin)] = '\0';
    rc_update_manifest_t m;
    char err[64], text[256];
    if (!rc_update_parse(json, &m, err, sizeof(err))) {
        fprintf(stderr, "%s\n", err);
        return 1;
    }
    fwrite(text, 1, rc_update_message(&m, text, sizeof(text)), stdout);
    if (argc > 1) {
        FILE *f = fopen(argv[1], "wb");
        if (!f || fwrite(m.sig, 1, m.sig_len, f) != m.sig_len || fclose(f) != 0) {
            return 2;
        }
    }
    return 0;
}
