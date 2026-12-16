#include "ui.h"

#include <cui/cui_edit.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/shape.h>
#include <X11/keysym.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>
#include <errno.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int x, y, width, height;
} Area;

typedef struct {
    Display *display;
    Window root, window, previous_focus;
    int previous_revert;
    bool grabbed;
    XImage *image;
    GC gc;
    struct xkb_context *keys;
    struct xkb_compose_table *table;
    struct xkb_compose_state *compose;
} Host;

static double now(void)
{
    struct timespec n;
    clock_gettime(CLOCK_MONOTONIC, &n);
    return (double)n.tv_sec + (double)n.tv_nsec / 1e9;
}

static int tolerate_x_error(Display *display, XErrorEvent *error)
{
    (void)display;
    (void)error;
    return 0;
}

enum { BASE_DPI = 96 };

static uint32_t settings_uint(const unsigned char *data, unsigned bytes, bool little_endian)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value = (value << 8) | data[little_endian ? bytes - i - 1 : i];
    return value;
}

static double settings_dpi(const unsigned char *data, size_t size)
{
    if (size < 12 || (data[0] != LSBFirst && data[0] != MSBFirst))
        return 0;
    bool little_endian = data[0] == LSBFirst;
    uint32_t count = settings_uint(data + 8, 4, little_endian);
    const unsigned char *end = data + size;
    data += 12;
    double dpi = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (end - data < 12)
            return 0;
        unsigned type = data[0];
        size_t length = settings_uint(data + 2, 2, little_endian);
        size_t header = 8 + ((length + 3) & ~(size_t)3);
        if (header > (size_t)(end - data) - 4)
            return 0;
        bool is_dpi = type == 0 && length == sizeof "Xft/DPI" - 1 &&
            !memcmp(data + 4, "Xft/DPI", length);
        data += header;
        switch (type) {
        case 0: /* Integer */
            if (is_dpi)
                dpi = settings_uint(data, 4, little_endian) / 1024.0;
            data += 4;
            break;
        case 1: /* String */
            length = settings_uint(data, 4, little_endian);
            data += 4;
            if (length > (size_t)(end - data))
                return 0;
            length = (length + 3) & ~(size_t)3;
            if (length > (size_t)(end - data))
                return 0;
            data += length;
            break;
        case 2: /* Color */
            if (end - data < 8)
                return 0;
            data += 8;
            break;
        default:
            return 0;
        }
    }
    return dpi;
}

static double session_dpi(Display *display, double xft_dpi)
{
    char name[32];
    snprintf(name, sizeof(name), "_XSETTINGS_S%d", DefaultScreen(display));
    Atom selection = XInternAtom(display, name, True);
    Atom property = XInternAtom(display, "_XSETTINGS_SETTINGS", True);
    Window owner = selection != None ? XGetSelectionOwner(display, selection) : None;
    double dpi = 0;
    if (owner != None && property != None) {
        Atom type;
        int format;
        unsigned long size, remaining;
        unsigned char *data = NULL;
        if (XGetWindowProperty(display, owner, property, 0, 65536, False, property,
                               &type, &format, &size, &remaining, &data) == Success &&
            type == property && format == 8 && data && !remaining)
            dpi = settings_dpi(data, size);
        if (data)
            XFree(data);
    }
    if (dpi < 48 || dpi > 768)
        dpi = xft_dpi;
    return dpi >= 48 && dpi <= 768 ? dpi : BASE_DPI;
}

static bool window_center(Display *display, Window root, Window window, int *x, int *y)
{
    XWindowAttributes attr;
    Window child;
    return window > 1 && window != root && XGetWindowAttributes(display, window, &attr) &&
           XTranslateCoordinates(display, window, root, attr.width / 2, attr.height / 2, x, y, &child);
}

