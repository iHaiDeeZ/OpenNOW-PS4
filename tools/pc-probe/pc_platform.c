// SPDX-License-Identifier: GPL-3.0-or-later
// Host stand-ins for the console pieces the PC probe links against.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <curl/curl.h>

static char storage_root[512];
static char paths[4][600];

static const char *root(void)
{
    if (!storage_root[0]) {
        const char *dir = getenv("OPENNOW_PC_DIR");
        const char *home = getenv("HOME");
        if (dir && *dir) snprintf(storage_root, sizeof(storage_root), "%s", dir);
        else snprintf(storage_root, sizeof(storage_root), "%s/onow-pc", home ? home : ".");
    }
    return storage_root;
}

const char *opennow_app_root(void) { return "."; }
const char *opennow_storage_root(void) { return root(); }
const char *opennow_app_file(const char *name)
{
    if (!strcmp(name, "assets/cacert.pem")) return "/etc/ssl/certs/ca-certificates.crt";
    return "";
}
const char *opennow_storage_file(const char *name)
{
    static unsigned next;
    char *out = paths[next++ % 4];
    snprintf(out, sizeof(paths[0]), "%s/%s", root(), name);
    return out;
}
void console_curl_setup(CURL *easy) { curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L); }
void opennow_network_note(const char *message) { fprintf(stderr, "  [net] %s\n", message); }
