#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>
#include <X11/keysym.h>
#include <math.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DZ_ZOOM_MIN      1.0
#define DZ_ZOOM_MAX      16.0
#define DZ_ZOOM_FACTOR   1.2
#define DZ_ANIM_RATE     0.35
#define DZ_FRAME_NS      16666666L
#define DZ_BOX_MAX       32
#define DZ_KEY_MAX       16

#define DZ_ACTION_NONE   0
#define DZ_ACTION_IN     1
#define DZ_ACTION_OUT    2
#define DZ_ACTION_RESET  3

struct dz_box {
    int x0;
    int y0;
    int x1;
    int y1;
};

struct dz_boxlist {
    struct dz_box box[DZ_BOX_MAX];
    int           num;
};

struct dz_win {
    Window            id;
    int               x;
    int               y;
    int               width;
    int               height;
    int               border;
    int               depth;
    bool              input_only;
    bool              viewable;
    bool              alpha;
    bool              damaged;
    Visual           *visual;
    Pixmap            pixmap;
    Picture           picture;
    Damage            damage;
    XserverRegion     shape;
};

struct dz_cursor {
    Picture       picture;
    int           width;
    int           height;
    int           xhot;
    int           yhot;
    unsigned long serial;
};

static Display          *g_dpy;
static int               g_screen;
static Window            g_root;
static int               g_width;
static int               g_height;
static int               g_depth;
static Visual           *g_visual;
static XRenderPictFormat *g_format;
static XRenderPictFormat *g_argb_format;

static int               g_damage_event;
static int               g_damage_error;
static int               g_fixes_event;
static int               g_fixes_error;
static int               g_shape_event;
static int               g_shape_error;

static Pixmap            g_back_pixmap;
static Picture           g_back_dst;
static Picture           g_back_src;
static Pixmap            g_bg_pixmap;
static Picture           g_bg_picture;
static GC                g_gc;
static Window            g_overlay;
static Picture           g_overlay_picture;
static XserverRegion     g_scratch_region;

static struct dz_win   **g_wins;
static int               g_num_wins;
static int               g_cap_wins;

static struct dz_boxlist g_real_damage;
static struct dz_boxlist g_screen_damage;
static struct dz_box     g_cursor_box;
static struct dz_cursor  g_cursor;

static bool              g_active;
static double            g_zoom   = 1.0;
static double            g_target = 1.0;
static double            g_view_x;
static double            g_view_y;
static int               g_pointer_x;
static int               g_pointer_y;
static double            g_factor = DZ_ZOOM_FACTOR;
static double            g_max    = DZ_ZOOM_MAX;
static const char       *g_filter = FilterBilinear;

static KeyCode           g_keys_in[DZ_KEY_MAX];
static KeyCode           g_keys_out[DZ_KEY_MAX];
static KeyCode           g_keys_reset[DZ_KEY_MAX];
static int               g_num_in;
static int               g_num_out;
static int               g_num_reset;
static unsigned int      g_super_mask = Mod4Mask;
static unsigned int      g_numlock_mask;

static int ignore_error(Display *dpy, XErrorEvent *ev) {
    (void)dpy;
    (void)ev;
    return 0;
}

static long now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000000L + ts.tv_nsec;
}

static void boxlist_add(struct dz_boxlist *list, int x0, int y0, int x1, int y1) {
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > g_width) {
        x1 = g_width;
    }
    if (y1 > g_height) {
        y1 = g_height;
    }
    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    for (int i = 0; i < list->num; i++) {
        struct dz_box *b = &list->box[i];
        if (b->x0 <= x0 && b->y0 <= y0 && b->x1 >= x1 && b->y1 >= y1) {
            return;
        }
    }

    if (DZ_BOX_MAX == list->num) {
        struct dz_box *all = &list->box[0];
        for (int i = 1; i < list->num; i++) {
            struct dz_box *b = &list->box[i];
            all->x0          = b->x0 < all->x0 ? b->x0 : all->x0;
            all->y0          = b->y0 < all->y0 ? b->y0 : all->y0;
            all->x1          = b->x1 > all->x1 ? b->x1 : all->x1;
            all->y1          = b->y1 > all->y1 ? b->y1 : all->y1;
        }
        list->num = 1;
    }

    list->box[list->num++] = (struct dz_box){x0, y0, x1, y1};
}

