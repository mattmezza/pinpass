#ifndef PINPASS_H
#define PINPASS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <cui/cui.h>

enum { TEXT_CAP = 1024, SECRET_CAP = 8192, WIRE_CAP = 1002 };

typedef enum { MONITOR_ACTIVE, MONITOR_POINTER, MONITOR_PRIMARY } Monitor;
typedef enum { UNLOCK, CONFIRM, MESSAGE } Mode;
typedef enum { ACCEPT, CANCEL, REJECT, TIMEOUT, UNAVAILABLE, DISCONNECTED } Result;

typedef struct {
    int width, padding, radius, border_width, font_size, title_size, timeout;
    double xft_dpi;
    bool grab, hide_length;
    Monitor monitor;
    char font[256], mono_font[256];
    cui_color background, foreground, muted, border, accent, accent_text, error;
} Config;

typedef struct {
    Mode mode;
    int timeout, focus;
    bool force_grab, preview;
    unsigned long parent;
    char display[256];
    char title[TEXT_CAP], description[TEXT_CAP], error[TEXT_CAP];
    char prompt[TEXT_CAP], repeat[TEXT_CAP], repeat_error[TEXT_CAP];
    char ok[TEXT_CAP], cancel[TEXT_CAP], no[TEXT_CAP];
} Prompt;

typedef struct {
    unsigned char value[2][SECRET_CAP];
    size_t length[2];
    unsigned char scratch[SECRET_CAP];
    unsigned char wire[WIRE_CAP];
} Secret;

extern const char default_config[], default_config_end[];

bool pinpass_number(const char *text, int min, int max, int *out);
bool config_load(Config *cfg, const char *resources, const char *path, bool strict);
bool config_path(char *path, size_t size);
Secret *secret_open(void);
void secret_close(Secret *secret);
Result prompt_show(const Prompt *, Secret *, const char *config_path, int peer);
int prompt_diagnostics(const char *display, const char *path, bool graphical);
int protocol(Prompt initial, const char *config_path);

#endif
