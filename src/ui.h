#ifndef PINPASS_UI_H
#define PINPASS_UI_H

#include "pinpass.h"
#include <cui/cui_components.h>
#include <cui/cui_icon.h>
#include <cui/cui_scroll.h>
#include <cui/cui_software.h>

enum { FIELD, REPEAT_FIELD, CANCEL_BUTTON, NO_BUTTON, OK_BUTTON };

typedef struct {
    const Config *cfg;
    const Prompt *prompt;
    Secret *secret;
    cui_context *cui;
    cui_font *font, *bold, *mono;
    cui_software *renderer;
    cui_icon_state icon;
    cui_scroll_state scroll;
    cui_theme theme;
    int width, height, focus;
    size_t mask_columns;
    double caret_since, caret_deadline;
    float detail_height;
    bool caps, mismatch;
} Dialog;

bool dialog_open(Dialog *, const Config *, const Prompt *, Secret *,
                 int max_width, int max_height);
void dialog_close(Dialog *);
bool dialog_draw(Dialog *, double now, Result *);
bool dialog_activate(Dialog *, int control, Result *);
void dialog_tab(Dialog *, bool backwards);
const char *dialog_title(const Prompt *);

#endif