static void damage_all_screen(void) {
    g_screen_damage.num = 0;
    boxlist_add(&g_screen_damage, 0, 0, g_width, g_height);
}

static void damage_real(int x, int y, int width, int height) {
    boxlist_add(&g_real_damage, x, y, x + width, y + height);
}

static void damage_win(struct dz_win *w) {
    damage_real(w->x, w->y, w->width + 2 * w->border, w->height + 2 * w->border);
}

static void real_to_screen(int x0, int y0, int x1, int y1) {
    int sx0 = (int)floor((x0 - g_view_x) * g_zoom) - 1;
    int sy0 = (int)floor((y0 - g_view_y) * g_zoom) - 1;
    int sx1 = (int)ceil((x1 - g_view_x) * g_zoom) + 1;
    int sy1 = (int)ceil((y1 - g_view_y) * g_zoom) + 1;
    boxlist_add(&g_screen_damage, sx0, sy0, sx1, sy1);
}

static struct dz_win *find_win(Window id, int *index) {
    for (int i = 0; i < g_num_wins; i++) {
        if (id == g_wins[i]->id) {
            if (NULL != index) {
                *index = i;
            }
            return g_wins[i];
        }
    }

    return NULL;
}

static void release_contents(struct dz_win *w) {
    if (None != w->picture) {
        XRenderFreePicture(g_dpy, w->picture);
        w->picture = None;
    }
    if (None != w->pixmap) {
        XFreePixmap(g_dpy, w->pixmap);
        w->pixmap = None;
    }
}

static void release_win(struct dz_win *w) {
    release_contents(w);
    if (None != w->damage) {
        XDamageDestroy(g_dpy, w->damage);
        w->damage = None;
    }
    if (None != w->shape) {
        XFixesDestroyRegion(g_dpy, w->shape);
        w->shape = None;
    }
}

static void update_shape(struct dz_win *w) {
    int          bounding;
    int          clip;
    int          xb, yb, xc, yc;
    unsigned int wb, hb, wc, hc;

    if (None != w->shape) {
        XFixesDestroyRegion(g_dpy, w->shape);
        w->shape = None;
    }

    if (0 == XShapeQueryExtents(g_dpy, w->id, &bounding, &xb, &yb, &wb, &hb, &clip, &xc, &yc, &wc, &hc)) {
        return;
    }

    if (bounding) {
        w->shape = XFixesCreateRegionFromWindow(g_dpy, w->id, WindowRegionBounding);
    }
}

static void acquire_contents(struct dz_win *w) {
    XRenderPictFormat       *format;
    XRenderPictureAttributes pa;

    release_contents(w);
    w->pixmap = XCompositeNameWindowPixmap(g_dpy, w->id);
    if (None == w->pixmap) {
        return;
    }

    format = XRenderFindVisualFormat(g_dpy, w->visual);
    if (NULL == format) {
        format = g_format;
    }

    w->alpha            = PictTypeDirect == format->type && 0 != format->direct.alphaMask;
    pa.subwindow_mode   = IncludeInferiors;
    w->picture          = XRenderCreatePicture(g_dpy, w->pixmap, format, CPSubwindowMode, &pa);
}

static void map_win(struct dz_win *w) {
    if (w->input_only || w->id == g_overlay) {
        return;
    }

    w->viewable = true;
    acquire_contents(w);
    if (None == w->damage) {
        w->damage = XDamageCreate(g_dpy, w->id, XDamageReportBoundingBox);
    }
    update_shape(w);
    w->damaged = false;
    damage_win(w);
}

static void unmap_win(struct dz_win *w) {
    if (!w->viewable) {
        return;
    }

    damage_win(w);
    w->viewable = false;
    release_win(w);
}

static void insert_win(struct dz_win *w, int index) {
    if (g_num_wins == g_cap_wins) {
        g_cap_wins = 0 == g_cap_wins ? 64 : 2 * g_cap_wins;
        g_wins     = realloc(g_wins, g_cap_wins * sizeof(*g_wins));
    }

    memmove(&g_wins[index + 1], &g_wins[index], (g_num_wins - index) * sizeof(*g_wins));
    g_wins[index] = w;
    g_num_wins++;
}

static void remove_win_at(int index) {
    memmove(&g_wins[index], &g_wins[index + 1], (g_num_wins - index - 1) * sizeof(*g_wins));
    g_num_wins--;
}

