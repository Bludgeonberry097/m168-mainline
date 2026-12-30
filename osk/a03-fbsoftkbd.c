/* A03 Core: экранная клавиатура на fbdev + evdev multitouch -> uinput (tty). */
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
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
#define ROWH 96
#define BOTTOM 56          /* скруглённые углы */
#define SIDE 8

struct key { const char *cap, *shift; int code, w; };
#define K(c,s,code) {c,s,KEY_##code,2}
#define W(c,code,w) {c,c,KEY_##code,w}
static const struct key rows[ROWS][14] = {
 {W("Esc",ESC,2),K("1","!",1),K("2","@",2),K("3","#",3),K("4","$",4),K("5","%",5),K("6","^",6),K("7","&",7),K("8","*",8),K("9","(",9),K("0",")",0),K("-","_",MINUS),K("=","+",EQUAL)},
 {W("Tab",TAB,2),K("q","Q",Q),K("w","W",W),K("e","E",E),K("r","R",R),K("t","T",T),K("y","Y",Y),K("u","U",U),K("i","I",I),K("o","O",O),K("p","P",P),K("[","{",LEFTBRACE),K("]","}",RIGHTBRACE)},
 {W("Ctl",LEFTCTRL,3),K("a","A",A),K("s","S",S),K("d","D",D),K("f","F",F),K("g","G",G),K("h","H",H),K("j","J",J),K("k","K",K),K("l","L",L),K(";",":",SEMICOLON),K("'","\"",APOSTROPHE),W("Ent",ENTER,3)},
 {W("Shf",LEFTSHIFT,3),K("z","Z",Z),K("x","X",X),K("c","C",C),K("v","V",V),K("b","B",B),K("n","N",N),K("m","M",M),K(",","<",COMMA),K(".",">",DOT),K("/","?",SLASH),W("Bksp",BACKSPACE,3)},
 {K("`","~",GRAVE),K("\\","|",BACKSLASH),W("Alt",LEFTALT,3),W("space",SPACE,8),W("<",LEFT,2),W("v",DOWN,2),W("^",UP,2),W(">",RIGHT,2)},
};

static uint8_t *fb; static int W_, H_, stride, bpp, ui = -1, shift, ctrl, alt;
static uint8_t font[256*32*4]; static int fw = 8, fh = 16;

static void rect(int x, int y, int w, int h, uint32_t c) {
    for (int j = y < 0 ? 0 : y; j < y+h && j < H_; j++)
        for (int i = x < 0 ? 0 : x; i < x+w && i < W_; i++)
            memcpy(fb + j*stride + i*bpp, &c, bpp);   /* XRGB8888 или RGB888 */
}
static void text(int x, int y, const char *s) {
    for (; *s; s++, x += fw)
        for (int j = 0; j < fh; j++)
            for (int i = 0; i < fw; i++)
                if (font[(unsigned char)*s * 32 * ((fw+7)/8) + j*((fw+7)/8) + i/8] & (0x80 >> (i%8)))
                    rect(x+i, y+j, 1, 1, 0xffffff);
}
static int rowwidth(int r) { int u = 0; for (int i = 0; i < 14 && rows[r][i].cap; i++) u += rows[r][i].w; return u; }
static int top(void) { return H_ - BOTTOM - ROWS*ROWH; }

static void draw(void) {
    rect(0, top(), W_, ROWS*ROWH + BOTTOM, 0x000000);
    for (int r = 0; r < ROWS; r++) {
        int u = 0, total = rowwidth(r), span = W_ - 2*SIDE;
        for (int i = 0; i < 14 && rows[r][i].cap; i++) {
            const struct key *k = &rows[r][i];
            int x = SIDE + u*span/total, x2 = SIDE + (u + k->w)*span/total, y = top() + r*ROWH;
            int on = (k->code == KEY_LEFTSHIFT && shift) || (k->code == KEY_LEFTCTRL && ctrl) || (k->code == KEY_LEFTALT && alt);
            const char *cap = shift ? k->shift : k->cap;
            rect(x+2, y+2, x2-x-4, ROWH-4, on ? 0x3060c0 : 0x303030);
            text((x + x2 - (int)strlen(cap)*fw)/2, y + (ROWH-fh)/2, cap);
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
    for (int i = 0; i < 14 && rows[r][i].cap; i++) {
        const struct key *k = &rows[r][i];
        u += k->w;
        if (px >= SIDE + u*span/total && u < total) continue;
        if (k->code == KEY_LEFTSHIFT) shift = !shift;
        else if (k->code == KEY_LEFTCTRL) ctrl = !ctrl;
        else if (k->code == KEY_LEFTALT) alt = !alt;
        else {
            if (ctrl) key(KEY_LEFTCTRL, 1);
            if (alt) key(KEY_LEFTALT, 1);
            if (shift) key(KEY_LEFTSHIFT, 1);
            key(k->code, 1); key(k->code, 0);
            if (shift) key(KEY_LEFTSHIFT, 0);
            if (alt) key(KEY_LEFTALT, 0);
            if (ctrl) key(KEY_LEFTCTRL, 0);
            shift = ctrl = alt = 0;
        }
        draw(); return;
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
    for (int i = 0; i < 60 && (t = open_touch(&ax, &ay)) < 0; i++) sleep(1);
    if (t < 0) { fprintf(stderr, "тач не найден\n"); return 1; }
    shrink_console(); draw();

    int slot = 0, x[10] = {0}, y[10] = {0}, down[10] = {0}, fresh[10] = {0};
    for (;;) {
        struct pollfd p = { t, POLLIN, 0 };
        if (poll(&p, 1, 700) == 0) { shrink_console(); draw(); continue; } /* восстановить после clear */
        if (p.revents & (POLLERR | POLLHUP)) return 1;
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
                    fresh[i] = 0; tap(px, py);
                    rect(px-5, py-5, 11, 11, 0xff0000);   /* видно, куда пришло касание */
                }
        }
    }
}