static Area monitor(Host *h, Monitor placement, Window parent)
{
    int screen = DefaultScreen(h->display);
    Area area = {0, 0, DisplayWidth(h->display, screen), DisplayHeight(h->display, screen)};
    int x = area.width / 2, y = area.height / 2, rx, ry, wx, wy;
    Window root, child;
    unsigned mask;
    if (XQueryPointer(h->display, h->root, &root, &child, &rx, &ry, &wx, &wy, &mask)) {
        x = rx;
        y = ry;
    }
    if (placement == MONITOR_ACTIVE &&
        !window_center(h->display, h->root, parent, &x, &y))
        window_center(h->display, h->root, h->previous_focus, &x, &y);

    int major = 1, minor = 5;
    if (!XRRQueryVersion(h->display, &major, &minor) || (major == 1 && minor < 5))
        return area;
    int count;
    XRRMonitorInfo *monitors = XRRGetMonitors(h->display, h->root, True, &count);
    if (monitors && count > 0) {
        int selected = 0;
        for (int i = 0; i < count; ++i) {
            XRRMonitorInfo *m = &monitors[i];
            if (m->primary)
                selected = i;
            if (placement != MONITOR_PRIMARY && x >= m->x && x < m->x + m->width &&
                y >= m->y && y < m->y + m->height) {
                selected = i;
                break;
            }
        }
        XRRMonitorInfo m = monitors[selected];
        if (m.width && m.height)
            area = (Area){m.x, m.y, m.width, m.height};
    }
    XRRFreeMonitors(monitors);
    return area;
}

static void shape(Host *h, const Dialog *d)
{
    int event, error;
    int radius = (int)fminf(roundf(d->theme.radius), fminf(d->width, d->height) / 2);
    if (!radius || !XShapeQueryExtension(h->display, &event, &error))
        return;
    XRectangle *rows = malloc((2 * (size_t)radius + 1) * sizeof(*rows));
    if (!rows)
        return;
    int count = 0;
    for (int y = 0; y < radius; ++y) {
        double distance = radius - y - .5;
        int inset = (int)floor(radius - sqrt(radius * radius - distance * distance));
        rows[count++] = (XRectangle){inset, y, d->width - 2 * inset, 1};
        rows[count++] = (XRectangle){inset, d->height - 1 - y, d->width - 2 * inset, 1};
    }
    if (d->height > 2 * radius)
        rows[count++] = (XRectangle){0, radius, d->width, d->height - 2 * radius};
    XShapeCombineRectangles(h->display, h->window, ShapeBounding,
                            0, 0, rows, count, ShapeSet, Unsorted);
    free(rows);
}

static unsigned long color_mask(unsigned char value, unsigned long mask)
{
    if (!mask)
        return 0;
    unsigned shift = (unsigned)__builtin_ctzl(mask);
    unsigned long scale = mask >> shift;
    return ((value * scale + 127) / 255 << shift) & mask;
}

static void copy_frame(Host *h, Dialog *d)
{
    unsigned width, height;
    const unsigned char *pixels = cui_software_pixels(d->renderer, &width, &height);
    XImage *image = h->image;
    if (image->bits_per_pixel == 32 && image->byte_order == LSBFirst &&
        image->red_mask == 0xff0000 && image->green_mask == 0xff00 && image->blue_mask == 0xff) {
        for (unsigned y = 0; y < height; ++y) {
            unsigned char *dst = (unsigned char *)image->data + y * image->bytes_per_line;
            for (unsigned x = 0; x < width; ++x, pixels += 4, dst += 4) {
                dst[0] = pixels[2];
                dst[1] = pixels[1];
                dst[2] = pixels[0];
                dst[3] = 0;
            }
        }
    } else {
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x, pixels += 4) {
                unsigned long pixel = color_mask(pixels[0], image->red_mask) |
                    color_mask(pixels[1], image->green_mask) | color_mask(pixels[2], image->blue_mask);
                XPutPixel(image, (int)x, (int)y, pixel);
            }
    }
    XPutImage(h->display, h->window, h->gc, h->image, 0, 0, 0, 0, width, height);
    XFlush(h->display);
}