static void add_win(Window id) {
    XWindowAttributes attr;
    struct dz_win    *w;

    if (id == g_overlay || NULL != find_win(id, NULL)) {
        return;
    }

    if (0 == XGetWindowAttributes(g_dpy, id, &attr)) {
        return;
    }

    w             = calloc(1, sizeof(*w));
    w->id         = id;
    w->x          = attr.x;
    w->y          = attr.y;
    w->width      = attr.width;
    w->height     = attr.height;
    w->border     = attr.border_width;
    w->depth      = attr.depth;
    w->visual     = attr.visual;
    w->input_only = InputOnly == attr.class;

    insert_win(w, g_num_wins);
    if (!w->input_only) {
        XShapeSelectInput(g_dpy, id, ShapeNotifyMask);
    }
    if (IsViewable == attr.map_state) {
        map_win(w);
    }
}

static void destroy_win(Window id) {
    int            index = 0;
    struct dz_win *w = find_win(id, &index);

    if (NULL == w) {
        return;
    }

    unmap_win(w);
    release_win(w);
    remove_win_at(index);
    free(w);
}

static void restack_win(struct dz_win *w, Window above) {
    int index  = 0;
    int target = 0;

    find_win(w->id, &index);
    remove_win_at(index);

    if (None != above) {
        int sibling;
        if (NULL != find_win(above, &sibling)) {
            target = sibling + 1;
        } else {
            target = g_num_wins;
        }
    }

    insert_win(w, target);
}

static void configure_win(XConfigureEvent *ev) {
    struct dz_win *w = find_win(ev->window, NULL);
    bool           resized;

    if (NULL == w) {
        return;
    }

    if (w->viewable) {
        damage_win(w);
    }

    resized   = w->width != ev->width || w->height != ev->height || w->border != ev->border_width;
    w->x      = ev->x;
    w->y      = ev->y;
    w->width  = ev->width;
    w->height = ev->height;
    w->border = ev->border_width;
    restack_win(w, ev->above);

    if (w->viewable) {
        if (resized) {
            acquire_contents(w);
            update_shape(w);
        }
        damage_win(w);
    }
}

static void circulate_win(XCirculateEvent *ev) {
    struct dz_win *w = find_win(ev->window, NULL);
    int            index = 0;

    if (NULL == w) {
        return;
    }

    find_win(w->id, &index);
    remove_win_at(index);
    insert_win(w, PlaceOnTop == ev->place ? g_num_wins : 0);
    if (w->viewable) {
        damage_win(w);
    }
}

static void free_all_wins(void) {
    for (int i = 0; i < g_num_wins; i++) {
        release_win(g_wins[i]);
        free(g_wins[i]);
    }
    g_num_wins = 0;
}

static void load_cursor(void) {
    XFixesCursorImage *image = XFixesGetCursorImage(g_dpy);
    XImage            *ximage;
    Pixmap             pixmap;
    GC                 gc;
    uint32_t          *data;
    int                count;

    if (NULL == image) {
        return;
    }

    if (None != g_cursor.picture) {
        XRenderFreePicture(g_dpy, g_cursor.picture);
        g_cursor.picture = None;
    }

    count = image->width * image->height;
    data  = malloc(count * sizeof(uint32_t));
    for (int i = 0; i < count; i++) {
        data[i] = (uint32_t)image->pixels[i];
    }

    ximage = XCreateImage(g_dpy, NULL, 32, ZPixmap, 0, (char *)data, image->width, image->height, 32, 0);
    pixmap = XCreatePixmap(g_dpy, g_root, image->width, image->height, 32);
    gc     = XCreateGC(g_dpy, pixmap, 0, NULL);
    XPutImage(g_dpy, pixmap, gc, ximage, 0, 0, 0, 0, image->width, image->height);
    XFreeGC(g_dpy, gc);
    XDestroyImage(ximage);

    g_cursor.picture = XRenderCreatePicture(g_dpy, pixmap, g_argb_format, 0, NULL);
    XFreePixmap(g_dpy, pixmap);
    XRenderSetPictureFilter(g_dpy, g_cursor.picture, g_filter, NULL, 0);

    g_cursor.width  = image->width;
    g_cursor.height = image->height;
    g_cursor.xhot   = image->xhot;
    g_cursor.yhot   = image->yhot;
    g_cursor.serial = image->cursor_serial;
    XFree(image);
}

