#include "pinpass.h"
#include "../build/version.h"

#include <ctype.h>
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <unistd.h>

/* libgpg-error's wire values with GPG_ERR_SOURCE_PINENTRY (5). */
enum {
    GENERAL = 1, TIMEOUT_ERROR = 62, TOO_LARGE = 67, NO_PIN_ENTRY = 85,
    CANCELED = 99, NOT_CONFIRMED = 114, UNKNOWN_OPTION = 174,
    UNKNOWN_COMMAND = 275, PARAMETER = 280
};

typedef struct {
    Prompt initial, next;
    char default_prompt[TEXT_CAP], default_ok[TEXT_CAP], default_cancel[TEXT_CAP];
    char tty[256], term[128];
} Session;

typedef struct {
    const char *command;
    size_t offset;
    bool mnemonic;
} TextCommand;

#define FIELD(command, field, mnemonic) {command, offsetof(Prompt, field), mnemonic}

static const TextCommand text_commands[] = {
    FIELD("SETTITLE", title, false), FIELD("SETDESC", description, false),
    FIELD("SETERROR", error, false), FIELD("SETPROMPT", prompt, true),
    FIELD("SETOK", ok, true), FIELD("SETCANCEL", cancel, true),
    FIELD("SETNOTOK", no, true), FIELD("SETREPEAT", repeat, true),
    FIELD("SETREPEATERROR", repeat_error, false),
};

