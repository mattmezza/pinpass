#ifndef PINPASS_UI_H
#define PINPASS_UI_H

#include "pinpass.h"
#include <cui/cui_components.h>
#include <cui/cui_icon.h>
#include <cui/cui_scroll.h>
#include <cui/cui_software.h>

enum { FIELD, REPEAT_FIELD, CANCEL_BUTTON, NO_BUTTON, OK_BUTTON };

typedef enum { FIELD_START, FIELD_END, CHAR_LEFT, CHAR_RIGHT, WORD_LEFT, WORD_RIGHT } FieldMotion;

typedef struct {
    size_t anchor, cursor, first_column;
} FieldEdit;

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
    FieldEdit fields[2];
    size_t mask_columns;
    double caret_since, caret_deadline;
    float scale, detail_height;
    bool caps, mismatch;
} Dialog;

bool dialog_open(Dialog *, const Config *, const Prompt *, Secret *,
                 float scale, int max_width, int max_height);
void dialog_close(Dialog *);
bool dialog_draw(Dialog *, double now, Result *);
bool dialog_activate(Dialog *, int control, Result *);
void dialog_tab(Dialog *, bool backwards);
void dialog_select_all(Dialog *);
void dialog_move(Dialog *, FieldMotion, bool extend);
void dialog_delete(Dialog *, FieldMotion);
void dialog_clear(Dialog *);
size_t dialog_insert_capacity(const Dialog *);
/* The host stages valid UTF-8 in Secret.scratch and wipes it after insertion. */
bool dialog_insert(Dialog *, size_t size);
const char *dialog_title(const Prompt *);

#endif
