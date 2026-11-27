#include "pinpass.h"
#include "../build/version.h"

#include <getopt.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>

static const char usage[] =
    "Usage: pinpass [--config PATH] [--display DISPLAY]\n"
    "       pinpass --preview[=unlock|repeat|retry|confirm|message]\n"
    "       pinpass --doctor | --diagnostics | --print-config | --version\n"
    "\n"
    "Run with no mode to speak the pinentry Assuan protocol over stdin/stdout.\n";

static int preview(Prompt p, const char *kind, const char *path)
{
    p.preview = true;
    strcpy(p.description, "Enter the passphrase for the OpenPGP signing key.\n"
                          "Ada Example  ·  0xF13C 89B2");
    strcpy(p.prompt, "Passphrase");
    if (!strcmp(kind, "repeat")) {
        strcpy(p.title, "Set passphrase");
        strcpy(p.description, "Choose a passphrase for the OpenPGP signing key.");
        strcpy(p.repeat, "Repeat passphrase");
        strcpy(p.ok, "Save");
    } else if (!strcmp(kind, "retry")) {
        strcpy(p.error, "Incorrect passphrase. Try again.");
    } else if (!strcmp(kind, "confirm")) {
        p.mode = CONFIRM;
        strcpy(p.title, "Confirm signing");
        strcpy(p.description, "Allow GnuPG to use the OpenPGP key for Ada Example?");
        strcpy(p.ok, "Allow");
    } else if (!strcmp(kind, "message")) {
        p.mode = MESSAGE;
        strcpy(p.title, "Signing key");
        strcpy(p.description, "The OpenPGP key for Ada Example is ready to use.");
    } else if (strcmp(kind, "unlock")) {
        fputs(usage, stderr);
        return 2;
    }
    Secret *secret = p.mode == UNLOCK ? secret_open() : NULL;
    if (p.mode == UNLOCK && !secret) {
        fputs("pinpass: could not lock passphrase memory\n", stderr);
        return 1;
    }
    Result result = prompt_show(&p, secret, path, -1);
    secret_close(secret);
    if (result == UNAVAILABLE)
        fputs("pinpass: could not open the X11 prompt\n", stderr);
    return result == ACCEPT ? 0 : result == UNAVAILABLE ? 1 : 2;
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        {"config", required_argument, NULL, 'c'},
        {"display", required_argument, NULL, 'D'},
        {"timeout", required_argument, NULL, 't'},
        {"parent-wid", required_argument, NULL, 'W'},
        {"version", no_argument, NULL, 'V'},
        {"help", no_argument, NULL, 'h'},
        {"preview", optional_argument, NULL, 'p'},
        {"doctor", no_argument, NULL, 'd'},
        {"diagnostics", no_argument, NULL, 'i'},
        {"print-config", no_argument, NULL, 'P'},
        {0},
    };
    Prompt p = {.timeout = -1};
    const char *path = NULL, *kind = "unlock";
    int mode = 0, opt;
    while ((opt = getopt_long(argc, argv, "c:D:t:W:Vh", options, NULL)) != -1) {
        switch (opt) {
        case 'c': path = optarg; break;
        case 'D':
            if (strlen(optarg) >= sizeof(p.display))
                goto invalid;
            strcpy(p.display, optarg);
            break;
        case 't':
            if (!pinpass_number(optarg, 0, 86400, &p.timeout))
                goto invalid;
            break;
        case 'W': {
            char *end;
            p.parent = strtoul(optarg, &end, 0);
            if (end == optarg || *end || *optarg == '-')
                goto invalid;
            break;
        }
        case 'p': if (optarg) kind = optarg; /* fall through */
        case 'd': case 'i': case 'P': case 'V': case 'h':
            if (mode)
                goto invalid;
            mode = opt;
            break;
        default: goto invalid;
        }
    }
    if (optind != argc)
        goto invalid;
    if (mode == 'h') {
        fputs(usage, stdout);
        return 0;
    }
    if (mode == 'V') {
        puts("pinpass " PINPASS_VERSION);
        return 0;
    }
    if (mode == 'P') {
        size_t size = (size_t)(default_config_end - default_config);
        return fwrite(default_config, 1, size, stdout) == size ? 0 : 1;
    }
    setlocale(LC_CTYPE, "");
    signal(SIGPIPE, SIG_IGN);
    struct rlimit core = {0, 0};
    if (setrlimit(RLIMIT_CORE, &core) || prctl(PR_SET_DUMPABLE, 0) == -1) {
        fputs("pinpass: could not disable memory dumps\n", stderr);
        return 1;
    }
    if (mode == 'd' || mode == 'i')
        return prompt_diagnostics(p.display, path, mode == 'i');
    if (mode == 'p')
        return preview(p, kind, path);
    return protocol(p, path);

invalid:
    fputs(usage, stderr);
    return 2;
}
