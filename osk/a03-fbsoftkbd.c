/* A03 Core: экранная клавиатура на fbdev + evdev multitouch -> uinput (tty). */
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/tiocl.h>
#include <linux/uinput.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define ROWS 5
#define ROWH 112
#define BOTTOM 56          /* скруглённые углы */
#define SIDE 8

struct key { const char *cap; int code, w, sh; };   /* sh: слать вместе с Shift */
#define K(c,code) {c,KEY_##code,2,0}
#define S(c,code) {c,KEY_##code,2,1}
#define W(c,code,w) {c,KEY_##code,w,0}
#define PAGE -1
static const struct key pages[2][ROWS][12] = {
{
 {K("1",1),K("2",2),K("3",3),K("4",4),K("5",5),K("6",6),K("7",7),K("8",8),K("9",9),K("0",0)},
 {K("q",Q),K("w",W),K("e",E),K("r",R),K("t",T),K("y",Y),K("u",U),K("i",I),K("o",O),K("p",P)},
 {K("a",A),K("s",S),K("d",D),K("f",F),K("g",G),K("h",H),K("j",J),K("k",K),K("l",L),W("<-",BACKSPACE,3)},
 {W("Shf",LEFTSHIFT,3),K("z",Z),K("x",X),K("c",C),K("v",V),K("b",B),K("n",N),K("m",M),K(".",DOT),W("Ent",ENTER,3)},
 {{"?#",PAGE,3,0},W("Ctl",LEFTCTRL,3),K("-",MINUS),K("/",SLASH),S("|",BACKSLASH),W("space",SPACE,5),W("Tab",TAB,3)},
},{
 {S("!",1),S("@",2),S("#",3),S("$",4),S("%",5),S("^",6),S("&",7),S("*",8),S("(",9),S(")",0)},
 {K("-",MINUS),S("_",MINUS),K("=",EQUAL),S("+",EQUAL),K("[",LEFTBRACE),K("]",RIGHTBRACE),S("{",LEFTBRACE),S("}",RIGHTBRACE),S("|",BACKSLASH),K("\\",BACKSLASH)},
 {K(";",SEMICOLON),S(":",SEMICOLON),K("'",APOSTROPHE),S("\"",APOSTROPHE),K("`",GRAVE),S("~",GRAVE),S("<",COMMA),S(">",DOT),S("?",SLASH),W("<-",BACKSPACE,3)},
 {W("Esc",ESC,3),K(",",COMMA),K(".",DOT),K("/",SLASH),W("Left",LEFT,3),W("Up",UP,3),W("Down",DOWN,3),W("Right",RIGHT,3),W("Ent",ENTER,3)},
 {{"abc",PAGE,3,0},W("Ctl",LEFTCTRL,3),W("Alt",LEFTALT,3),W("space",SPACE,8),W("Tab",TAB,3)},
}};
static int page;
#define ROW(r) pages[page][r]
static uint8_t *fb; static int W_, H_, stride, bpp, ui = -1, shift, ctrl, alt;
static uint8_t font[256*32*4]; static int fw = 8, fh = 16;

static void rect(int x, int y, int w, int h, uint32_t c) {
    for (int j = y < 0 ? 0 : y; j < y+h && j < H_; j++)
        for (int i = x < 0 ? 0 : x; i < x+w && i < W_; i++)
            memcpy(fb + j*stride + i*bpp, &c, bpp);   /* XRGB8888 или RGB888 */
}
static void text(int x, int y, const char *s) {
    for (; *s; s++, x += fw*2)
        for (int j = 0; j < fh; j++)
            for (int i = 0; i < fw; i++)
                if (font[(unsigned char)*s * 32 * ((fw+7)/8) + j*((fw+7)/8) + i/8] & (0x80 >> (i%8)))
                    rect(x+2*i, y+2*j, 2, 2, 0xffffff);
}
static int rowwidth(int r) { int u = 0; for (int i = 0; i < 12 && ROW(r)[i].cap; i++) u += ROW(r)[i].w; return u; }
static int top(void) { return H_ - BOTTOM - ROWS*ROWH; }

static void draw(void) {
    rect(0, top(), W_, ROWS*ROWH + BOTTOM, 0x000000);
    for (int r = 0; r < ROWS; r++) {
        int u = 0, total = rowwidth(r), span = W_ - 2*SIDE;
        for (int i = 0; i < 12 && ROW(r)[i].cap; i++) {
            const struct key *k = &ROW(r)[i];
            int x = SIDE + u*span/total, x2 = SIDE + (u + k->w)*span/total, y = top() + r*ROWH;
            int on = (k->code == KEY_LEFTSHIFT && shift) || (k->code == KEY_LEFTCTRL && ctrl) || (k->code == KEY_LEFTALT && alt);
            char up[2] = { k->cap[0], 0 };
            if (up[0] >= 'a' && up[0] <= 'z') up[0] -= 32;
            const char *cap = shift && !k->cap[1] ? up : k->cap;
            rect(x+2, y+2, x2-x-4, ROWH-4, on ? 0x3060c0 : 0x303030);
            text((x + x2 - (int)strlen(cap)*fw*2)/2, y + (ROWH-fh*2)/2, cap);
            u += k->w;
        }
    }
}
static void emit(int type, int code, int val) {
    struct input_event e = { .type = type, .code = code, .value = val };
    if (write(ui, &e, sizeof e) != sizeof e) perror("uinput");
}
static void key(int code, int val) { emit(EV_KEY, code, val); emit(EV_SYN, SYN_REPORT, 0); }

