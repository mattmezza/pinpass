#include "ui.h"

#include <fontconfig/fontconfig.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

extern const unsigned char geist[], geist_end[], geist_bold[], geist_bold_end[];
extern const unsigned char geist_mono[], geist_mono_end[];
extern const char lock_icon[], lock_icon_end[], shield_icon[], shield_icon_end[];
extern const char info_icon[], info_icon_end[];

static const cui_text_style semibold = {.weight = CUI_TEXT_WEIGHT_SEMIBOLD};
static const cui_text_style monospace = {.monospace = true};
static const char mask_dot[] = "•";
enum { FIELD_PADDING = 12, CARET_WIDTH = 2, CARET_GAP = 3, MAX_MASK_COLUMNS = 512 };

static const char *provided(const char *text, const char *fallback)
{
    return *text ? text : fallback;
}

const char *dialog_title(const Prompt *p)
{
    return provided(p->title, p->mode == UNLOCK ? "Unlock key" :
                    p->mode == CONFIRM ? "Confirm request" : "Pinpass");
}

static cui_color blend(cui_color a, cui_color b, float amount)
{
    return (cui_color){a.r + (b.r - a.r) * amount, a.g + (b.g - a.g) * amount,
                       a.b + (b.b - a.b) * amount, 255};
}

static cui_font *system_font(const char *name, bool bold)
{
    if (*name == '/')
        return bold ? NULL : cui_font_open(name);
    FcConfig *config = FcInitLoadConfigAndFonts();
    if (!config)
        return NULL;
    FcPattern *pattern = FcNameParse((const FcChar8 *)name);
    cui_font *font = NULL;
    if (pattern) {
        if (bold) {
            FcPatternDel(pattern, FC_WEIGHT);
            FcPatternAddInteger(pattern, FC_WEIGHT, FC_WEIGHT_SEMIBOLD);
        }
        FcConfigSubstitute(config, pattern, FcMatchPattern);
        FcDefaultSubstitute(pattern);
        FcResult result;
        FcPattern *match = FcFontMatch(config, pattern, &result);
        if (match) {
            FcChar8 *file;
            if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch)
                font = cui_font_open((const char *)file);
            FcPatternDestroy(match);
        }
        FcPatternDestroy(pattern);
    }
    FcConfigDestroy(config);
    return font;
}

static bool open_fonts(Dialog *d)
{
    size_t family = strcspn(d->cfg->font, ":");
    bool builtin = family == 5 && !strncmp(d->cfg->font, "Geist", family);
    if (!builtin) {
        d->font = system_font(d->cfg->font, false);
        if (d->font)
            d->bold = system_font(d->cfg->font, true);
    }
    if (!d->font) {
        d->font = cui_font_open_memory(geist, (size_t)(geist_end - geist));
        d->bold = cui_font_open_memory(geist_bold, (size_t)(geist_bold_end - geist_bold));
    }
    if (strcmp(d->cfg->mono_font, "Geist Mono"))
        d->mono = system_font(d->cfg->mono_font, false);
    if (!d->mono)
        d->mono = cui_font_open_memory(geist_mono, (size_t)(geist_mono_end - geist_mono));
    if (!(d->font && d->mono))
        return false;
    if (d->bold)
        cui_font_set_style(d->font, semibold, d->bold);
    cui_font_set_style(d->font, monospace, d->mono);
    return true;
}

static cui_theme theme_for(const Config *c)
{
    cui_theme theme = cui_theme_dark();
    theme.background = c->background;
    theme.border = c->border;
    theme.text = c->foreground;
    theme.muted = c->muted;
    theme.danger = c->error;
    theme.focus = c->accent;
    theme.primary = c->accent;
    theme.on_primary = c->accent_text;
    theme.font_size = (float)c->font_size;
    theme.radius = (float)c->radius;
    theme.scrollbar = (cui_scrollbar_style) {
        .visibility = CUI_SCROLLBAR_VISIBLE, .thickness = 5, .no_track = true,
        .custom_thumb_color = true, .thumb_color = c->border,
    };
    return theme;
}

static void paragraph(Dialog *d, const char *text, float size, cui_color color)
{
    if (*text)
        cui_label_source(d->cui, &d->theme, (cui_label_options){
            .primary = cui_string(text), .font_size = size, .line_height = ceilf(size * 1.43f),
            .custom_color = true, .color = color,
        });
}

