#include "pinpass.h"

#include <X11/Xresource.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { INTEGER, COLOR, STRING, BOOLEAN, MONITOR } Kind;

typedef struct {
    const char *section, *key, *resource, *mwm, *palette;
    Kind kind;
    size_t offset;
    int min, max;
} Setting;

#define NUMBER(section, key, field, name, mwm, min, max) \
    {section, key, name, mwm, NULL, INTEGER, offsetof(Config, field), min, max}
#define TINT(key, field, name, mwm, palette) \
    {"theme", key, name, mwm, palette, COLOR, offsetof(Config, field), 0, 0}
#define OTHER(section, key, field, name, mwm, kind) \
    {section, key, name, mwm, NULL, kind, offsetof(Config, field), 0, 0}

static const Setting settings[] = {
    NUMBER("window", "width", width, "width", NULL, 320, 1200),
    NUMBER("window", "padding", padding, "padding", NULL, 12, 64),
    NUMBER("window", "corner-radius", radius, "cornerRadius", "segradius", 0, 64),
    NUMBER("window", "border-width", border_width, "borderWidth", NULL, 0, 8),
    OTHER("window", "monitor", monitor, "monitor", NULL, MONITOR),
    OTHER("theme", "font", font, "font", "font", STRING),
    OTHER("theme", "mono-font", mono_font, "monoFont", "monofont", STRING),
    NUMBER("theme", "font-size", font_size, "fontSize", NULL, 11, 30),
    NUMBER("theme", "title-size", title_size, "titleSize", NULL, 14, 42),
    TINT("background", background, "background", "normbg", "background"),
    TINT("foreground", foreground, "foreground", "normfg", "foreground"),
    TINT("muted", muted, "muted", NULL, NULL),
    TINT("border", border, "border", "normborder", NULL),
    TINT("accent", accent, "accent", "selbg", "color4"),
    TINT("accent-text", accent_text, "accentText", "selfg", "background"),
    TINT("error", error, "error", "systemdanger", NULL),
    NUMBER("interaction", "timeout", timeout, "timeout", NULL, 0, 86400),
    OTHER("interaction", "grab-keyboard", grab, "grabKeyboard", NULL, BOOLEAN),
    OTHER("interaction", "hide-length", hide_length, "hideLength", NULL, BOOLEAN),
};

bool pinpass_number(const char *text, int min, int max, int *out)
{
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (end == text || *end || errno || value < min || value > max)
        return false;
    *out = (int)value;
    return true;
}

static bool assign(Config *cfg, const Setting *setting, const char *value)
{
    void *dest = (unsigned char *)cfg + setting->offset;
    switch (setting->kind) {
    case INTEGER:
        return pinpass_number(value, setting->min, setting->max, dest);
    case COLOR: {
        if (*value != '#' || strlen(value) != 7 ||
            strspn(value + 1, "0123456789abcdefABCDEF") != 6)
            return false;
        unsigned long rgb = strtoul(value + 1, NULL, 16);
        *(cui_color *)dest = (cui_color){rgb >> 16, (rgb >> 8) & 255, rgb & 255, 255};
        return true;
    }
    case STRING:
        if (!*value || strlen(value) >= sizeof(cfg->font))
            return false;
        strcpy(dest, value);
        return true;
    case BOOLEAN:
        if (strcmp(value, "true") && strcmp(value, "false"))
            return false;
        *(bool *)dest = !strcmp(value, "true");
        return true;
    case MONITOR:
        if (!strcmp(value, "active"))
            *(Monitor *)dest = MONITOR_ACTIVE;
        else if (!strcmp(value, "pointer"))
            *(Monitor *)dest = MONITOR_POINTER;
        else if (!strcmp(value, "primary"))
            *(Monitor *)dest = MONITOR_PRIMARY;
        else
            return false;
        return true;
    }
    return false;
}

static char *trim(char *text)
{
    while (isspace((unsigned char)*text))
        ++text;
    size_t size = strlen(text);
    while (size && isspace((unsigned char)text[size - 1]))
        text[--size] = 0;
    return text;
}

