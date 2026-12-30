#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/types.h>
#include <unistd.h>

#define CONSOLE "/dev/tty1"
#define FBDEV "/dev/fb0"
#define UINPUT "/dev/uinput"

#define A03_BITS_PER_LONG (8U * sizeof(unsigned long))
#define A03_BITS_TO_LONGS(n) (((n) + A03_BITS_PER_LONG - 1U) / A03_BITS_PER_LONG)

static bool a03_test_bit(unsigned int bit, const unsigned long *map)
{
    return (map[bit / A03_BITS_PER_LONG] & (1UL << (bit % A03_BITS_PER_LONG))) != 0;
}
#define ROWS 5
enum { ACT_KEY, ACT_SHIFT, ACT_BACKSPACE, ACT_SPACE, ACT_ENTER, ACT_SYMBOLS };
struct key { const char *label, *shift_label; unsigned short code; float width; int action; bool force_shift; };
#define K(l,c) {l,NULL,c,1.0f,ACT_KEY,false}
#define D(l,s,c) {l,s,c,1.0f,ACT_KEY,false}
#define S(l,c,w,a) {l,NULL,c,w,a,false}
#define Y(l,c) {l,NULL,c,1.0f,ACT_KEY,true}

static struct key digits[] = {
    D("1","!",KEY_1),D("2","@",KEY_2),D("3","#",KEY_3),D("4","$",KEY_4),D("5","%",KEY_5),
    D("6","^",KEY_6),D("7","&",KEY_7),D("8","*",KEY_8),D("9","(",KEY_9),D("0",")",KEY_0)
};
static struct key letters1[] = {
    K("q",KEY_Q),K("w",KEY_W),K("e",KEY_E),K("r",KEY_R),K("t",KEY_T),
    K("y",KEY_Y),K("u",KEY_U),K("i",KEY_I),K("o",KEY_O),K("p",KEY_P)
};
static struct key letters2[] = {
    K("a",KEY_A),K("s",KEY_S),K("d",KEY_D),K("f",KEY_F),K("g",KEY_G),
    K("h",KEY_H),K("j",KEY_J),K("k",KEY_K),K("l",KEY_L)
};
static struct key letters3[] = {
    S("SH",0,1.5f,ACT_SHIFT),K("z",KEY_Z),K("x",KEY_X),K("c",KEY_C),
    K("v",KEY_V),K("b",KEY_B),K("n",KEY_N),K("m",KEY_M),S("BKSP",KEY_BACKSPACE,1.5f,ACT_BACKSPACE)
};
static struct key actions[] = {
    S("?123",0,2.0f,ACT_SYMBOLS),S(",",KEY_COMMA,1.0f,ACT_KEY),
    S("SPACE",KEY_SPACE,4.0f,ACT_SPACE),S(".",KEY_DOT,1.0f,ACT_KEY),
    S("ENTER",KEY_ENTER,2.0f,ACT_ENTER)
};
static struct key symbols1[] = {
    Y("@",KEY_2),Y("#",KEY_3),Y("$",KEY_4),Y("%",KEY_5),Y("&",KEY_7),
    K("-",KEY_MINUS),Y("+",KEY_EQUAL),Y("(",KEY_9),Y(")",KEY_0),K("/",KEY_SLASH)
};
static struct key symbols2[] = {
    Y("*",KEY_8),Y("\"",KEY_APOSTROPHE),K("'",KEY_APOSTROPHE),Y(":",KEY_SEMICOLON),
    K(";",KEY_SEMICOLON),Y("!",KEY_1),Y("?",KEY_SLASH),K("=",KEY_EQUAL),Y("_",KEY_MINUS)
};

static int tty_fd=-1, uinput_fd=-1, fb_width=720, fb_height=1600, tty_rows=50, tty_cols=45;
static volatile sig_atomic_t running=1;
static bool shifted, symbols;

static void stop_running(int signo) { (void)signo; running=0; }

static int emit(unsigned short type, unsigned short code, int value)
{
    struct input_event ev;
    memset(&ev,0,sizeof(ev));
    ev.type=type; ev.code=code; ev.value=value;
    return write(uinput_fd,&ev,sizeof(ev))==(ssize_t)sizeof(ev)?0:-1;
}

static int keypress(unsigned short code, bool shift)
{
    if (shift && emit(EV_KEY,KEY_LEFTSHIFT,1)<0) return -1;
    if (emit(EV_SYN,SYN_REPORT,0)<0 || emit(EV_KEY,code,1)<0 ||
        emit(EV_SYN,SYN_REPORT,0)<0 || emit(EV_KEY,code,0)<0 ||
        emit(EV_SYN,SYN_REPORT,0)<0) return -1;
    if (shift && (emit(EV_KEY,KEY_LEFTSHIFT,0)<0 || emit(EV_SYN,SYN_REPORT,0)<0)) return -1;
    return 0;
}

