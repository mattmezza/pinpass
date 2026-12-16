#include "ui.h"

#include <cui/cui_edit.h>
#include <fontconfig/fontconfig.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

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

static cui_theme theme_for(const Config *c, float scale)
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
    theme.font_size = c->font_size * scale;
    theme.radius = c->radius * scale;
    theme.scrollbar = (cui_scrollbar_style) {
        .visibility = CUI_SCROLLBAR_VISIBLE, .thickness = 5 * scale, .min_thumb = 12 * scale,
        .no_track = true,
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
    float scale = d->scale;
    cui_begin_box(ui, cui_id_from(ui, "heading"), (cui_box){
        .width = -1, .height = fmaxf(40, c->title_size * 1.35f) * scale, .row = true,
        .gap = 13 * scale, .align_y = CUI_ALIGN_CENTER,
    });
    cui_begin_box(ui, cui_id_from(ui, "icon-backdrop"), (cui_box){
        .width = 38 * scale, .height = 38 * scale, .radius = d->theme.radius, .align_x = CUI_ALIGN_CENTER,
        .align_y = CUI_ALIGN_CENTER, .background = blend(c->background, c->accent, .18f),
        .border_width = scale, .border = blend(c->background, c->border, .6f),
    });
    cui_icon(ui, cui_id_from(ui, "icon"), &d->theme, &d->icon, (cui_icon_options){
        .size = CUI_ICON_CUSTOM, .custom_size = 22 * scale, .custom_color = true,
        .color = c->foreground,
    });
    cui_end_box(ui);
    char title[TEXT_CAP];
    snprintf(title, sizeof(title), "%s", dialog_title(d->prompt));
    for (char *at = title; *at; ++at)
        if (*at == '\n')
            *at = ' ';
    cui_text_ellipsis(ui, cui_id_from(ui, "title"), cui_string(title),
        (cui_text_ellipsis_options){.width = -1, .font_size = c->title_size * scale,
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
        paragraph(d, "Preview · Use sample input only", d->theme.font_size - 2 * d->scale,
                  d->cfg->foreground);
    paragraph(d, detail(d->prompt), d->theme.font_size, d->cfg->muted);
    paragraph(d, d->prompt->error, d->theme.font_size, d->cfg->error);
}

static cui_str field_text(const Dialog *d, int index)
{
    return (cui_str){(const char *)d->secret->value[index], d->secret->length[index]};
}

static void selection(const FieldEdit *edit, size_t *start, size_t *end)
{
    *start = edit->anchor < edit->cursor ? edit->anchor : edit->cursor;
    *end = edit->anchor > edit->cursor ? edit->anchor : edit->cursor;
}

static void mask_run(Dialog *d, const char *mask, size_t columns, bool selected)
{
    if (!columns)
        return;
    const Config *c = d->cfg;
    cui_begin_box(d->cui, 0, (cui_box){.background = selected ? c->accent : (cui_color){0}});
    cui_text_line(d->cui, (cui_str){mask, columns * (sizeof(mask_dot) - 1)}, d->theme.font_size,
                  selected ? c->accent_text : c->foreground, 0, monospace);
    cui_end_box(d->cui);
}

static void caret(Dialog *d, bool visible, bool selected)
{
    cui_color color = selected ? d->cfg->accent : d->cfg->foreground;
    cui_begin_box(d->cui, 0, (cui_box){.width = CARET_WIDTH * d->scale,
        .height = ceilf(d->theme.font_size * 1.15f),
        .background = visible ? color : (cui_color){0}});
    cui_end_box(d->cui);
}

static void field_mask(Dialog *d, int index, bool focused, bool caret_visible)
{
    FieldEdit *edit = &d->fields[index];
    cui_str text = field_text(d, index);
    size_t columns = 0, cursor = 0, anchor = 0;
    if (d->cfg->hide_length) {
        /* Keep caret and selection geometry independent of the secret length. */
        columns = d->mask_columns < 6 ? d->mask_columns : 6;
        cursor = columns;
        anchor = edit->anchor == edit->cursor ? columns : 0;
    } else {
        cui_grapheme_iterator it = {text, 0};
        while (it.offset < text.length && cui_grapheme_iterator_next(&it) != SIZE_MAX) {
            ++columns;
            if (it.offset <= edit->cursor)
                cursor = columns;
            if (it.offset <= edit->anchor)
                anchor = columns;
        }
        size_t last_page = columns > d->mask_columns ? columns - d->mask_columns : 0;
        size_t first = edit->first_column < last_page ? edit->first_column : last_page;
        if (cursor < first)
            first = cursor;
        else if (cursor - first > d->mask_columns)
            first = cursor - d->mask_columns;
        edit->first_column = first;
        columns -= first;
        if (columns > d->mask_columns)
            columns = d->mask_columns;
        cursor -= first;
        anchor = anchor < first ? 0 : anchor - first;
        if (anchor > columns)
            anchor = columns;
    }
    char mask[MAX_MASK_COLUMNS * (sizeof(mask_dot) - 1)];
    for (size_t i = 0; i < columns; ++i)
        memcpy(mask + i * (sizeof(mask_dot) - 1), mask_dot, sizeof(mask_dot) - 1);
    if (!focused) {
        mask_run(d, mask, columns, false);
        return;
    }
    size_t start = cursor < anchor ? cursor : anchor;
    size_t end = cursor > anchor ? cursor : anchor;
    mask_run(d, mask, start, false);
    if (cursor == start)
        caret(d, caret_visible, start != end);
    mask_run(d, mask, end - start, true);
    if (cursor != start)
        caret(d, caret_visible, true);
    mask_run(d, mask, columns - end, false);
}

static void field(Dialog *d, int index, const char *label, double now)
{
    const Config *c = d->cfg;
    cui_context *ui = d->cui;
    float scale = d->scale;
    cui_begin_box(ui, cui_id_from(ui, index ? "repeat-wrapper" : "passphrase-wrapper"),
                  (cui_box){.width = -1, .gap = 6 * scale});
    cui_text_ellipsis(ui, cui_id_from(ui, index ? "repeat-label" : "label"), cui_string(label),
        (cui_text_ellipsis_options){.width = -1, .font_size = (c->font_size - 1) * scale,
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
        .width = -1, .height = fmaxf(42, c->font_size * 1.9f) * scale,
        .radius = d->theme.radius, .padding = FIELD_PADDING * scale,
        .align_y = CUI_ALIGN_CENTER, .row = true, .clip = true,
        .border_width = focused ? 2 * scale : scale,
        .border = focused ? c->accent : blend(c->background, c->border, .67f),
        .background = blend(c->background, c->foreground, .065f),
    });
    bool caret_visible = false;
    if (focused) {
        double tick = floor((now - d->caret_since) * 2);
        caret_visible = fmod(tick, 2) == 0;
        d->caret_deadline = d->caret_since + (tick + 1) * .5;
    }
    if (d->secret->length[index])
        field_mask(d, index, focused, caret_visible);
    else {
        caret(d, caret_visible, false);
        cui_begin_box(ui, 0, (cui_box){.width = CARET_GAP * scale});
        cui_end_box(ui);
        cui_text_line(ui, cui_string("Type passphrase"), d->theme.font_size, c->muted, 0, (cui_text_style){0});
    }
    cui_end_box(ui);
    cui_end_box(ui);
}

static bool button(Dialog *d, int control, const char *label)
{
    const Config *c = d->cfg;
    float scale = d->scale;
    bool primary = control == OK_BUTTON;
    cui_color face = primary ? c->accent : blend(c->background, c->foreground, .075f);
    cui_color fore = primary ? c->accent_text : c->foreground;
    cui_id id = cui_id_from(d->cui, primary ? "ok" : control == NO_BUTTON ? "no" : "cancel");
    if (d->focus == control && cui_focused(d->cui) != id)
        cui_focus(d->cui, id);
    return cui_button_ex(d->cui, id, &d->theme, cui_string(label),
        (cui_button_options){
            .variant = CUI_BUTTON_CUSTOM, .height = fmaxf(36, c->font_size * 1.7f) * scale,
            .font_size = (c->font_size - 1) * scale, .label_width = (d->width - 2 * c->padding * scale) / 4.5f,
            .rounding = CUI_BUTTON_ROUNDED_CUSTOM, .radius = d->theme.radius, .skip_tab = true,
            .custom_border_edges = scale != 1, .border_edges = {scale, scale, scale, scale},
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
    float scale = d->scale;
    float padding = c->padding * scale;
    if (!cui_begin_frame(ui, d->width, height, now))
        return (cui_draw_list){0};
    d->caret_deadline = 0;
    cui_begin_box(ui, cui_id_from(ui, "dialog"), (cui_box){
        .width = -1, .height = d->height ? -1 : 0, .padding = padding, .gap = 14 * scale,
        .radius = d->theme.radius, .border_width = c->border_width * scale, .border = c->border,
        .background = c->background,
    });
    heading(d);
    if (*detail(p) || *p->error || p->preview) {
        cui_id id = cui_id_from(ui, "description");
        if (d->detail_height > 0) {
            cui_scroll_options options = {.width = d->width - 2 * padding,
                .height = d->detail_height, .vertical = true, .auto_measure_content = true,
                .wheel_step = d->theme.font_size * 2};
            if (cui_scrollable_begin(ui, id, &d->theme, &d->scroll, options)) {
                cui_begin_box(ui, cui_id_from(ui, "description-copy"), (cui_box){.width = -1, .gap = 6 * scale});
                body(d);
                cui_end_box(ui);
                cui_scrollable_end_ex(ui, id, &d->theme, &d->scroll, options);
            }
        } else {
            cui_begin_box(ui, id, (cui_box){.width = -1, .gap = 6 * scale});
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
        .width = -1, .row = true, .gap = 8 * scale, .align_x = CUI_ALIGN_END, .align_y = CUI_ALIGN_CENTER,
    });
    if (p->mode == UNLOCK && (d->mismatch || d->caps))
        cui_text_ellipsis(ui, cui_id_from(ui, "input-status"),
            cui_string(d->mismatch ? provided(p->repeat_error, "Passphrases do not match.") : "Caps Lock is on"),
            (cui_text_ellipsis_options){.width = -1, .font_size = (c->font_size - 2) * scale, .color = c->error});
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

bool dialog_open(Dialog *d, const Config *c, const Prompt *p, Secret *secret,
                 float scale, int max_w, int max_h)
{
    *d = (Dialog){.cfg = c, .prompt = p, .secret = secret};
    d->focus = p->mode == UNLOCK ? FIELD : p->mode == MESSAGE || p->focus > 0 ? OK_BUTTON : CANCEL_BUTTON;
    if (max_w < 180 || max_h < 180 || !open_fonts(d))
        return false;
    d->cui = cui_create((cui_config){
        .width = max_w, .height = max_h, .max_elements = 512, .max_commands = 512,
        .measure = cui_font_measure, .measure_user = d->font, .measure_styled = cui_font_measure_styled,
        .font_metrics = cui_font_get_metrics, .text_geometry = cui_font_text_geometry,
        .text_geometry_line = cui_font_text_geometry_line, .text_capabilities = cui_font_text_capabilities(),
    });
    if (!d->cui)
        return false;
    const char *icon = p->mode == UNLOCK ? lock_icon : p->mode == CONFIRM ? shield_icon : info_icon;
    const char *end = p->mode == UNLOCK ? lock_icon_end : p->mode == CONFIRM ? shield_icon_end : info_icon_end;
    cui_icon_state_init(&d->icon);
    cui_icon_set_data(&d->icon, (cui_str){icon, (size_t)(end - icon)});

    scale = fminf(scale, fmaxf(1, max_w / 320.0f));
    int target;
    float description;
    for (;;) {
        d->scale = scale;
        d->theme = theme_for(c, scale);
        d->width = (int)fminf(roundf(c->width * scale), max_w);
        bool done = false;
        Result ignored;
        compose(d, max_h, 0, &ignored, &done);
        target = (int)ceilf(cui_bounds(d->cui, cui_id_from(d->cui, "dialog")).h);
        description = cui_bounds(d->cui, cui_id_from(d->cui, "description")).h;
        /* Leave room for controls and a line of scrollable text on a small monitor. */
        float minimum = target - fmaxf(0, description - 25 * scale);
        if (minimum <= max_h || scale <= 1)
            break;
        scale = fmaxf(1, scale * (max_h - 4) / minimum);
    }
    if (target > max_h && description > 0)
        d->detail_height = fmaxf(25 * d->scale, description - (target - max_h));
    d->height = target < max_h ? target : max_h;
    if (d->height <= 0)
        return false;
    if (p->mode == UNLOCK) {
        float width = d->width - (2 * (c->padding + FIELD_PADDING) + CARET_WIDTH + CARET_GAP) * d->scale;
        float advance = cui_measure_text_ex(d->cui, cui_string(mask_dot), d->theme.font_size, monospace).width;
        d->mask_columns = (size_t)fminf(MAX_MASK_COLUMNS, fmaxf(0, floorf(width / fmaxf(1, advance))));
    }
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
        d->fields[REPEAT_FIELD] = (FieldEdit){0};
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

static size_t space_width(cui_str text, size_t offset)
{
    wchar_t scalar;
    mbstate_t state = {0};
    size_t width = mbrtowc(&scalar, text.data + offset, text.length - offset, &state);
    if (width == (size_t)-1 || width == (size_t)-2 || !width)
        return 0;
    return iswspace(scalar) || scalar == 0xa0 || scalar == 0x2007 || scalar == 0x202f ? width : 0;
}

static size_t word_position(cui_str text, size_t cursor, bool backwards)
{
    if (backwards) {
        while (cursor) {
            size_t prev = cursor - 1;
            while (((unsigned char)text.data[prev] & 0xc0) == 0x80)
                --prev;
            if (!space_width(text, prev))
                break;
            cursor = prev;
        }
        return cui_word_previous(text, cursor);
    }
    for (size_t width; cursor < text.length && (width = space_width(text, cursor));)
        cursor += width;
    return cui_word_next(text, cursor);
}

static size_t on_grapheme(cui_str text, size_t position, bool backwards)
{
    if (!position || position == text.length || cui_grapheme_boundary(text, position))
        return position;
    return backwards ? cui_grapheme_previous(text, position) : cui_grapheme_next(text, position);
}

static size_t field_position(const Dialog *d, size_t cursor, FieldMotion motion)
{
    cui_str text = field_text(d, d->focus);
    switch (motion) {
    case FIELD_START: return 0;
    case FIELD_END: return text.length;
    case CHAR_LEFT: return cui_grapheme_previous(text, cursor);
    case CHAR_RIGHT: return cui_grapheme_next(text, cursor);
    case WORD_LEFT: return on_grapheme(text, word_position(text, cursor, true), true);
    case WORD_RIGHT: return on_grapheme(text, word_position(text, cursor, false), false);
    }
    return cursor;
}

void dialog_select_all(Dialog *d)
{
    d->fields[d->focus].anchor = 0;
    d->fields[d->focus].cursor = d->secret->length[d->focus];
}

void dialog_move(Dialog *d, FieldMotion motion, bool extend)
{
    FieldEdit *edit = &d->fields[d->focus];
    size_t start, end;
    selection(edit, &start, &end);
    if (!extend && start != end && (motion == CHAR_LEFT || motion == CHAR_RIGHT))
        edit->cursor = motion == CHAR_LEFT ? start : end;
    else
        edit->cursor = field_position(d, edit->cursor, motion);
    if (!extend)
        edit->anchor = edit->cursor;
}

static void replace_range(Dialog *d, size_t start, size_t end, size_t size)
{
    Secret *secret = d->secret;
    unsigned char *text = secret->value[d->focus];
    size_t old_length = secret->length[d->focus];
    size_t length = old_length - (end - start) + size;
    memmove(text + start + size, text + end, old_length - end);
    memcpy(text + start, secret->scratch, size);
    /* Clear the old tail, including any duplicate bytes left by memmove. */
    if (length < old_length)
        explicit_bzero(text + length, old_length - length);
    secret->length[d->focus] = length;
    FieldEdit *edit = &d->fields[d->focus];
    edit->anchor = edit->cursor = on_grapheme(field_text(d, d->focus), start + size, false);
    if (!length)
        edit->first_column = 0;
    d->mismatch = false;
}

size_t dialog_insert_capacity(const Dialog *d)
{
    size_t start, end;
    selection(&d->fields[d->focus], &start, &end);
    return SECRET_CAP - 1 - (d->secret->length[d->focus] - (end - start));
}

bool dialog_insert(Dialog *d, size_t size)
{
    if (!size || size > dialog_insert_capacity(d))
        return false;
    size_t start, end;
    selection(&d->fields[d->focus], &start, &end);
    replace_range(d, start, end, size);
    return true;
}

void dialog_delete(Dialog *d, FieldMotion motion)
{
    size_t start, end;
    selection(&d->fields[d->focus], &start, &end);
    if (start == end) {
        size_t target = field_position(d, start, motion);
        if (target < start)
            start = target;
        else
            end = target;
    }
    if (start != end)
        replace_range(d, start, end, 0);
}

void dialog_clear(Dialog *d)
{
    replace_range(d, 0, d->secret->length[d->focus], 0);
}