static void set_scale(Picture picture, double scale, double dx, double dy) {
    XTransform t = {{
        {XDoubleToFixed(1.0 / scale), 0, XDoubleToFixed(dx)},
        {0, XDoubleToFixed(1.0 / scale), XDoubleToFixed(dy)},
        {0, 0, XDoubleToFixed(1.0)},
    }};

    XRenderSetPictureTransform(g_dpy, picture, &t);
}

static void cursor_box(struct dz_box *box) {
    double x = (g_pointer_x - g_view_x - g_cursor.xhot) * g_zoom;
    double y = (g_pointer_y - g_view_y - g_cursor.yhot) * g_zoom;

    box->x0 = (int)floor(x);
    box->y0 = (int)floor(y);
    box->x1 = (int)ceil(x + g_cursor.width * g_zoom) + 1;
    box->y1 = (int)ceil(y + g_cursor.height * g_zoom) + 1;
}

static void damage_cursor(void) {
    boxlist_add(&g_screen_damage, g_cursor_box.x0, g_cursor_box.y0, g_cursor_box.x1, g_cursor_box.y1);
    cursor_box(&g_cursor_box);
    boxlist_add(&g_screen_damage, g_cursor_box.x0, g_cursor_box.y0, g_cursor_box.x1, g_cursor_box.y1);
}

static void paint_back(void) {
    XRectangle    rects[DZ_BOX_MAX];
    XserverRegion region;
    int           x0 = g_width, y0 = g_height, x1 = 0, y1 = 0;

    for (int i = 0; i < g_num_wins; i++) {
        struct dz_win *w = g_wins[i];
        if (w->viewable && w->damaged) {
            XDamageSubtract(g_dpy, w->damage, None, None);
            w->damaged = false;
        }
    }

    for (int i = 0; i < g_real_damage.num; i++) {
        struct dz_box *b = &g_real_damage.box[i];
        rects[i]         = (XRectangle){b->x0, b->y0, b->x1 - b->x0, b->y1 - b->y0};
        x0               = b->x0 < x0 ? b->x0 : x0;
        y0               = b->y0 < y0 ? b->y0 : y0;
        x1               = b->x1 > x1 ? b->x1 : x1;
        y1               = b->y1 > y1 ? b->y1 : y1;
        real_to_screen(b->x0, b->y0, b->x1, b->y1);
    }

    region = XFixesCreateRegion(g_dpy, rects, g_real_damage.num);
    XFixesSetPictureClipRegion(g_dpy, g_back_dst, 0, 0, region);
    XRenderComposite(g_dpy, PictOpSrc, g_bg_picture, None, g_back_dst, x0, y0, 0, 0, x0, y0, x1 - x0, y1 - y0);

    for (int i = 0; i < g_num_wins; i++) {
        struct dz_win *w      = g_wins[i];
        int            width  = w->width + 2 * w->border;
        int            height = w->height + 2 * w->border;

        if (!w->viewable || None == w->picture) {
            continue;
        }
        if (w->x >= x1 || w->y >= y1 || w->x + width <= x0 || w->y + height <= y0) {
            continue;
        }

        if (None != w->shape) {
            XFixesCopyRegion(g_dpy, g_scratch_region, w->shape);
            XFixesTranslateRegion(g_dpy, g_scratch_region, w->x + w->border, w->y + w->border);
            XFixesIntersectRegion(g_dpy, g_scratch_region, g_scratch_region, region);
            XFixesSetPictureClipRegion(g_dpy, g_back_dst, 0, 0, g_scratch_region);
        }

        XRenderComposite(g_dpy, w->alpha ? PictOpOver : PictOpSrc, w->picture, None, g_back_dst, 0, 0, 0, 0, w->x,
                         w->y, width, height);

        if (None != w->shape) {
            XFixesSetPictureClipRegion(g_dpy, g_back_dst, 0, 0, region);
        }
    }

    XFixesDestroyRegion(g_dpy, region);
    g_real_damage.num = 0;
}