static bool open_window(Host *h, Dialog *d, Area area)
{
    int screen = DefaultScreen(h->display);
    Visual *visual = DefaultVisual(h->display, screen);
    int depth = DefaultDepth(h->display, screen);
    XSetWindowAttributes attrs = {
        .override_redirect = True, .save_under = True,
        .event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
            PointerMotionMask | StructureNotifyMask | FocusChangeMask | LeaveWindowMask,
    };
    h->window = XCreateWindow(h->display, h->root,
        area.x + (area.width - d->width) / 2, area.y + (area.height - d->height) / 2,
        (unsigned)d->width, (unsigned)d->height, 0, depth, InputOutput, visual,
        CWOverrideRedirect | CWSaveUnder | CWEventMask, &attrs);
    if (!h->window)
        return false;
    XClassHint hint = {.res_name = "pinpass", .res_class = "Pinpass"};
    XSetClassHint(h->display, h->window, &hint);
    const char *title = dialog_title(d->prompt);
    XStoreName(h->display, h->window, title);
    XChangeProperty(h->display, h->window, XInternAtom(h->display, "_NET_WM_NAME", False),
                    XInternAtom(h->display, "UTF8_STRING", False), 8, PropModeReplace,
                    (const unsigned char *)title, (int)strlen(title));
    if (d->prompt->parent)
        XSetTransientForHint(h->display, h->window, d->prompt->parent);
    h->gc = XCreateGC(h->display, h->window, 0, NULL);
    h->image = XCreateImage(h->display, visual, (unsigned)depth, ZPixmap, 0, NULL,
                            (unsigned)d->width, (unsigned)d->height, 32, 0);
    if (!(h->gc && h->image))
        return false;
    h->image->data = calloc((size_t)h->image->bytes_per_line, (size_t)d->height);
    if (!h->image->data)
        return false;
    shape(h, d);
    XMapRaised(h->display, h->window);
    if (d->cfg->grab || d->prompt->force_grab) {
        for (int i = 0; i < 12; ++i) {
            int status = XGrabKeyboard(h->display, h->window, False, GrabModeAsync,
                                       GrabModeAsync, CurrentTime);
            if (status == GrabSuccess) {
                h->grabbed = true;
                break;
            }
            if (status != AlreadyGrabbed && status != GrabNotViewable)
                break;
            struct timespec wait = {.tv_nsec = 10000000};
            nanosleep(&wait, NULL);
        }
        if (!h->grabbed)
            return false;
    }
    XSetInputFocus(h->display, h->window, RevertToParent, CurrentTime);
    XFlush(h->display);
    return true;
}

static void close_host(Host *h)
{
    if (h->compose) {
        xkb_compose_state_reset(h->compose);
        xkb_compose_state_unref(h->compose);
    }
    xkb_compose_table_unref(h->table);
    xkb_context_unref(h->keys);
    if (!h->display)
        return;
    Window focus;
    int revert;
    if (h->window) {
        XGetInputFocus(h->display, &focus, &revert);
        if (focus == h->window)
            XSetInputFocus(h->display, h->previous_focus, h->previous_revert, CurrentTime);
    }
    if (h->grabbed)
        XUngrabKeyboard(h->display, CurrentTime);
    if (h->image)
        XDestroyImage(h->image);
    if (h->gc)
        XFreeGC(h->display, h->gc);
    if (h->window)
        XDestroyWindow(h->display, h->window);
    XCloseDisplay(h->display);
}

static void open_compose(Host *h)
{
    h->keys = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!h->keys)
        return;
    const char *locale = setlocale(LC_CTYPE, NULL);
    h->table = xkb_compose_table_new_from_locale(h->keys, locale, XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (h->table)
        h->compose = xkb_compose_state_new(h->table, XKB_COMPOSE_STATE_NO_FLAGS);
}

static void reset_compose(Host *h)
{
    if (h->compose)
        xkb_compose_state_reset(h->compose);
}