static int setup_uinput(void)
{
    static const unsigned short codes[] = {
        KEY_0,KEY_1,KEY_2,KEY_3,KEY_4,KEY_5,KEY_6,KEY_7,KEY_8,KEY_9,
        KEY_A,KEY_B,KEY_C,KEY_D,KEY_E,KEY_F,KEY_G,KEY_H,KEY_I,KEY_J,
        KEY_K,KEY_L,KEY_M,KEY_N,KEY_O,KEY_P,KEY_Q,KEY_R,KEY_S,KEY_T,
        KEY_U,KEY_V,KEY_W,KEY_X,KEY_Y,KEY_Z,KEY_ENTER,KEY_BACKSPACE,
        KEY_SPACE,KEY_LEFTSHIFT,KEY_MINUS,KEY_EQUAL,KEY_COMMA,KEY_DOT,
        KEY_SLASH,KEY_APOSTROPHE,KEY_SEMICOLON
    };
    struct uinput_setup setup;
    size_t i;
    uinput_fd=open(UINPUT,O_WRONLY|O_NONBLOCK|O_CLOEXEC);
    if(uinput_fd<0) return -1;
    if(ioctl(uinput_fd,UI_SET_EVBIT,EV_KEY)<0) return -1;
    for(i=0;i<sizeof(codes)/sizeof(codes[0]);++i)
        if(ioctl(uinput_fd,UI_SET_KEYBIT,codes[i])<0) return -1;
    memset(&setup,0,sizeof(setup));
    snprintf(setup.name,sizeof(setup.name),"A03 Core Touchscreen Keyboard");
    setup.id.bustype=BUS_VIRTUAL; setup.id.vendor=0x1d6b; setup.id.product=0xa303; setup.id.version=1;
    if(ioctl(uinput_fd,UI_DEV_SETUP,&setup)<0 || ioctl(uinput_fd,UI_DEV_CREATE)<0) return -1;
    usleep(100000);
    return 0;
}

static void close_uinput(void)
{
    if(uinput_fd>=0) { (void)ioctl(uinput_fd,UI_DEV_DESTROY); close(uinput_fd); uinput_fd=-1; }
}

static int setup_console(void)
{
    struct fb_var_screeninfo vi;
    struct winsize ws;
    int fd;
    tty_fd=open(CONSOLE,O_WRONLY|O_NOCTTY|O_CLOEXEC);
    if(tty_fd<0) return -1;
    fd=open(FBDEV,O_RDONLY|O_CLOEXEC);
    if(fd<0) { close(tty_fd); tty_fd=-1; return -1; }
    if(ioctl(fd,FBIOGET_VSCREENINFO,&vi)==0 && vi.xres && vi.yres) {
        fb_width=(int)vi.xres; fb_height=(int)vi.yres;
    }
    close(fd);
    memset(&ws,0,sizeof(ws));
    if(ioctl(tty_fd,TIOCGWINSZ,&ws)==0) {
        if(ws.ws_row) tty_rows=ws.ws_row;
        if(ws.ws_col) tty_cols=ws.ws_col;
    }
    return 0;
}

static size_t key_count(int row)
{
    switch(row) {
    case 0: return sizeof(digits)/sizeof(digits[0]);
    case 1: return 10;
    case 2: return 9;
    case 3: return sizeof(letters3)/sizeof(letters3[0]);
    default: return sizeof(actions)/sizeof(actions[0]);
    }
}

static struct key *get_keys(int row)
{
    switch(row) {
    case 0: return digits;
    case 1: return symbols?symbols1:letters1;
    case 2: return symbols?symbols2:letters2;
    case 3: return letters3;
    default: return actions;
    }
}

static float row_width(int row)
{
    struct key *k=get_keys(row);
    size_t i,n=key_count(row);
    float total=0;
    for(i=0;i<n;++i) total+=k[i].width;
    return total;
}

static const char *key_label(const struct key *k, char *buf, size_t cap)
{
    if(k->action==ACT_SHIFT) return shifted?"SHIFT*":"SHIFT";
    if(k->action==ACT_BACKSPACE) return "BKSP";
    if(k->action==ACT_SPACE) return "SPACE";
    if(k->action==ACT_ENTER) return "ENTER";
    if(k->action==ACT_SYMBOLS) return symbols?"ABC":"?123";
    if(symbols) return k->label;
    if(shifted && k->shift_label) return k->shift_label;
    if(shifted && k->label && k->label[0]>='a' && k->label[0]<='z') {
        snprintf(buf,cap,"%c",k->label[0]-'a'+'A');
        return buf;
    }
    return k->label?k->label:"";
}