static void tap(int px, int py) {
    if (py < top() || py >= top() + ROWS*ROWH) return;
    int r = (py - top()) / ROWH, u = 0, total = rowwidth(r), span = W_ - 2*SIDE;
    for (int i = 0; i < 12 && ROW(r)[i].cap; i++) {
        const struct key *k = &ROW(r)[i];
        u += k->w;
        if (px >= SIDE + u*span/total && u < total) continue;
        if (k->code == PAGE) page = !page;
        else if (k->code == KEY_LEFTSHIFT) shift = !shift;
        else if (k->code == KEY_LEFTCTRL) ctrl = !ctrl;
        else if (k->code == KEY_LEFTALT) alt = !alt;
        else {
            if (ctrl) key(KEY_LEFTCTRL, 1);
            if (alt) key(KEY_LEFTALT, 1);
            if (shift || k->sh) key(KEY_LEFTSHIFT, 1);
            key(k->code, 1); key(k->code, 0);
            if (shift || k->sh) key(KEY_LEFTSHIFT, 0);
            if (alt) key(KEY_LEFTALT, 0);
            if (ctrl) key(KEY_LEFTCTRL, 0);
            shift = ctrl = alt = 0;
        }
        draw(); return;
    }
}
static int screen_off;
static void toggle_screen(void) {
    int fd = open("/dev/tty1", O_RDWR | O_NOCTTY);
    char cmd = (screen_off = !screen_off) ? TIOCL_BLANKSCREEN : TIOCL_UNBLANKSCREEN;
    if (screen_off) rect(0, 0, W_, H_, 0);
    if (fd >= 0) { ioctl(fd, TIOCLINUX, &cmd); close(fd); }
    if (!screen_off) draw();
}
static void diag(void) { if (system("a03-diag >/dev/tty1 2>&1 &")) perror("a03-diag"); }

/* Кнопки: питание и громкость (два разных GPIO-контроллера, два gpio-keys). */
static int open_keys(struct pollfd *p, int max) {
    int n = 0;
    for (int i = 0; i < 32 && n < max; i++) {
        char path[32]; snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned char bits[KEY_MAX/8 + 1] = {0}; char name[64] = "";
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits);
        ioctl(fd, EVIOCGNAME(sizeof name - 1), name);
#define HAS(k) (bits[(k)/8] & (1 << ((k)%8)))
        if (strcmp(name, "a03-softkbd") && (HAS(KEY_POWER) || HAS(KEY_VOLUMEUP) || HAS(KEY_VOLUMEDOWN))) {
            ioctl(fd, EVIOCGRAB, 1);   /* иначе любая кнопка сама будит консоль */
            fprintf(stderr, "keys: %s %s\n", path, name);
            p[n++] = (struct pollfd){ fd, POLLIN, 0 };
        } else close(fd);
    }
    return n;
}
static void handle_keys(int fd) {
    static int up, down, combo;
    struct input_event e;
    while (read(fd, &e, sizeof e) == sizeof e) {
        if (e.type != EV_KEY || e.value == 2) continue;
        int con = open("/dev/tty1", O_WRONLY | O_NOCTTY);   /* видно, что кнопка дошла */
        if (con >= 0) { dprintf(con, "[key %d %s]\r\n", e.code, e.value ? "down" : "up"); close(con); }
        if (e.code == KEY_POWER && e.value) toggle_screen();
        if (e.code == KEY_VOLUMEUP) up = e.value;
        if (e.code == KEY_VOLUMEDOWN) down = e.value;
        if (up && down && !combo) { combo = 1; diag(); }
        if (!e.value && !combo && !screen_off && (e.code == KEY_VOLUMEUP || e.code == KEY_VOLUMEDOWN)) {
            int code = e.code == KEY_VOLUMEUP ? KEY_UP : KEY_DOWN;
            key(code, 1); key(code, 0);
        }
        if (!up && !down) combo = 0;
    }
}
static int open_touch(struct input_absinfo *ax, struct input_absinfo *ay) {
    for (int n = 0; n < 32; n++) {
        char p[32]; snprintf(p, sizeof p, "/dev/input/event%d", n);
        int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (!ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), ax) && !ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), ay)
            && ax->maximum > ax->minimum && ay->maximum > ay->minimum) { fprintf(stderr, "touch: %s\n", p); return fd; }
        close(fd);
    }
    return -1;
}
static void load_font(void) {
    int fd = open("/dev/tty1", O_RDWR | O_NOCTTY);
    struct console_font_op { unsigned op, flags, width, height, charcount; unsigned char *data; } op =
        { .op = 1 /* KD_FONT_OP_GET */, .width = 32, .height = 32, .charcount = 256, .data = font };
    if (fd >= 0 && !ioctl(fd, 0x4B72 /* KDFONTOP */, &op)) { fw = op.width; fh = op.height; }
    else { fprintf(stderr, "не смог взять шрифт консоли\n"); exit(1); }
    close(fd);
}
/* Сжимаем консоль, чтобы текст не уезжал под клавиатуру. */
static void shrink_console(void) {
    int fd = open("/dev/tty1", O_RDWR | O_NOCTTY);
    struct winsize w = { .ws_row = top()/fh, .ws_col = W_/fw };
    if (fd >= 0) { ioctl(fd, TIOCSWINSZ, &w); close(fd); }
}