static void insert_symbol(Host *h, Dialog *d, KeySym sym)
{
    char *dest = (char *)d->secret->scratch;
    if (h->compose) {
        xkb_compose_state_feed(h->compose, (xkb_keysym_t)sym);
        switch (xkb_compose_state_get_status(h->compose)) {
        case XKB_COMPOSE_COMPOSING:
            return;
        case XKB_COMPOSE_COMPOSED: {
            int added = xkb_compose_state_get_utf8(h->compose, NULL, 0);
            if (added > 0 && (size_t)added <= dialog_insert_capacity(d)) {
                xkb_compose_state_get_utf8(h->compose, dest, (size_t)added + 1);
                dialog_insert(d, (size_t)added);
                explicit_bzero(dest, (size_t)added + 1);
            }
            xkb_compose_state_reset(h->compose);
            return;
        }
        case XKB_COMPOSE_CANCELLED:
            xkb_compose_state_reset(h->compose);
            return;
        case XKB_COMPOSE_NOTHING:
            break;
        }
    }
    uint32_t code = xkb_keysym_to_utf32((xkb_keysym_t)sym);
    if (code < 32 || (code >= 127 && code < 160))
        return;
    int added = xkb_keysym_to_utf8((xkb_keysym_t)sym, dest, SECRET_CAP);
    if (added > 0) {
        dialog_insert(d, (size_t)added - 1);
        explicit_bzero(dest, (size_t)added);
    }
}

typedef struct {
    Window window;
    Atom selection, target, property;
} ClipboardRequest;

static Bool clipboard_event(Display *display, XEvent *event, XPointer data)
{
    (void)display;
    const ClipboardRequest *request = (const ClipboardRequest *)data;
    if (event->type == SelectionNotify)
        return event->xselection.requestor == request->window &&
               event->xselection.selection == request->selection &&
               event->xselection.target == request->target;
    return event->type == PropertyNotify && event->xproperty.window == request->window &&
           event->xproperty.atom == request->property && event->xproperty.state == PropertyNewValue;
}

static bool paste_text(unsigned char *text, size_t *length, size_t capacity, bool latin1)
{
    size_t extra = 0;
    for (size_t i = 0; i < *length; ++i) {
        unsigned char byte = text[i];
        if (byte < 32 || byte == 127 || (latin1 && byte > 127 && byte < 160) ||
            (!latin1 && byte == 0xc2 && i + 1 < *length && text[i + 1] < 0xa0))
            return false;
        extra += latin1 && byte >= 0xa0;
    }
    if (!latin1)
        return cui_edit_valid_utf8((cui_str){(const char *)text, *length});
    if (extra > capacity - *length)
        return false;
    for (size_t from = *length, to = *length + extra; extra && from;) {
        unsigned char byte = text[--from];
        text[--to] = byte < 0xa0 ? byte : 0x80 | (byte & 0x3f);
        if (byte >= 0xa0)
            text[--to] = 0xc0 | (byte >> 6);
    }
    *length += extra;
    return true;
}