static void paint_screen(void) {
    XRectangle rects[DZ_BOX_MAX];
    int        x0 = g_width, y0 = g_height, x1 = 0, y1 = 0;

    for (int i = 0; i < g_screen_damage.num; i++) {
        struct dz_box *b = &g_screen_damage.box[i];
        rects[i]         = (XRectangle){b->x0, b->y0, b->x1 - b->x0, b->y1 - b->y0};
        x0               = b->x0 < x0 ? b->x0 : x0;
        y0               = b->y0 < y0 ? b->y0 : y0;
        x1               = b->x1 > x1 ? b->x1 : x1;
        y1               = b->y1 > y1 ? b->y1 : y1;
    }

    XRenderSetPictureClipRectangles(g_dpy, g_overlay_picture, 0, 0, rects, g_screen_damage.num);
    set_scale(g_back_src, g_zoom, g_view_x, g_view_y);
    XRenderComposite(g_dpy, PictOpSrc, g_back_src, None, g_overlay_picture, x0, y0, 0, 0, x0, y0, x1 - x0, y1 - y0);

    if (None != g_cursor.picture) {
        set_scale(g_cursor.picture, g_zoom, 0, 0);
        XRenderComposite(g_dpy, PictOpOver, g_cursor.picture, None, g_overlay_picture, 0, 0, 0, 0,
                         g_cursor_box.x0, g_cursor_box.y0, g_cursor_box.x1 - g_cursor_box.x0,
                         g_cursor_box.y1 - g_cursor_box.y0);
    }

    g_screen_damage.num = 0;
}

static void paint(void) {
    if (0 != g_real_damage.num) {
        paint_back();
    }
    if (0 != g_screen_damage.num) {
        paint_screen();
    }
}

static void select_root(bool active) {
    long mask = active ? SubstructureNotifyMask : NoEventMask;
    XSelectInput(g_dpy, g_root, mask);
}

static void activate(void) {
    XserverRegion            empty;
    XRenderPictureAttributes pa;
    Window                   root_ret, parent_ret;
    Window                  *children;
    unsigned int             num_children;

    XGrabServer(g_dpy);
    XFixesHideCursor(g_dpy, g_root);
    XCompositeRedirectSubwindows(g_dpy, g_root, CompositeRedirectManual);
    select_root(true);
    XClearArea(g_dpy, g_root, 0, 0, 0, 0, False);
    XCopyArea(g_dpy, g_root, g_bg_pixmap, g_gc, 0, 0, g_width, g_height, 0, 0);

    if (0 != XQueryTree(g_dpy, g_root, &root_ret, &parent_ret, &children, &num_children)) {
        for (unsigned int i = 0; i < num_children; i++) {
            add_win(children[i]);
        }
        XFree(children);
    }

    g_overlay = XCompositeGetOverlayWindow(g_dpy, g_root);
    empty     = XFixesCreateRegion(g_dpy, NULL, 0);
    XFixesSetWindowShapeRegion(g_dpy, g_overlay, ShapeInput, 0, 0, empty);
    XFixesDestroyRegion(g_dpy, empty);

    pa.subwindow_mode   = IncludeInferiors;
    g_overlay_picture   = XRenderCreatePicture(g_dpy, g_overlay, g_format, CPSubwindowMode, &pa);
    g_active            = true;

    load_cursor();
    cursor_box(&g_cursor_box);
    g_real_damage.num = 0;
    damage_real(0, 0, g_width, g_height);
    damage_all_screen();
    paint();
    XUngrabServer(g_dpy);
    XFlush(g_dpy);
}

static void deactivate(void) {
    free_all_wins();
    select_root(false);
    XCompositeUnredirectSubwindows(g_dpy, g_root, CompositeRedirectManual);
    XRenderFreePicture(g_dpy, g_overlay_picture);
    XCompositeReleaseOverlayWindow(g_dpy, g_root);
    XFixesShowCursor(g_dpy, g_root);
    g_overlay_picture   = None;
    g_overlay           = None;
    g_active            = false;
    g_real_damage.num   = 0;
    g_screen_damage.num = 0;
    XFlush(g_dpy);
}

static void clamp_view(void) {
    double view_w = g_width / g_zoom;
    double view_h = g_height / g_zoom;

    if (g_pointer_x < g_view_x) {
        g_view_x = g_pointer_x;
    }
    if (g_pointer_x + 1 > g_view_x + view_w) {
        g_view_x = g_pointer_x + 1 - view_w;
    }
    if (g_pointer_y < g_view_y) {
        g_view_y = g_pointer_y;
    }
    if (g_pointer_y + 1 > g_view_y + view_h) {
        g_view_y = g_pointer_y + 1 - view_h;
    }

    g_view_x = g_view_x < 0 ? 0 : g_view_x;
    g_view_y = g_view_y < 0 ? 0 : g_view_y;
    g_view_x = g_view_x > g_width - view_w ? g_width - view_w : g_view_x;
    g_view_y = g_view_y > g_height - view_h ? g_height - view_h : g_view_y;
}