Secret *secret_open(void)
{
    Secret *secret = mmap(NULL, sizeof(*secret), PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (secret == MAP_FAILED)
        return NULL;
    if (mlock(secret, sizeof(*secret)) || madvise(secret, sizeof(*secret), MADV_DONTDUMP)) {
        munmap(secret, sizeof(*secret));
        return NULL;
    }
    return secret;
}

void secret_close(Secret *secret)
{
    if (secret) {
        explicit_bzero(secret, sizeof(*secret));
        munmap(secret, sizeof(*secret));
    }
}

static int nibble(unsigned char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    return -1;
}

/* Decode into a staging buffer so malformed input cannot partially set a field. */
static bool decode(char *dest, size_t size, const char *src, bool mnemonic)
{
    char buffer[TEXT_CAP];
    size_t length = 0;
    while (*src) {
        unsigned char ch = (unsigned char)*src++;
        if (ch == '%') {
            if (!src[0] || !src[1])
                return false;
            int high = nibble((unsigned char)src[0]), low = nibble((unsigned char)src[1]);
            if (high < 0 || low < 0)
                return false;
            ch = (unsigned char)(high * 16 + low);
            src += 2;
        }
        if (!ch || length + 1 >= size || length + 1 >= sizeof(buffer))
            return false;
        buffer[length++] = (char)ch;
    }
    buffer[length] = 0;
    char *out = dest;
    for (size_t i = 0; i < length; ++i) {
        unsigned char ch = (unsigned char)buffer[i];
        if (ch == '_' && mnemonic) {
            if (buffer[i + 1] != '_')
                continue;
            ++i;
        }
        if (ch < 32 || ch == 127)
            ch = ch == '\n' ? '\n' : ' ';
        *out++ = (char)ch;
    }
    *out = 0;
    return true;
}

static bool write_all(const unsigned char *data, size_t length)
{
    while (length) {
        ssize_t count = write(STDOUT_FILENO, data, length);
        if (count == -1 && errno == EINTR)
            continue;
        if (count <= 0)
            return false;
        data += count;
        length -= (size_t)count;
    }
    return true;
}

/* Encode data directly in its locked region and keep lines within Assuan's
 * wire limit. The agent concatenates the decoded payloads of successive lines. */
static bool output_data(const unsigned char *text, size_t size, unsigned char wire[WIRE_CAP])
{
    const char hex[] = "0123456789ABCDEF";
    size_t i = 0;
    if (!size)
        return true;
    while (i < size) {
        size_t length = 2;
        wire[0] = 'D';
        wire[1] = ' ';
        while (i < size && length + 4 <= 1000) {
            unsigned char ch = text[i++];
            if (ch < 32 || ch == '%' || ch == 127) {
                wire[length++] = '%';
                wire[length++] = (unsigned char)hex[ch >> 4];
                wire[length++] = (unsigned char)hex[ch & 15];
            } else {
                wire[length++] = ch;
            }
        }
        wire[length++] = '\n';
        bool ok = write_all(wire, length);
        explicit_bzero(wire, length);
        if (!ok)
            return false;
    }
    return true;
}

static int getinfo(const Session *s, const char *key)
{
    char buffer[TEXT_CAP];
    const char *text = buffer;
    if (!strcmp(key, "version"))
        text = PINPASS_VERSION;
    else if (!strcmp(key, "flavor"))
        text = "pinpass:x11";
    else if (!strcmp(key, "pid"))
        snprintf(buffer, sizeof(buffer), "%ld", (long)getpid());
    else if (!strcmp(key, "ttyinfo")) {
        const char *display = *s->next.display ? s->next.display : getenv("DISPLAY");
        snprintf(buffer, sizeof(buffer), "%s %s %.255s - %lu/%lu -",
                 *s->tty ? s->tty : "-", *s->term ? s->term : "-",
                 display && *display ? display : "-",
                 (unsigned long)geteuid(), (unsigned long)getegid());
    } else
        return PARAMETER;
    unsigned char wire[WIRE_CAP];
    return output_data((const unsigned char *)text, strlen(text), wire) ? 0 : GENERAL;
}

static int option(Session *s, char *key)
{
    if (!strncmp(key, "--", 2))
        key += 2;
    char *value = strchr(key, '=');
    if (value)
        *value++ = 0;
    else
        value = key + strlen(key);
    if (!strcmp(key, "grab") || !strcmp(key, "no-grab")) {
        if (*value)
            return PARAMETER;
        s->initial.force_grab = s->next.force_grab = !strcmp(key, "grab");
        return 0;
    }
    if (!strcmp(key, "parent-wid")) {
        char *end;
        errno = 0;
        unsigned long parent = strtoul(value, &end, 0);
        if (end == value || *end || errno || *value == '-')
            return PARAMETER;
        s->initial.parent = s->next.parent = parent;
        return 0;
    }
    if (!strcmp(key, "display")) {
        if (!decode(s->initial.display, sizeof(s->initial.display), value, false))
            return PARAMETER;
        strcpy(s->next.display, s->initial.display);
        return 0;
    }
    if (!strcmp(key, "ttyname"))
        return decode(s->tty, sizeof(s->tty), value, false) ? 0 : PARAMETER;
    if (!strcmp(key, "ttytype"))
        return decode(s->term, sizeof(s->term), value, false) ? 0 : PARAMETER;
    if (!strcmp(key, "default-prompt"))
        return decode(s->default_prompt, sizeof(s->default_prompt), value, true) ? 0 : PARAMETER;
    if (!strcmp(key, "default-ok"))
        return decode(s->default_ok, sizeof(s->default_ok), value, true) ? 0 : PARAMETER;
    if (!strcmp(key, "default-cancel"))
        return decode(s->default_cancel, sizeof(s->default_cancel), value, true) ? 0 : PARAMETER;

    static const char *ignored[] = {
        "lc-ctype", "lc-messages", "owner", "ttyalert", "touch-file",
        "allow-external-password-cache", "invisible-char",
        "default-pwmngr", "default-cf-visi", "default-tt-visi", "default-tt-hide",
        "default-capshint", "formatted-passphrase", "formatted-passphrase-hint",
        "constraints-enforce", "constraints-hint-short", "constraints-hint-long",
        "constraints-error-title",
    };
    for (size_t i = 0; i < sizeof(ignored) / sizeof(*ignored); ++i)
        if (!strcmp(key, ignored[i]))
            return 0;
    return UNKNOWN_OPTION;
}

static int run_prompt(Session *s, Mode mode, char *args, const char *path)
{
    Prompt p = s->next;
    p.mode = mode;
    if (mode == CONFIRM) {
        for (char *word = strtok(args, " \t"); word; word = strtok(NULL, " \t")) {
            if (!strcmp(word, "--one-button"))
                p.mode = MESSAGE;
            else if (!strcmp(word, "--focus=ok"))
                p.focus = 1;
            else if (!strcmp(word, "--focus=cancel"))
                p.focus = -1;
            else
                return PARAMETER;
        }
    }
    if (!*p.ok)
        strcpy(p.ok, s->default_ok);
    if (!*p.cancel)
        strcpy(p.cancel, s->default_cancel);
    if (!*p.prompt)
        strcpy(p.prompt, s->default_prompt);
    Secret *secret = p.mode == UNLOCK ? secret_open() : NULL;
    if (p.mode == UNLOCK && !secret)
        return GENERAL;
    Result result = prompt_show(&p, secret, path, STDIN_FILENO);
    s->next.error[0] = 0;
    if (p.mode == UNLOCK)
        s->next.repeat[0] = 0;
    int code = 0;
    switch (result) {
    case ACCEPT:
        if (secret && *p.repeat)
            puts("S PIN_REPEATED");
        if (secret && !output_data(secret->value[0], secret->length[0], secret->wire))
            code = GENERAL;
        break;
    case CANCEL: code = CANCELED; break;
    case REJECT: code = NOT_CONFIRMED; break;
    case TIMEOUT: code = TIMEOUT_ERROR; break;
    case UNAVAILABLE: code = NO_PIN_ENTRY; break;
    case DISCONNECTED: code = -1; break;
    }
    secret_close(secret);
    return code;
}

static int command(Session *s, const char *name, char *text, const char *path)
{
    for (size_t i = 0; i < sizeof(text_commands) / sizeof(*text_commands); ++i) {
        const TextCommand *spec = &text_commands[i];
        if (!strcasecmp(name, spec->command)) {
            char *target = (char *)&s->next + spec->offset;
            return decode(target, TEXT_CAP, text, spec->mnemonic) ? 0 : PARAMETER;
        }
    }
    if (!strcasecmp(name, "OPTION"))
        return option(s, text);
    if (!strcasecmp(name, "GETINFO"))
        return getinfo(s, text);
    if (!strcasecmp(name, "RESET")) {
        s->next = s->initial;
        return 0;
    }
    if (!strcasecmp(name, "SETTIMEOUT"))
        return pinpass_number(text, 0, 86400, &s->next.timeout) ? 0 : PARAMETER;
    if (!strcasecmp(name, "GETPIN"))
        return run_prompt(s, UNLOCK, text, path);
    if (!strcasecmp(name, "CONFIRM"))
        return run_prompt(s, CONFIRM, text, path);
    if (!strcasecmp(name, "MESSAGE"))
        return run_prompt(s, MESSAGE, text, path);

    static const char *ignored[] = {
        "NOP", "SETKEYINFO", "CLEARPASSPHRASE", "SETREPEATOK", "SETQUALITYBAR",
        "SETQUALITYBAR_TT", "SETGENPIN", "SETGENPIN_TT",
    };
    for (size_t i = 0; i < sizeof(ignored) / sizeof(*ignored); ++i)
        if (!strcasecmp(name, ignored[i]))
            return 0;
    return UNKNOWN_COMMAND;
}

static void response(int code)
{
    const char *message;
    switch (code) {
    case 0: puts("OK"); return;
    case CANCELED: message = "Operation cancelled"; break;
    case NOT_CONFIRMED: message = "Not confirmed"; break;
    case TIMEOUT_ERROR: message = "Timeout"; break;
    case NO_PIN_ENTRY: message = "No pinentry"; break;
    case UNKNOWN_OPTION: message = "Unknown option"; break;
    case UNKNOWN_COMMAND: message = "Unknown IPC command"; break;
    case PARAMETER: message = "IPC parameter error"; break;
    case TOO_LARGE: message = "Line too long"; break;
    default: message = "General error"; break;
    }
    printf("ERR %u %s <Pinentry>\n", (5u << 24) | (unsigned)code, message);
}

int protocol(Prompt initial, const char *path)
{
    Session s = { .initial = initial, .next = initial };
    char line[WIRE_CAP];
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stdin, NULL, _IONBF, 0);
    puts("OK Pinpass ready");
    while (!ferror(stdout)) {
        size_t size = 0;
        bool invalid = false, overflow = false;
        int ch;
        while ((ch = getchar()) != EOF && ch != '\n') {
            if (size + 1 < sizeof(line))
                line[size++] = (char)ch;
            else
                overflow = true;
            invalid |= ch == 0;
        }
        if (ch == EOF)
            break;
        if (overflow || size >= 1000 || invalid) {
            response(invalid ? PARAMETER : TOO_LARGE);
            continue;
        }
        if (size && line[size - 1] == '\r')
            --size;
        line[size] = 0;
        if (!*line || *line == '#')
            continue;
        char *text = line + strcspn(line, " \t");
        if (*text) {
            *text++ = 0;
            text += strspn(text, " \t");
        }
        if (!strcasecmp(line, "BYE")) {
            puts("OK closing connection");
            break;
        }
        int code = command(&s, line, text, path);
        if (code < 0)
            break;
        response(code);
    }
    return ferror(stdout) ? 1 : 0;
}