static void heading(Dialog *d)
{
    const Config *c = d->cfg;
    cui_context *ui = d->cui;
    cui_begin_box(ui, cui_id_from(ui, "heading"), (cui_box){
        .width = -1, .height = fmaxf(40, c->title_size * 1.35f), .row = true,
        .gap = 13, .align_y = CUI_ALIGN_CENTER,
    });
    cui_begin_box(ui, cui_id_from(ui, "icon-backdrop"), (cui_box){
        .width = 38, .height = 38, .radius = c->radius, .align_x = CUI_ALIGN_CENTER,
        .align_y = CUI_ALIGN_CENTER, .background = blend(c->background, c->accent, .18f),
        .border_width = 1, .border = blend(c->background, c->border, .6f),
    });
    cui_icon(ui, cui_id_from(ui, "icon"), &d->theme, &d->icon, (cui_icon_options){
        .size = CUI_ICON_CUSTOM, .custom_size = 22, .custom_color = true,
        .color = c->foreground,
    });
    cui_end_box(ui);
    char title[TEXT_CAP];
    snprintf(title, sizeof(title), "%s", dialog_title(d->prompt));
    for (char *at = title; *at; ++at)
        if (*at == '\n')
            *at = ' ';
    cui_text_ellipsis(ui, cui_id_from(ui, "title"), cui_string(title),
        (cui_text_ellipsis_options){.width = -1, .font_size = c->title_size,
            .color = c->foreground, .text_style = semibold});
    cui_end_box(ui);
}

static const char *detail(const Prompt *p)
{
    return provided(p->description, p->mode == UNLOCK ? "Enter the passphrase requested by GnuPG." :
                    p->mode == CONFIRM ? "GnuPG is asking you to confirm this operation." : "");
}

static void body(Dialog *d)
{
    if (d->prompt->preview)
        paragraph(d, "Preview · Use sample input only", d->cfg->font_size - 2, d->cfg->foreground);
    paragraph(d, detail(d->prompt), d->cfg->font_size, d->cfg->muted);
    paragraph(d, d->prompt->error, d->cfg->font_size, d->cfg->error);
}

static void field(Dialog *d, int index, const char *label, double now)
{
    const Config *c = d->cfg;
    cui_context *ui = d->cui;
    cui_begin_box(ui, cui_id_from(ui, index ? "repeat-wrapper" : "passphrase-wrapper"),
                  (cui_box){.width = -1, .gap = 6});
    cui_text_ellipsis(ui, cui_id_from(ui, index ? "repeat-label" : "label"), cui_string(label),
        (cui_text_ellipsis_options){.width = -1, .font_size = c->font_size - 1,
            .color = c->foreground, .text_style = semibold});
    cui_id id = cui_id_from(ui, index ? "repeat-field" : "passphrase-field");
    cui_interaction action = cui_interact(ui, id, CUI_ROLE_TEXTBOX, cui_string(label), false, false, 0);
    cui_set_semantic_details(ui, id, (cui_semantic_details){.password = true, .pointer_activatable = true});
    if (action.activated || (action.pressed && d->focus != index)) {
        d->focus = index;
        d->caret_since = now;
    }
    bool focused = d->focus == index;
    if (focused && cui_focused(ui) != id)
        cui_focus(ui, id);
    cui_begin_box(ui, id, (cui_box){
        .width = -1, .height = fmaxf(42, c->font_size * 1.9f), .radius = c->radius,
        .padding = FIELD_PADDING, .gap = CARET_GAP, .align_y = CUI_ALIGN_CENTER, .row = true, .clip = true,
        .border_width = focused ? 2 : 1,
        .border = focused ? c->accent : blend(c->background, c->border, .67f),
        .background = blend(c->background, c->foreground, .065f),
    });
    /* Submit mask glyphs only and keep space for the caret in the viewport. */
    size_t length = d->secret->length[index];
    size_t count = 0;
    if (length) {
        if (c->hide_length)
            count = d->mask_columns < 6 ? d->mask_columns : 6;
        else {
            for (size_t i = 0; i < length && count < d->mask_columns; ++i)
                count += (d->secret->value[index][i] & 0xc0) != 0x80;
        }
    }
    if (count) {
        const size_t dot_bytes = sizeof(mask_dot) - 1;
        char mask[MAX_MASK_COLUMNS * (sizeof(mask_dot) - 1)];
        for (size_t i = 0; i < count; ++i)
            memcpy(mask + i * dot_bytes, mask_dot, dot_bytes);
        cui_text_line(ui, (cui_str){mask, count * dot_bytes}, c->font_size, c->foreground, 0, monospace);
    }
    bool caret_visible = false;
    if (focused) {
        double tick = floor((now - d->caret_since) * 2);
        caret_visible = fmod(tick, 2) == 0;
        d->caret_deadline = d->caret_since + (tick + 1) * .5;
    }
    cui_begin_box(ui, 0, (cui_box){.width = CARET_WIDTH, .height = ceilf(c->font_size * 1.15f),
        .background = caret_visible ? c->foreground : (cui_color){0}});
    cui_end_box(ui);
    if (!length)
        cui_text_line(ui, cui_string("Type passphrase"), c->font_size, c->muted, 0, (cui_text_style){0});
    cui_end_box(ui);
    cui_end_box(ui);
}