static void query_pointer(void) {
    Window       root_ret, child_ret;
    int          win_x, win_y;
    unsigned int mask;

    XQueryPointer(g_dpy, g_root, &root_ret, &child_ret, &g_pointer_x, &g_pointer_y, &win_x, &win_y, &mask);
}

static void tick(void) {
    double old_zoom   = g_zoom;
    double old_view_x = g_view_x;
    double old_view_y = g_view_y;
    int    old_px     = g_pointer_x;
    int    old_py     = g_pointer_y;

    query_pointer();

    if (g_zoom != g_target) {
        double ratio = g_target / g_zoom;
        if (fabs(log(ratio)) < 0.01) {
            g_zoom = g_target;
        } else {
            g_zoom *= pow(ratio, DZ_ANIM_RATE);
        }

        double sx = (g_pointer_x - g_view_x) * old_zoom;
        double sy = (g_pointer_y - g_view_y) * old_zoom;
        g_view_x  = g_pointer_x - sx / g_zoom;
        g_view_y  = g_pointer_y - sy / g_zoom;
    }

    if (DZ_ZOOM_MIN == g_zoom && DZ_ZOOM_MIN == g_target) {
        deactivate();
        g_view_x = 0;
        g_view_y = 0;
        return;
    }

    clamp_view();

    if (g_zoom != old_zoom || g_view_x != old_view_x || g_view_y != old_view_y) {
        cursor_box(&g_cursor_box);
        damage_all_screen();
    } else if (g_pointer_x != old_px || g_pointer_y != old_py) {
        damage_cursor();
    }

    paint();
    XFlush(g_dpy);
}

static void zoom_action(int action) {
    switch (action) {
    case DZ_ACTION_IN:
        g_target *= g_factor;
        break;
    case DZ_ACTION_OUT:
        g_target /= g_factor;
        break;
    case DZ_ACTION_RESET:
        g_target = DZ_ZOOM_MIN;
        break;
    default:
        return;
    }

    if (g_target > g_max) {
        g_target = g_max;
    }
    if (g_target < DZ_ZOOM_MIN + 0.01) {
        g_target = DZ_ZOOM_MIN;
    }

    if (!g_active && g_target > DZ_ZOOM_MIN) {
        query_pointer();
        activate();
    }
}

static bool key_in(KeyCode code, KeyCode *keys, int num) {
    for (int i = 0; i < num; i++) {
        if (code == keys[i]) {
            return true;
        }
    }

    return false;
}

static void handle_key(XKeyEvent *ev) {
    fprintf(stderr, "key %u state %x\n", ev->keycode, ev->state);
    if (key_in(ev->keycode, g_keys_in, g_num_in)) {
        zoom_action(DZ_ACTION_IN);
    } else if (key_in(ev->keycode, g_keys_out, g_num_out)) {
        zoom_action(DZ_ACTION_OUT);
    } else if (key_in(ev->keycode, g_keys_reset, g_num_reset)) {
        zoom_action(DZ_ACTION_RESET);
    }
}

static void handle_event(XEvent *ev) {
    struct dz_win *w;

    if (KeyPress == ev->type) {
        handle_key(&ev->xkey);
        return;
    }

    if (!g_active) {
        return;
    }

    if (g_damage_event + XDamageNotify == ev->type) {
        XDamageNotifyEvent *de = (XDamageNotifyEvent *)ev;
        w                      = find_win(de->drawable, NULL);
        if (NULL != w && w->viewable) {
            damage_real(w->x + w->border + de->area.x, w->y + w->border + de->area.y, de->area.width,
                        de->area.height);
            w->damaged = true;
        }
        return;
    }

    if (g_fixes_event + XFixesCursorNotify == ev->type) {
        load_cursor();
        damage_cursor();
        return;
    }

    if (g_shape_event + ShapeNotify == ev->type) {
        XShapeEvent *se = (XShapeEvent *)ev;
        w               = find_win(se->window, NULL);
        if (NULL != w && w->viewable && ShapeBounding == se->kind) {
            damage_win(w);
            update_shape(w);
            damage_win(w);
        }
        return;
    }

    switch (ev->type) {
    case CreateNotify:
        if (g_root == ev->xcreatewindow.parent) {
            add_win(ev->xcreatewindow.window);
        }
        break;
    case DestroyNotify:
        destroy_win(ev->xdestroywindow.window);
        break;
    case MapNotify:
        w = find_win(ev->xmap.window, NULL);
        if (NULL != w) {
            map_win(w);
        }
        break;
    case UnmapNotify:
        w = find_win(ev->xunmap.window, NULL);
        if (NULL != w) {
            unmap_win(w);
        }
        break;
    case ReparentNotify:
        if (g_root == ev->xreparent.parent) {
            add_win(ev->xreparent.window);
        } else {
            destroy_win(ev->xreparent.window);
        }
        break;
    case ConfigureNotify:
        configure_win(&ev->xconfigure);
        break;
    case CirculateNotify:
        circulate_win(&ev->xcirculate);
        break;
    default:
        break;
    }
}