static bool ini(Config *cfg, FILE *file, bool defaults, bool strict)
{
    char section[32] = "", line[2048];
    bool valid = true;
    unsigned number = 0;
    while (fgets(line, sizeof(line), file)) {
        ++number;
        char *text = trim(line);
        if (defaults && !strncmp(text, "# ", 2))
            text += 2;
        if (!*text || *text == '#' || *text == ';')
            continue;
        char *end = strchr(text, ']');
        if (*text == '[' && end && !end[1] && (size_t)(end - text) < sizeof(section)) {
            *end = 0;
            strcpy(section, trim(text + 1));
            continue;
        }
        bool ok = false;
        char *value = strchr(text, '=');
        if (value) {
            *value++ = 0;
            text = trim(text);
            for (size_t i = 0; i < sizeof(settings) / sizeof(*settings); ++i) {
                const Setting *setting = &settings[i];
                if (!strcmp(text, setting->key) && !strcmp(section, setting->section)) {
                    ok = assign(cfg, setting, trim(value));
                    break;
                }
            }
        }
        if (!ok) {
            if (strict)
                fprintf(stderr, "pinpass: invalid config entry on line %u\n", number);
            valid = false;
        }
    }
    return valid && !ferror(file);
}

static void resource(Config *cfg, XrmDatabase db, const Setting *setting,
                     const char *app, const char *key)
{
    char name[128], class[128];
    if (!key)
        return;
    snprintf(name, sizeof(name), "%s.%s", app, key);
    snprintf(class, sizeof(class), "%s", name);
    class[0] = (char)toupper((unsigned char)class[0]);
    size_t index = strlen(app) + 1;
    class[index] = (char)toupper((unsigned char)class[index]);
    XrmValue value;
    char *type;
    if (XrmGetResource(db, name, class, &type, &value) &&
        value.size && value.addr[value.size - 1] == 0)
        assign(cfg, setting, value.addr);
}

static double resource_dpi(XrmDatabase db)
{
    XrmValue value;
    char *type;
    if (!XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &value) ||
        strcmp(type, "String") || !value.size || value.addr[value.size - 1])
        return 0;
    char *end;
    double dpi = strtod(value.addr, &end);
    if (end == value.addr)
        return 0;
    while (isspace((unsigned char)*end))
        ++end;
    return *end ? 0 : dpi;
}

bool config_path(char *path, size_t size)
{
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    int count;
    if (xdg && *xdg == '/')
        count = snprintf(path, size, "%s/pinpass/config.ini", xdg);
    else if (home && *home == '/')
        count = snprintf(path, size, "%s/.config/pinpass/config.ini", home);
    else
        return false;
    return count >= 0 && (size_t)count < size;
}

bool config_load(Config *cfg, const char *resources, const char *path, bool strict)
{
    *cfg = (Config){0};
    FILE *file = fmemopen((void *)default_config, (size_t)(default_config_end - default_config), "r");
    if (!file)
        return false;
    bool valid = ini(cfg, file, true, strict);
    fclose(file);
    if (!valid)
        return false;
    if (resources) {
        XrmInitialize();
        XrmDatabase db = XrmGetStringDatabase(resources);
        if (db) {
            cfg->xft_dpi = resource_dpi(db);
            for (size_t i = 0; i < sizeof(settings) / sizeof(*settings); ++i) {
                const Setting *setting = &settings[i];
                /* A separate instance name lets Xrm resolve global color wildcards. */
                resource(cfg, db, setting, "PinpassPalette", setting->palette);
                resource(cfg, db, setting, "mwm", setting->mwm);
                resource(cfg, db, setting, "pinpass", setting->resource);
            }
            XrmDestroyDatabase(db);
        }
    }
    char normal_path[4096];
    if (!path && config_path(normal_path, sizeof(normal_path)))
        path = normal_path;
    if (!path)
        return true;
    file = fopen(path, "r");
    if (!file) {
        if (strict && errno != ENOENT)
            perror("pinpass: config");
        return errno == ENOENT || !strict;
    }
    valid = ini(cfg, file, false, strict);
    fclose(file);
    return valid || !strict;
}