static bool button(Dialog *d, int control, const char *label)
{
    const Config *c = d->cfg;
    bool primary = control == OK_BUTTON;
    cui_color face = primary ? c->accent : blend(c->background, c->foreground, .075f);
    cui_color fore = primary ? c->accent_text : c->foreground;
    cui_id id = cui_id_from(d->cui, primary ? "ok" : control == NO_BUTTON ? "no" : "cancel");
    if (d->focus == control && cui_focused(d->cui) != id)
        cui_focus(d->cui, id);
    return cui_button_ex(d->cui, id, &d->theme, cui_string(label),
        (cui_button_options){
            .variant = CUI_BUTTON_CUSTOM, .height = fmaxf(36, c->font_size * 1.7f),
            .font_size = c->font_size - 1, .label_width = (d->width - 2 * c->padding) / 4.5f,
            .rounding = CUI_BUTTON_ROUNDED_CUSTOM, .radius = c->radius, .skip_tab = true,
            .hide_focus_ring = true, .outline = d->focus == control,
            .custom_colors = true, .colors = {
                .normal = face, .hover = blend(face, c->foreground, .12f),
                .active = blend(face, c->foreground, .22f), .foreground = fore,
                .border = primary ? face : blend(c->background, c->border, .68f),
                .outline_border = c->foreground, .outline_foreground = fore,
                .outline_normal = face, .outline_hover = blend(face, c->foreground, .12f),
                .outline_active = blend(face, c->foreground, .22f),
            },
        });
}

static cui_draw_list compose(Dialog *d, int height, double now, Result *result, bool *done)
{
    cui_context *ui = d->cui;
    const Config *c = d->cfg;
    const Prompt *p = d->prompt;
    if (!cui_begin_frame(ui, d->width, height, now))
        return (cui_draw_list){0};
    d->caret_deadline = 0;
    cui_begin_box(ui, cui_id_from(ui, "dialog"), (cui_box){
        .width = -1, .height = d->height ? -1 : 0, .padding = c->padding, .gap = 14,
        .radius = c->radius, .border_width = c->border_width, .border = c->border,
        .background = c->background,
    });
    heading(d);
    if (*detail(p) || *p->error || p->preview) {
        cui_id id = cui_id_from(ui, "description");
        if (d->detail_height > 0) {
            cui_scroll_options options = {.width = d->width - 2 * c->padding,
                .height = d->detail_height, .vertical = true, .auto_measure_content = true,
                .wheel_step = c->font_size * 2};
            if (cui_scrollable_begin(ui, id, &d->theme, &d->scroll, options)) {
                cui_begin_box(ui, cui_id_from(ui, "description-copy"), (cui_box){.width = -1, .gap = 6});
                body(d);
                cui_end_box(ui);
                cui_scrollable_end_ex(ui, id, &d->theme, &d->scroll, options);
            }
        } else {
            cui_begin_box(ui, id, (cui_box){.width = -1, .gap = 6});
            body(d);
            cui_end_box(ui);
        }
    }
    if (p->mode == UNLOCK) {
        field(d, FIELD, provided(p->prompt, "Passphrase"), now);
        if (*p->repeat)
            field(d, REPEAT_FIELD, p->repeat, now);
    }
    cui_begin_box(ui, cui_id_from(ui, "actions"), (cui_box){
        .width = -1, .row = true, .gap = 8, .align_x = CUI_ALIGN_END, .align_y = CUI_ALIGN_CENTER,
    });
    if (p->mode == UNLOCK && (d->mismatch || d->caps))
        cui_text_ellipsis(ui, cui_id_from(ui, "input-status"),
            cui_string(d->mismatch ? provided(p->repeat_error, "Passphrases do not match.") : "Caps Lock is on"),
            (cui_text_ellipsis_options){.width = -1, .font_size = c->font_size - 2, .color = c->error});
    if (p->mode != MESSAGE && button(d, CANCEL_BUTTON, provided(p->cancel, "Cancel")))
        *done = dialog_activate(d, CANCEL_BUTTON, result);
    if (p->mode == CONFIRM && *p->no && button(d, NO_BUTTON, p->no))
        *done = dialog_activate(d, NO_BUTTON, result);
    const char *ok = provided(p->ok, p->mode == UNLOCK ? "Unlock" :
                              p->mode == CONFIRM ? "Confirm" : "Close");
    if (button(d, OK_BUTTON, ok))
        *done = dialog_activate(d, OK_BUTTON, result);
    cui_end_box(ui);
    cui_end_box(ui);
    return cui_end_frame(ui);
}