static void draw_keyboard(void)
{
    int pitch=tty_rows>=22?3:1, top=tty_rows-(pitch*ROWS+2), row;
    if(tty_fd<0 || tty_cols<10 || tty_rows<10) return;
    if(top<1) top=1;
    dprintf(tty_fd,"\0337\033[?25l");
    dprintf(tty_fd,"\033[%d;1H\033[2K\033[1;36m A03 CORE TOUCH KEYBOARD  |  SHIFT / ?123 \033[0m",top);
    for(row=0;row<ROWS;++row) {
        struct key *keys=get_keys(row);
        size_t i,n=key_count(row);
        float cursor=(10.0f-row_width(row))/2.0f;
        int line=top+1+row*pitch;
        dprintf(tty_fd,"\033[%d;1H\033[2K",line);
        for(i=0;i<n;++i) {
            char tmp[16];
            const char *label=key_label(&keys[i],tmp,sizeof(tmp));
            int center=(int)(((cursor+keys[i].width/2.0f)/10.0f)*tty_cols);
            int start=center-((int)strlen(label)+2)/2;
            if(start<0) start=0;
            dprintf(tty_fd,"\033[%d;%dH\033[30;47m[%s]\033[0m",line,start+1,label);
            cursor+=keys[i].width;
        }
    }
    dprintf(tty_fd,"\033[%d;1H\033[2K\033[90m Tap a key. Login prompt stays above. \033[0m",
            top+1+ROWS*pitch);
    dprintf(tty_fd,"\0338");
}

static void clear_keyboard(void)
{
    int i,start=tty_rows-17;
    if(tty_fd<0) return;
    if(start<1) start=1;
    dprintf(tty_fd,"\0337\033[?25h");
    for(i=0;i<17 && start+i<=tty_rows;++i) dprintf(tty_fd,"\033[%d;1H\033[2K",start+i);
    dprintf(tty_fd,"\0338");
}

static int find_touch(struct input_absinfo *xi, struct input_absinfo *yi)
{
    DIR *dir=opendir("/dev/input");
    struct dirent *entry;
    if(!dir) return -1;
    while((entry=readdir(dir))!=NULL) {
        char path[512],name[256]={0};
        unsigned long prop_bits[A03_BITS_TO_LONGS(INPUT_PROP_MAX + 1)]={0};
        unsigned long ev_bits[A03_BITS_TO_LONGS(EV_MAX + 1)]={0};
        unsigned long abs_bits[A03_BITS_TO_LONGS(ABS_MAX + 1)]={0};
        int fd;
        if(strncmp(entry->d_name,"event",5)!=0) continue;
        snprintf(path,sizeof(path),"/dev/input/%s",entry->d_name);
        fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
        if(fd<0) continue;
        if(ioctl(fd,EVIOCGNAME(sizeof(name)),name)<0 ||
           ioctl(fd,EVIOCGPROP(sizeof(prop_bits)),prop_bits)<0 ||
           ioctl(fd,EVIOCGBIT(0,sizeof(ev_bits)),ev_bits)<0 ||
           ioctl(fd,EVIOCGBIT(EV_ABS,sizeof(abs_bits)),abs_bits)<0) {
            close(fd); continue;
        }
        if(!a03_test_bit(INPUT_PROP_DIRECT,prop_bits) ||
           !a03_test_bit(EV_ABS,ev_bits) ||
           !a03_test_bit(ABS_MT_POSITION_X,abs_bits) ||
           !a03_test_bit(ABS_MT_POSITION_Y,abs_bits)) {
            close(fd); continue;
        }
        if(ioctl(fd,EVIOCGABS(ABS_MT_POSITION_X),xi)<0 ||
           ioctl(fd,EVIOCGABS(ABS_MT_POSITION_Y),yi)<0 ||
           xi->maximum<=xi->minimum || yi->maximum<=yi->minimum) {
            close(fd); continue;
        }
        closedir(dir);
        fprintf(stderr,"[a03-softkbd] selected %s (%s) X=%d..%d Y=%d..%d\n",
                path,name,xi->minimum,xi->maximum,yi->minimum,yi->maximum);
        return fd;
    }
    closedir(dir);
    return -1;
}