static int collect_keys(KeyCode *keys, const KeySym *syms, int num_syms) {
    int num = 0;

    for (int i = 0; i < num_syms; i++) {
        KeyCode code = XKeysymToKeycode(g_dpy, syms[i]);
        if (0 != code && !key_in(code, keys, num) && num < DZ_KEY_MAX) {
            keys[num++] = code;
        }
    }

    return num;
}

static unsigned int modifier_mask(KeySym sym) {
    XModifierKeymap *map  = XGetModifierMapping(g_dpy);
    KeyCode          code = XKeysymToKeycode(g_dpy, sym);
    unsigned int     mask = 0;

    if (0 != code) {
        for (int mod = 0; mod < 8; mod++) {
            for (int k = 0; k < map->max_keypermod; k++) {
                if (code == map->modifiermap[mod * map->max_keypermod + k]) {
                    mask = 1u << mod;
                }
            }
        }
    }

    XFreeModifiermap(map);
    return mask;
}

static void grab_keys(KeyCode *keys, int num) {
    unsigned int extra[] = {0, ShiftMask};
    unsigned int locks[] = {0, LockMask, g_numlock_mask, LockMask | g_numlock_mask};

    for (int i = 0; i < num; i++) {
        for (size_t e = 0; e < sizeof(extra) / sizeof(*extra); e++) {
            for (size_t l = 0; l < sizeof(locks) / sizeof(*locks); l++) {
                XGrabKey(g_dpy, keys[i], g_super_mask | extra[e] | locks[l], g_root, True, GrabModeAsync,
                         GrabModeAsync);
            }
        }
    }
}

static void setup_keys(void) {
    static const KeySym in[]    = {XK_equal, XK_plus, XK_KP_Add};
    static const KeySym out[]   = {XK_minus, XK_KP_Subtract};
    static const KeySym reset[] = {XK_0, XK_KP_0};
    unsigned int        mask;

    mask = modifier_mask(XK_Super_L);
    if (0 == mask) {
        mask = modifier_mask(XK_Super_R);
    }
    if (0 != mask) {
        g_super_mask = mask;
    }
    g_numlock_mask = modifier_mask(XK_Num_Lock);

    g_num_in    = collect_keys(g_keys_in, in, sizeof(in) / sizeof(*in));
    g_num_out   = collect_keys(g_keys_out, out, sizeof(out) / sizeof(*out));
    g_num_reset = collect_keys(g_keys_reset, reset, sizeof(reset) / sizeof(*reset));

    fprintf(stderr, "super %x numlock %x in %d out %d reset %d\n", g_super_mask, g_numlock_mask, g_num_in, g_num_out, g_num_reset);
    grab_keys(g_keys_in, g_num_in);
    grab_keys(g_keys_out, g_num_out);
    grab_keys(g_keys_reset, g_num_reset);
}

static void setup_buffers(void) {
    XRenderPictureAttributes pa;

    g_back_pixmap = XCreatePixmap(g_dpy, g_root, g_width, g_height, g_depth);
    g_bg_pixmap   = XCreatePixmap(g_dpy, g_root, g_width, g_height, g_depth);
    g_gc          = XCreateGC(g_dpy, g_root, 0, NULL);

    g_back_dst   = XRenderCreatePicture(g_dpy, g_back_pixmap, g_format, 0, NULL);
    pa.repeat    = RepeatPad;
    g_back_src   = XRenderCreatePicture(g_dpy, g_back_pixmap, g_format, CPRepeat, &pa);
    g_bg_picture = XRenderCreatePicture(g_dpy, g_bg_pixmap, g_format, 0, NULL);
    XRenderSetPictureFilter(g_dpy, g_back_src, g_filter, NULL, 0);

    g_scratch_region = XFixesCreateRegion(g_dpy, NULL, 0);
}