static bool paste_clipboard(Host *h, Dialog *d, Time time)
{
    Display *display = h->display;
    char *names[] = {"CLIPBOARD", "UTF8_STRING", "_PINPASS_PASTE", "INCR"};
    Atom atoms[4];
    if (!XInternAtoms(display, names, 4, False, atoms))
        return false;
    XSetWindowAttributes attrs = {.event_mask = PropertyChangeMask};
    /* Each request has its own window, so a late owner cannot write to a later paste. */
    ClipboardRequest request = {
        .window = XCreateWindow(display, h->window, 0, 0, 1, 1, 0, 0, InputOnly,
                                CopyFromParent, CWEventMask, &attrs),
        .selection = atoms[0], .target = atoms[1], .property = atoms[2],
    };
    if (!request.window)
        return false;
    XConvertSelection(display, request.selection, request.target, request.property, request.window, time);

    size_t used = 0, capacity = dialog_insert_capacity(d);
    unsigned char *dest = d->secret->scratch;
    double deadline = now() + .25;
    bool incremental = false, complete = false;
    /* Leave normal input queued so typing or Enter immediately after Ctrl+V stays ordered. */
    for (double remaining; (remaining = deadline - now()) > 0;) {
        XEvent event;
        if (!XCheckIfEvent(display, &event, clipboard_event, (XPointer)&request)) {
            struct pollfd fd = {.fd = ConnectionNumber(display), .events = POLLIN};
            int ready = poll(&fd, 1, (int)ceil(remaining * 1000));
            if ((ready > 0 && (fd.revents & POLLIN)) || (ready < 0 && errno == EINTR))
                continue;
            break;
        }
        bool initial = event.type == SelectionNotify;
        if (initial && event.xselection.property == None && request.target != XA_STRING) {
            request.target = XA_STRING;
            XConvertSelection(display, request.selection, request.target, request.property, request.window, time);
            continue;
        }
        if (initial && event.xselection.property != request.property)
            break;
        if (!initial && !incremental)
            continue;

        Atom type;
        int format;
        unsigned long count, unread;
        unsigned char *data = NULL;
        long words = (long)(capacity - used + 3) / 4;
        int status = XGetWindowProperty(display, request.window, request.property, 0, words ? words : 1,
                                        True, AnyPropertyType, &type, &format, &count, &unread, &data);
        if (status != Success)
            break;
        bool header = initial && type == atoms[3] && format == 32 && !unread &&
                      (count == 0 || (count == 1 && *(const unsigned long *)data <= capacity));
        bool chunk = type == request.target && format == 8 && !unread && count <= capacity - used;
        if (chunk && count) {
            memcpy(dest + used, data, count);
            used += count;
        }
        if (data) {
            explicit_bzero(data, count * (format == 32 ? sizeof(long) : (size_t)format / 8));
            XFree(data);
        }
        if (header)
            incremental = true;
        else if (!chunk || initial || !count) {
            complete = chunk;
            break;
        }
    }
    XDestroyWindow(display, request.window);
    bool pasted = complete && used && paste_text(dest, &used, capacity, request.target == XA_STRING) &&
                  dialog_insert(d, used);
    explicit_bzero(dest, used);
    return pasted;
}

static bool field_motion(KeySym sym, bool control, FieldMotion *motion)
{
    switch (sym) {
    case XK_Left: case XK_KP_Left: *motion = control ? WORD_LEFT : CHAR_LEFT; return true;
    case XK_Right: case XK_KP_Right: *motion = control ? WORD_RIGHT : CHAR_RIGHT; return true;
    case XK_Home: case XK_KP_Home: *motion = FIELD_START; return true;
    case XK_End: case XK_KP_End: *motion = FIELD_END; return true;
    default: return false;
    }
}

static void field_keypress(Host *h, Dialog *d, const XKeyEvent *key, KeySym sym)
{
    bool control = (key->state & ControlMask) != 0;
    bool shift = (key->state & ShiftMask) != 0;
    FieldMotion motion;
    if (control && (sym == XK_a || sym == XK_A)) {
        reset_compose(h);
        dialog_select_all(d);
    } else if (field_motion(sym, control, &motion)) {
        reset_compose(h);
        dialog_move(d, motion, shift);
    } else if ((control && (sym == XK_v || sym == XK_V)) ||
               (shift && (sym == XK_Insert || sym == XK_KP_Insert))) {
        reset_compose(h);
        if (paste_clipboard(h, d, key->time))
            d->caret_since = now();
    } else if (control && (sym == XK_u || sym == XK_U)) {
        reset_compose(h);
        dialog_clear(d);
    } else if (sym == XK_BackSpace || (!shift && (sym == XK_Delete || sym == XK_KP_Delete))) {
        reset_compose(h);
        if (sym == XK_BackSpace)
            dialog_delete(d, control ? WORD_LEFT : CHAR_LEFT);
        else
            dialog_delete(d, control ? WORD_RIGHT : CHAR_RIGHT);
    } else if (!(key->state & (ControlMask | Mod4Mask))) {
        insert_symbol(h, d, sym);
    }
}