static void on_tap(int x,int y,const struct input_absinfo *xi,const struct input_absinfo *yi)
{
    float px,py,top,row_h,units,cursor;
    int row;
    struct key *keys;
    size_t i,n;
    if(x<xi->minimum || x>xi->maximum || y<yi->minimum || y>yi->maximum) return;
    px=(float)(x-xi->minimum)*fb_width/(float)(xi->maximum-xi->minimum+1);
    py=(float)(y-yi->minimum)*fb_height/(float)(yi->maximum-yi->minimum+1);
    top=fb_height*0.64f;
    if(py<top || py>=fb_height) return;
    row_h=(fb_height-top)/ROWS;
    row=(int)((py-top)/row_h);
    if(row<0 || row>=ROWS) return;
    units=px*10.0f/fb_width;
    keys=get_keys(row); n=key_count(row);
    cursor=(10.0f-row_width(row))/2.0f;
    for(i=0;i<n;++i) {
        struct key *k=&keys[i];
        if(units>=cursor && units<cursor+k->width) {
            bool use_shift=shifted||k->force_shift;
            if(k->action==ACT_SHIFT) shifted=!shifted;
            else if(k->action==ACT_SYMBOLS) { symbols=!symbols; shifted=false; }
            else {
                unsigned short code=k->code;
                if(k->action==ACT_BACKSPACE) code=KEY_BACKSPACE;
                if(k->action==ACT_SPACE) code=KEY_SPACE;
                if(k->action==ACT_ENTER) code=KEY_ENTER;
                if(code) (void)keypress(code,use_shift);
                shifted=false;
            }
            draw_keyboard();
            return;
        }
        cursor+=k->width;
    }
}

static void touch_loop(int fd,const struct input_absinfo *xi,const struct input_absinfo *yi)
{
    struct input_event ev;
    bool down=false,have_slot=false;
    int slot=0,x=xi->minimum,y=yi->minimum;
    draw_keyboard();
    while(running) {
        fd_set set;
        struct timeval tv={.tv_sec=2,.tv_usec=0};
        int n;
        FD_ZERO(&set); FD_SET(fd,&set);
        n=select(fd+1,&set,NULL,NULL,&tv);
        if(n<0) { if(errno==EINTR) continue; break; }
        if(n==0) { draw_keyboard(); continue; }
        for(;;) {
            ssize_t got=read(fd,&ev,sizeof(ev));
            if(got==(ssize_t)sizeof(ev)) {
                if(ev.type==EV_ABS) {
                    if(ev.code==ABS_MT_SLOT) { slot=ev.value; have_slot=true; }
                    else if(!have_slot || slot==0) {
                        if(ev.code==ABS_MT_POSITION_X) x=ev.value;
                        else if(ev.code==ABS_MT_POSITION_Y) y=ev.value;
                        else if(ev.code==ABS_MT_TRACKING_ID) {
                            if(ev.value>=0) down=true;
                            else if(down) { down=false; on_tap(x,y,xi,yi); }
                        }
                    }
                } else if(ev.type==EV_KEY && ev.code==BTN_TOUCH) {
                    if(ev.value) down=true;
                    else if(down) { down=false; on_tap(x,y,xi,yi); }
                }
                continue;
            }
            if(got<0 && errno==EINTR) continue;
            if(got<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) break;
            return;
        }
    }
}

int main(void)
{
    struct sigaction sa;
    int wait_count=0;
    memset(&sa,0,sizeof(sa)); sa.sa_handler=stop_running;
    sigaction(SIGTERM,&sa,NULL); sigaction(SIGINT,&sa,NULL); sigaction(SIGHUP,&sa,NULL);
    while(running) {
        struct input_absinfo xi,yi;
        int touch_fd;
        memset(&xi,0,sizeof(xi)); memset(&yi,0,sizeof(yi));
        if(setup_console()<0) { sleep(2); continue; }
        if(setup_uinput()<0) {
            if(wait_count++%30==0) fprintf(stderr,"[a03-softkbd] waiting for /dev/uinput: %s\n",strerror(errno));
            close_uinput(); close(tty_fd); tty_fd=-1; sleep(2); continue;
        }
        touch_fd=find_touch(&xi,&yi);
        if(touch_fd<0) {
            if(wait_count++%30==0) fprintf(stderr,"[a03-softkbd] waiting for a direct multitouch evdev device\n");
            close_uinput(); close(tty_fd); tty_fd=-1; sleep(2); continue;
        }
        wait_count=0;
        touch_loop(touch_fd,&xi,&yi);
        close(touch_fd); clear_keyboard(); close_uinput(); close(tty_fd); tty_fd=-1;
        if(running) sleep(1);
    }
    return 0;
}