bool dialog_open(Dialog *d, const Config *c, const Prompt *p, Secret *secret, int max_w, int max_h)
{
    *d = (Dialog){.cfg = c, .prompt = p, .secret = secret, .theme = theme_for(c),
        .width = c->width < max_w ? c->width : max_w};
    d->focus = p->mode == UNLOCK ? FIELD : p->mode == MESSAGE || p->focus > 0 ? OK_BUTTON : CANCEL_BUTTON;
    if (d->width < 180 || max_h < 180 || !open_fonts(d))
        return false;
    d->cui = cui_create((cui_config){
        .width = d->width, .height = max_h, .max_elements = 512, .max_commands = 512,
        .measure = cui_font_measure, .measure_user = d->font, .measure_styled = cui_font_measure_styled,
        .font_metrics = cui_font_get_metrics, .text_geometry = cui_font_text_geometry,
        .text_geometry_line = cui_font_text_geometry_line, .text_capabilities = cui_font_text_capabilities(),
    });
    if (!d->cui)
        return false;
    if (p->mode == UNLOCK) {
        float width = d->width - 2 * (c->padding + FIELD_PADDING) - CARET_WIDTH - CARET_GAP;
        float advance = cui_measure_text_ex(d->cui, cui_string(mask_dot), c->font_size, monospace).width;
        d->mask_columns = (size_t)fminf(MAX_MASK_COLUMNS, fmaxf(0, floorf(width / fmaxf(1, advance))));
    }
    const char *icon = p->mode == UNLOCK ? lock_icon : p->mode == CONFIRM ? shield_icon : info_icon;
    const char *end = p->mode == UNLOCK ? lock_icon_end : p->mode == CONFIRM ? shield_icon_end : info_icon_end;
    cui_icon_state_init(&d->icon);
    cui_icon_set_data(&d->icon, (cui_str){icon, (size_t)(end - icon)});

    bool done = false;
    Result ignored;
    compose(d, max_h, 0, &ignored, &done);
    float natural = cui_bounds(d->cui, cui_id_from(d->cui, "dialog")).h;
    float description = cui_bounds(d->cui, cui_id_from(d->cui, "description")).h;
    int target = (int)ceilf(natural);
    if (target > max_h && description > 0)
        d->detail_height = fmaxf(25, description - (target - max_h));
    d->height = target < max_h ? target : max_h;
    if (d->height <= 0)
        return false;
    d->renderer = cui_software_create(d->width, d->height, d->font);
    return d->renderer != NULL;
}

void dialog_close(Dialog *d)
{
    cui_software_destroy(d->renderer);
    cui_destroy(d->cui);
    cui_icon_state_destroy(&d->icon);
    cui_font_close(d->font);
    cui_font_close(d->bold);
    cui_font_close(d->mono);
}

bool dialog_draw(Dialog *d, double now, Result *result)
{
    int focus = d->focus;
    bool mismatch = d->mismatch;
    bool done = false;
    cui_draw_list list = compose(d, d->height, now, result, &done);
    if (!done && (d->focus != focus || d->mismatch != mismatch)) {
        d->caret_since = now;
        list = compose(d, d->height, now, result, &done);
    }
    if (!cui_software_render(d->renderer, &list, d->cfg->background)) {
        *result = UNAVAILABLE;
        return true;
    }
    return done;
}

static bool same_secret(const Secret *secret)
{
    size_t length = secret->length[0] > secret->length[1] ? secret->length[0] : secret->length[1];
    unsigned diff = secret->length[0] != secret->length[1];
    for (size_t i = 0; i < length; ++i)
        diff |= secret->value[0][i] ^ secret->value[1][i];
    return diff == 0;
}

bool dialog_activate(Dialog *d, int control, Result *result)
{
    if (control == FIELD && *d->prompt->repeat) {
        d->focus = REPEAT_FIELD;
        return false;
    }
    if (control == CANCEL_BUTTON)
        *result = CANCEL;
    else if (control == NO_BUTTON)
        *result = REJECT;
    else if (d->prompt->mode == UNLOCK && *d->prompt->repeat && !same_secret(d->secret)) {
        explicit_bzero(d->secret->value[1], d->secret->length[1]);
        d->secret->length[1] = 0;
        d->focus = REPEAT_FIELD;
        d->mismatch = true;
        return false;
    } else
        *result = ACCEPT;
    return true;
}

void dialog_tab(Dialog *d, bool backwards)
{
    const Prompt *p = d->prompt;
    int options[5], count = 0;
    if (p->mode == UNLOCK) {
        options[count++] = FIELD;
        if (*p->repeat)
            options[count++] = REPEAT_FIELD;
    }
    if (p->mode != MESSAGE)
        options[count++] = CANCEL_BUTTON;
    if (p->mode == CONFIRM && *p->no)
        options[count++] = NO_BUTTON;
    options[count++] = OK_BUTTON;
    for (int i = 0; i < count; ++i)
        if (options[i] == d->focus) {
            d->focus = options[(i + (backwards ? count - 1 : 1)) % count];
            return;
        }
}