int main(void) {
    int f = open("/dev/fb0", O_RDWR);
    struct fb_var_screeninfo v; struct fb_fix_screeninfo fi;
    if (f < 0 || ioctl(f, FBIOGET_VSCREENINFO, &v) || ioctl(f, FBIOGET_FSCREENINFO, &fi)) { perror("fb0"); return 1; }
    W_ = v.xres; H_ = v.yres; stride = fi.line_length; bpp = v.bits_per_pixel/8;
    if (bpp < 3) { fprintf(stderr, "нужен 24/32 bpp\n"); return 1; }
    fb = mmap(0, fi.smem_len, PROT_READ|PROT_WRITE, MAP_SHARED, f, 0);
    if (fb == MAP_FAILED) { perror("mmap"); return 1; }
    load_font();

    ui = open("/dev/uinput", O_WRONLY);
    if (ui < 0) { perror("/dev/uinput (нужен CONFIG_INPUT_UINPUT)"); return 1; }
    ioctl(ui, UI_SET_EVBIT, EV_KEY);
    for (int i = 1; i < 128; i++) ioctl(ui, UI_SET_KEYBIT, i);
    struct uinput_setup s = { .id = { .bustype = BUS_VIRTUAL }, .name = "a03-softkbd" };
    if (ioctl(ui, UI_DEV_SETUP, &s) || ioctl(ui, UI_DEV_CREATE)) { perror("uinput create"); return 1; }

    struct input_absinfo ax, ay; int t = -1;
    struct pollfd p[6] = {0}; int nk = 0;
    for (int i = 0; i < 10 && ((t = open_touch(&ax, &ay)) < 0 || !nk); i++) {
        if (!nk) nk = open_keys(p + 1, 5);
        if (t >= 0) close(t);
        sleep(1);
    }
    t = open_touch(&ax, &ay);
    if (!nk) nk = open_keys(p + 1, 5);
    if (t < 0) fprintf(stderr, "тач не найден, работают только кнопки\n");
    p[0] = (struct pollfd){ t, POLLIN, 0 };   /* fd -1 poll пропускает */
    shrink_console(); draw();

    int slot = 0, x[10] = {0}, y[10] = {0}, down[10] = {0}, fresh[10] = {0};
    for (;;) {
        int ready = poll(p, 1 + nk, 700);
        if (ready == 0) { if (!screen_off) { shrink_console(); draw(); } continue; }
        for (int i = 1; i <= nk; i++) if (p[i].revents & POLLIN) handle_keys(p[i].fd);
        if (p[0].revents & (POLLERR | POLLHUP)) return 1;
        if (!(p[0].revents & POLLIN)) continue;
        struct input_event e;
        while (read(t, &e, sizeof e) == sizeof e) {
            if (e.type == EV_ABS && e.code == ABS_MT_SLOT) slot = e.value < 10 ? e.value : 9;
            else if (e.type == EV_ABS && e.code == ABS_MT_TRACKING_ID) { down[slot] = e.value >= 0; fresh[slot] = down[slot]; }
            else if (e.type == EV_ABS && e.code == ABS_MT_POSITION_X) x[slot] = e.value;
            else if (e.type == EV_ABS && e.code == ABS_MT_POSITION_Y) y[slot] = e.value;
            else if (e.type == EV_SYN && e.code == SYN_REPORT)
                for (int i = 0; i < 10; i++) if (fresh[i]) {
                    int px = (long)(x[i] - ax.minimum) * (W_-1) / (ax.maximum - ax.minimum);
                    int py = (long)(y[i] - ay.minimum) * (H_-1) / (ay.maximum - ay.minimum);
                    fprintf(stderr, "tap raw=%d,%d screen=%d,%d\n", x[i], y[i], px, py);
                    fresh[i] = 0; if (screen_off) continue; tap(px, py);
                    rect(px-5, py-5, 11, 11, 0xff0000);   /* видно, куда пришло касание */
                }
        }
    }
}