static void usage(const char *name) {
    fprintf(stderr, "usage: %s [-n] [-f factor] [-m max]\n", name);
    fprintf(stderr, "  -n         use nearest neighbor scaling\n");
    fprintf(stderr, "  -f factor  zoom step factor (default %.1f)\n", DZ_ZOOM_FACTOR);
    fprintf(stderr, "  -m max     maximum zoom level (default %.0f)\n", DZ_ZOOM_MAX);
}

static bool check_extensions(void) {
    int major, minor, event, error;

    if (!XCompositeQueryExtension(g_dpy, &event, &error)) {
        fprintf(stderr, "deskzoom: Composite extension missing\n");
        return false;
    }
    major = 0;
    minor = 2;
    XCompositeQueryVersion(g_dpy, &major, &minor);
    if (0 == major && minor < 2) {
        fprintf(stderr, "deskzoom: Composite 0.2 or newer required\n");
        return false;
    }

    if (!XDamageQueryExtension(g_dpy, &g_damage_event, &g_damage_error)) {
        fprintf(stderr, "deskzoom: Damage extension missing\n");
        return false;
    }

    if (!XFixesQueryExtension(g_dpy, &g_fixes_event, &g_fixes_error)) {
        fprintf(stderr, "deskzoom: XFixes extension missing\n");
        return false;
    }
    major = 4;
    minor = 0;
    XFixesQueryVersion(g_dpy, &major, &minor);
    if (major < 2) {
        fprintf(stderr, "deskzoom: XFixes 2.0 or newer required\n");
        return false;
    }

    if (!XRenderQueryExtension(g_dpy, &event, &error)) {
        fprintf(stderr, "deskzoom: Render extension missing\n");
        return false;
    }

    if (!XShapeQueryExtension(g_dpy, &g_shape_event, &g_shape_error)) {
        fprintf(stderr, "deskzoom: Shape extension missing\n");
        return false;
    }

    return true;
}

int main(int argc, char **argv) {
    int opt;

    while (-1 != (opt = getopt(argc, argv, "nf:m:h"))) {
        switch (opt) {
        case 'n':
            g_filter = FilterNearest;
            break;
        case 'f':
            g_factor = atof(optarg);
            break;
        case 'm':
            g_max = atof(optarg);
            break;
        default:
            usage(argv[0]);
            return 1;
        }
    }

    if (g_factor <= 1.0 || g_max <= DZ_ZOOM_MIN) {
        usage(argv[0]);
        return 1;
    }

    g_dpy = XOpenDisplay(NULL);
    if (NULL == g_dpy) {
        fprintf(stderr, "deskzoom: unable to open display\n");
        return 1;
    }

    if (!check_extensions()) {
        return 1;
    }

    XSetErrorHandler(ignore_error);

    g_screen      = DefaultScreen(g_dpy);
    g_root        = RootWindow(g_dpy, g_screen);
    g_width       = DisplayWidth(g_dpy, g_screen);
    g_height      = DisplayHeight(g_dpy, g_screen);
    g_depth       = DefaultDepth(g_dpy, g_screen);
    g_visual      = DefaultVisual(g_dpy, g_screen);
    g_format      = XRenderFindVisualFormat(g_dpy, g_visual);
    g_argb_format = XRenderFindStandardFormat(g_dpy, PictStandardARGB32);

    setup_buffers();
    setup_keys();
    XFixesSelectCursorInput(g_dpy, g_root, XFixesDisplayCursorNotifyMask);
    XFlush(g_dpy);

    struct pollfd pfd       = {.fd = ConnectionNumber(g_dpy), .events = POLLIN};
    long          next_tick = now_ns();

    for (;;) {
        while (XPending(g_dpy)) {
            XEvent ev;
            XNextEvent(g_dpy, &ev);
            handle_event(&ev);
        }

        int timeout = -1;
        if (g_active) {
            long now = now_ns();
            if (now >= next_tick) {
                tick();
                next_tick = now + DZ_FRAME_NS;
                continue;
            }
            timeout = (int)((next_tick - now) / 1000000L) + 1;
        }

        poll(&pfd, 1, timeout);
    }
}