static bool keypress(Host *h, Dialog *d, const XKeyEvent *key, Result *result)
{
    KeySym sym = NoSymbol;
    unsigned consumed;
    XkbLookupKeySym(h->display, key->keycode, key->state, &consumed, &sym);
    d->caps = (key->state & LockMask) != 0;
    if (sym == XK_Escape) {
        *result = d->prompt->mode == MESSAGE ? ACCEPT : CANCEL;
        return true;
    }
    if (sym == XK_Tab || sym == XK_ISO_Left_Tab) {
        reset_compose(h);
        dialog_tab(d, (key->state & ShiftMask) || sym == XK_ISO_Left_Tab);
    } else if (sym == XK_Prior || sym == XK_Next) {
        d->scroll.y = fmaxf(0, d->scroll.y + d->detail_height * (sym == XK_Prior ? -.9f : .9f));
    } else if (sym == XK_Return || sym == XK_KP_Enter || (d->focus >= CANCEL_BUTTON && sym == XK_space)) {
        if (h->compose && xkb_compose_state_get_status(h->compose) == XKB_COMPOSE_COMPOSING) {
            xkb_compose_state_reset(h->compose);
            return false;
        }
        return dialog_activate(d, d->focus, result);
    } else if (d->secret && d->focus < CANCEL_BUTTON) {
        field_keypress(h, d, key, sym);
    }
    if (sym == XK_Caps_Lock)
        d->caps = !d->caps;
    return false;
}

static void pointer_event(Dialog *d, const XEvent *event)
{
    cui_event e = {0};
    if (event->type == MotionNotify) {
        e.type = CUI_EVENT_POINTER_MOVE;
        e.x = event->xmotion.x;
        e.y = event->xmotion.y;
    } else if (event->type == LeaveNotify) {
        e.type = CUI_EVENT_POINTER_LEAVE;
    } else {
        e.x = event->xbutton.x;
        e.y = event->xbutton.y;
        if (event->xbutton.button == Button1)
            e.type = event->type == ButtonPress ? CUI_EVENT_POINTER_DOWN : CUI_EVENT_POINTER_UP;
        else if (event->type == ButtonPress &&
                 (event->xbutton.button == Button4 || event->xbutton.button == Button5)) {
            e.type = CUI_EVENT_SCROLL;
            e.dy = event->xbutton.button == Button4 ? -1 : 1;
        } else
            return;
    }
    cui_queue_event(d->cui, e);
}

static bool usable_focus(const Host *h)
{
    if (h->grabbed)
        return true;
    Window focus;
    int revert;
    XGetInputFocus(h->display, &focus, &revert);
    return focus == h->window;
}

static Result event_loop(Host *h, Dialog *d, int peer, int timeout)
{
    d->caret_since = now();
    double expires = d->caret_since + timeout;
    Result result = UNAVAILABLE;
    for (;;) {
        double current = now();
        if (timeout && current >= expires)
            return TIMEOUT;
        if (dialog_draw(d, current, &result))
            return result;
        copy_frame(h, d);
        while (!XPending(h->display)) {
            current = now();
            double remaining = timeout ? expires - current : INFINITY;
            if (remaining <= 0)
                return TIMEOUT;
            if (d->caret_deadline)
                remaining = fmin(remaining, d->caret_deadline - current);
            if (remaining <= 0)
                break;
            struct pollfd fds[] = {
                {.fd = ConnectionNumber(h->display), .events = POLLIN},
                {.fd = peer, .events = 0},
            };
            int wait = isfinite(remaining) ? (int)ceil(remaining * 1000) : -1;
            int count = poll(fds, 2, wait);
            if (count < 0 && errno == EINTR)
                continue;
            if (count == 0)
                break;
            if (count < 0 || (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)))
                return DISCONNECTED;
            if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL))
                return UNAVAILABLE;
        }
        if (!XPending(h->display))
            continue;
        XEvent event;
        XNextEvent(h->display, &event);
        if (event.type == KeyPress && !event.xany.send_event && usable_focus(h)) {
            d->caret_since = now();
            expires = d->caret_since + timeout;
            if (keypress(h, d, &event.xkey, &result))
                return result;
        } else if (event.type == DestroyNotify) {
            h->window = 0;
            return CANCEL;
        } else if (event.type == UnmapNotify || (event.type == FocusOut && !usable_focus(h))) {
            return CANCEL;
        } else if (!event.xany.send_event &&
                   (event.type == ButtonPress || event.type == ButtonRelease ||
                    event.type == MotionNotify || event.type == LeaveNotify)) {
            if (event.type == ButtonPress)
                expires = now() + timeout;
            pointer_event(d, &event);
        } else if (event.type == MappingNotify) {
            XRefreshKeyboardMapping(&event.xmapping);
        }
    }
}

Result prompt_show(const Prompt *p, Secret *secret, const char *path, int peer)
{
    Host h = {.display = XOpenDisplay(*p->display ? p->display : NULL)};
    if (!h.display)
        return UNAVAILABLE;
    int (*old_errors)(Display *, XErrorEvent *) = XSetErrorHandler(tolerate_x_error);
    h.root = DefaultRootWindow(h.display);
    XGetInputFocus(h.display, &h.previous_focus, &h.previous_revert);
    Config cfg;
    Result result = UNAVAILABLE;
    Dialog d = {0};
    if (config_load(&cfg, XResourceManagerString(h.display), path, false)) {
        Area area = monitor(&h, cfg.monitor, p->parent);
        float scale = (float)(session_dpi(h.display, cfg.xft_dpi) / BASE_DPI);
        if (dialog_open(&d, &cfg, p, secret, scale, area.width - 24, area.height - 24)) {
            if (secret) {
                open_compose(&h);
                unsigned indicators;
                if (XkbGetIndicatorState(h.display, XkbUseCoreKbd, &indicators) == Success)
                    d.caps = (indicators & 1) != 0;
            }
            if (open_window(&h, &d, area))
                result = event_loop(&h, &d, peer, p->timeout >= 0 ? p->timeout : cfg.timeout);
        }
    }
    close_host(&h);
    XSetErrorHandler(old_errors);
    dialog_close(&d);
    return result;
}

int prompt_diagnostics(const char *display_name, const char *path, bool graphical)
{
    Display *display = XOpenDisplay(*display_name ? display_name : NULL);
    Config config;
    bool valid = config_load(&config, display ? XResourceManagerString(display) : NULL, path, true);
    double dpi = BASE_DPI;
    if (display) {
        int (*old_errors)(Display *, XErrorEvent *) = XSetErrorHandler(tolerate_x_error);
        dpi = session_dpi(display, config.xft_dpi);
        XCloseDisplay(display);
        XSetErrorHandler(old_errors);
    }
    char normal_path[4096];
    if (!path && config_path(normal_path, sizeof(normal_path)))
        path = normal_path;
    char text[TEXT_CAP];
    snprintf(text, sizeof(text), "X11 %s\nSession DPI %.6g (%.6g%%)\nConfig %s\n%.400s\n"
             "Font %.120s · %.120s\nKeyboard grab %s",
             display ? "available" : "unavailable", dpi, dpi * 100 / BASE_DPI, valid ? "valid" : "invalid",
             path ? path : "using defaults", config.font, config.mono_font,
             config.grab ? "enabled" : "disabled");
    if (graphical && display) {
        Prompt p = {.mode = MESSAGE, .title = "Pinpass diagnostics"};
        strcpy(p.display, display_name);
        strcpy(p.description, text);
        if (prompt_show(&p, NULL, path, -1) == UNAVAILABLE)
            return 1;
    } else
        puts(text);
    return valid && display ? 0 : 1;
}
