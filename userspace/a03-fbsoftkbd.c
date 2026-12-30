#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/types.h>
#include <unistd.h>

#define FBDEV "/dev/fb0"
#define UINPUT "/dev/uinput"
#define ROWS 5
#define MAX_KEYS 12
#define BITS_PER_LONG (8U * sizeof(unsigned long))
#define BITS_TO_LONGS(n) (((n) + BITS_PER_LONG - 1U) / BITS_PER_LONG)

enum { ACT_KEY, ACT_SHIFT, ACT_BACKSPACE, ACT_SPACE, ACT_ENTER, ACT_SYMBOLS };
struct key { const char *label, *shift_label; unsigned short code; float width; int action; bool force_shift; };
struct rect { int x0, y0, x1, y1; };
struct framebuffer {
    int fd;
    uint8_t *map;
    size_t map_len;
    struct fb_fix_screeninfo fix;
    struct fb_var_screeninfo var;
    int width, height, bytes_per_pixel;
};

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
    S("SHIFT",0,1.5f,ACT_SHIFT),K("z",KEY_Z),K("x",KEY_X),K("c",KEY_C),
    K("v",KEY_V),K("b",KEY_B),K("n",KEY_N),K("m",KEY_M),S("BKSP",KEY_BACKSPACE,1.5f,ACT_BACKSPACE)
};
static struct key actions[] = {
    S("?123",0,1.6f,ACT_SYMBOLS),S(",",KEY_COMMA,0.9f,ACT_KEY),
    S("SPACE",KEY_SPACE,4.0f,ACT_SPACE),S(".",KEY_DOT,0.9f,ACT_KEY),
    S("ENTER",KEY_ENTER,1.6f,ACT_ENTER)
};
static struct key symbols1[] = {
    Y("@",KEY_2),Y("#",KEY_3),Y("$",KEY_4),Y("%",KEY_5),Y("&",KEY_7),
    K("-",KEY_MINUS),Y("+",KEY_EQUAL),Y("(",KEY_9),Y(")",KEY_0),K("/",KEY_SLASH)
};
static struct key symbols2[] = {
    Y("*",KEY_8),Y("\"",KEY_APOSTROPHE),K("'",KEY_APOSTROPHE),Y(":",KEY_SEMICOLON),
    K(";",KEY_SEMICOLON),Y("!",KEY_1),Y("?",KEY_SLASH),K("=",KEY_EQUAL),Y("_",KEY_MINUS)
};

/* Compact 5x7 font. Keys are drawn as pixels directly into /dev/fb0. */
static const uint8_t font5x7[128][5] = {
    ['A']={0x7e,0x11,0x11,0x11,0x7e}, ['B']={0x7f,0x49,0x49,0x49,0x36},
    ['C']={0x3e,0x41,0x41,0x41,0x22}, ['D']={0x7f,0x41,0x41,0x22,0x1c},
    ['E']={0x7f,0x49,0x49,0x49,0x41}, ['F']={0x7f,0x09,0x09,0x09,0x01},
    ['G']={0x3e,0x41,0x49,0x49,0x7a}, ['H']={0x7f,0x08,0x08,0x08,0x7f},
    ['I']={0x00,0x41,0x7f,0x41,0x00}, ['J']={0x20,0x40,0x41,0x3f,0x01},
    ['K']={0x7f,0x08,0x14,0x22,0x41}, ['L']={0x7f,0x40,0x40,0x40,0x40},
    ['M']={0x7f,0x02,0x0c,0x02,0x7f}, ['N']={0x7f,0x04,0x08,0x10,0x7f},
    ['O']={0x3e,0x41,0x41,0x41,0x3e}, ['P']={0x7f,0x09,0x09,0x09,0x06},
    ['Q']={0x3e,0x41,0x51,0x21,0x5e}, ['R']={0x7f,0x09,0x19,0x29,0x46},
    ['S']={0x46,0x49,0x49,0x49,0x31}, ['T']={0x01,0x01,0x7f,0x01,0x01},
    ['U']={0x3f,0x40,0x40,0x40,0x3f}, ['V']={0x1f,0x20,0x40,0x20,0x1f},
    ['W']={0x3f,0x40,0x38,0x40,0x3f}, ['X']={0x63,0x14,0x08,0x14,0x63},
    ['Y']={0x07,0x08,0x70,0x08,0x07}, ['Z']={0x61,0x51,0x49,0x45,0x43},
    ['0']={0x3e,0x51,0x49,0x45,0x3e}, ['1']={0x00,0x42,0x7f,0x40,0x00},
    ['2']={0x42,0x61,0x51,0x49,0x46}, ['3']={0x21,0x41,0x45,0x4b,0x31},
    ['4']={0x18,0x14,0x12,0x7f,0x10}, ['5']={0x27,0x45,0x45,0x45,0x39},
    ['6']={0x3c,0x4a,0x49,0x49,0x30}, ['7']={0x01,0x71,0x09,0x05,0x03},
    ['8']={0x36,0x49,0x49,0x49,0x36}, ['9']={0x06,0x49,0x49,0x29,0x1e},
    ['?']={0x02,0x01,0x51,0x09,0x06}, ['!']={0x00,0x00,0x5f,0x00,0x00},
    ['@']={0x32,0x49,0x79,0x41,0x3e}, ['#']={0x14,0x7f,0x14,0x7f,0x14},
    ['$']={0x24,0x2a,0x7f,0x2a,0x12}, ['%']={0x23,0x13,0x08,0x64,0x62},
    ['^']={0x04,0x02,0x01,0x02,0x04}, ['&']={0x36,0x49,0x55,0x22,0x50},
    ['*']={0x14,0x08,0x3e,0x08,0x14}, ['(']={0x00,0x1c,0x22,0x41,0x00},
    [')']={0x00,0x41,0x22,0x1c,0x00}, ['-']={0x08,0x08,0x08,0x08,0x08},
    ['+']={0x08,0x08,0x3e,0x08,0x08}, ['=']={0x14,0x14,0x14,0x14,0x14},
    ['\'']={0x00,0x03,0x01,0x00,0x00}, ['"']={0x00,0x03,0x00,0x03,0x00},
    [':']={0x00,0x36,0x36,0x00,0x00}, [';']={0x00,0x56,0x36,0x00,0x00},
    ['_']={0x40,0x40,0x40,0x40,0x40}, ['.']={0x00,0x60,0x60,0x00,0x00},
    [',']={0x00,0x60,0x40,0x00,0x00}, ['/']={0x20,0x10,0x08,0x04,0x02}
};

static struct framebuffer fb = {.fd=-1};
static int uinput_fd=-1;
static volatile sig_atomic_t running=1;
static bool shifted, symbols;
static struct rect key_rects[ROWS][MAX_KEYS];
static const uint32_t COLOR_PANEL=0x172335, COLOR_KEY=0x29384d;
static const uint32_t COLOR_SPECIAL=0x34465f, COLOR_ACCENT=0x2563eb, COLOR_TEXT=0xf5f7fb;
static const uint32_t COLOR_MUTED=0x9caec2, COLOR_SHADOW=0x0a101a;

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
static float row_width(int row)
{
    struct key *keys=get_keys(row); size_t i,n=key_count(row); float total=0;
    for(i=0;i<n;++i) total+=keys[i].width;
    return total;
}
static const char *key_label(const struct key *k,char *buf,size_t cap)
{
    if(k->action==ACT_SHIFT) return shifted?"SHIFT ON":"SHIFT";
    if(k->action==ACT_BACKSPACE) return "BKSP";
    if(k->action==ACT_SPACE) return "SPACE";
    if(k->action==ACT_ENTER) return "ENTER";
    if(k->action==ACT_SYMBOLS) return symbols?"ABC":"?123";
    if(symbols) return k->label;
    if(shifted&&k->shift_label) return k->shift_label;
    if(shifted&&k->label&&k->label[0]>='a'&&k->label[0]<='z') {
        snprintf(buf,cap,"%c",k->label[0]-'a'+'A'); return buf;
    }
    return k->label?k->label:"";
}
static uint32_t scale_channel(uint8_t value,struct fb_bitfield field)
{
    uint32_t max;
    if(!field.length) return 0;
    max=(1U<<field.length)-1U;
    return (((uint32_t)value*max+127U)/255U)<<field.offset;
}
static void put_pixel(int x,int y,uint32_t color)
{
    size_t offset; uint32_t pixel;
    if(!fb.map||x<0||y<0||x>=fb.width||y>=fb.height) return;
    offset=(size_t)(y+fb.var.yoffset)*fb.fix.line_length+(size_t)(x+fb.var.xoffset)*fb.bytes_per_pixel;
    if(offset+(size_t)fb.bytes_per_pixel>fb.map_len) return;
    pixel=scale_channel((color>>16)&0xff,fb.var.red)|
          scale_channel((color>>8)&0xff,fb.var.green)|
          scale_channel(color&0xff,fb.var.blue)|
          scale_channel((color>>24)&0xff,fb.var.transp);
    memcpy(fb.map+offset,&pixel,(size_t)fb.bytes_per_pixel);
}
static void fill_rect(int x0,int y0,int x1,int y1,uint32_t color)
{
    int x,y;
    if(x0<0)x0=0;
    if(y0<0)y0=0;
    if(x1>fb.width)x1=fb.width;
    if(y1>fb.height)y1=fb.height;
    for(y=y0;y<y1;++y) for(x=x0;x<x1;++x) put_pixel(x,y,color);
}
static void fill_round_rect(int x0,int y0,int x1,int y1,int radius,uint32_t color)
{
    int x,y;
    if(x0<0)x0=0;
    if(y0<0)y0=0;
    if(x1>fb.width)x1=fb.width;
    if(y1>fb.height)y1=fb.height;
    if(radius<1){fill_rect(x0,y0,x1,y1,color);return;}
    for(y=y0;y<y1;++y) for(x=x0;x<x1;++x) {
        int cx=x,cy=y;
        if(x<x0+radius)cx=x0+radius;
        else if(x>=x1-radius)cx=x1-radius-1;
        if(y<y0+radius)cy=y0+radius;
        else if(y>=y1-radius)cy=y1-radius-1;
        if((x-cx)*(x-cx)+(y-cy)*(y-cy)<=radius*radius) put_pixel(x,y,color);
    }
}
static void draw_char(int x,int y,char ch,int scale,uint32_t color)
{
    uint8_t c=(uint8_t)toupper((unsigned char)ch);int gx,gy,sx,sy;
    if(c>=128)return;
    for(gx=0;gx<5;++gx) for(gy=0;gy<7;++gy) if(font5x7[c][gx]&(1U<<gy))
        for(sx=0;sx<scale;++sx) for(sy=0;sy<scale;++sy)
            put_pixel(x+gx*scale+sx,y+gy*scale+sy,color);
}
static void draw_text_center(const char *text,struct rect r,int scale,uint32_t color)
{
    size_t n=strlen(text),i;int w=(int)n*6*scale-scale,h=7*scale;
    int x=r.x0+(r.x1-r.x0-w)/2,y=r.y0+(r.y1-r.y0-h)/2;
    if(w>r.x1-r.x0-10){scale=2;w=(int)n*6*scale-scale;h=7*scale;x=r.x0+(r.x1-r.x0-w)/2;y=r.y0+(r.y1-r.y0-h)/2;}
    for(i=0;i<n;++i)draw_char(x+(int)i*6*scale,y,text[i],scale,color);
}
static int setup_framebuffer(void)
{
    size_t need;
    fb.fd=open(FBDEV,O_RDWR|O_CLOEXEC);
    if(fb.fd<0){fprintf(stderr,"[a03-softkbd] open %s: %s\n",FBDEV,strerror(errno));return -1;}
    if(ioctl(fb.fd,FBIOGET_FSCREENINFO,&fb.fix)<0||ioctl(fb.fd,FBIOGET_VSCREENINFO,&fb.var)<0){
        fprintf(stderr,"[a03-softkbd] framebuffer ioctls: %s\n",strerror(errno));close(fb.fd);fb.fd=-1;return -1;
    }
    if(fb.var.bits_per_pixel!=16&&fb.var.bits_per_pixel!=24&&fb.var.bits_per_pixel!=32){
        fprintf(stderr,"[a03-softkbd] unsupported framebuffer depth: %u\n",fb.var.bits_per_pixel);close(fb.fd);fb.fd=-1;return -1;
    }
    fb.width=(int)fb.var.xres;fb.height=(int)fb.var.yres;fb.bytes_per_pixel=(int)(fb.var.bits_per_pixel/8);
    if(!fb.width||!fb.height||fb.fix.type!=FB_TYPE_PACKED_PIXELS||!fb.var.red.length||!fb.var.green.length||!fb.var.blue.length){
        fprintf(stderr,"[a03-softkbd] framebuffer is not packed true-color (%ux%u, %u bpp)\n",fb.var.xres,fb.var.yres,fb.var.bits_per_pixel);
        close(fb.fd);fb.fd=-1;return -1;
    }
    need=(size_t)fb.fix.line_length*(fb.var.yres_virtual?fb.var.yres_virtual:fb.var.yres);
    fb.map_len=fb.fix.smem_len?fb.fix.smem_len:need;
    if(fb.map_len<need)fb.map_len=need;
    fb.map=mmap(NULL,fb.map_len,PROT_READ|PROT_WRITE,MAP_SHARED,fb.fd,0);
    if(fb.map==MAP_FAILED){fb.map=NULL;fprintf(stderr,"[a03-softkbd] mmap framebuffer: %s\n",strerror(errno));close(fb.fd);fb.fd=-1;return -1;}
    fprintf(stderr,"[a03-softkbd] framebuffer %dx%d %u bpp, stride %u\n",fb.width,fb.height,fb.var.bits_per_pixel,fb.fix.line_length);
    return 0;
}
static void close_framebuffer(void)
{
    if(fb.map){munmap(fb.map,fb.map_len);fb.map=NULL;}
    if(fb.fd>=0){close(fb.fd);fb.fd=-1;}
}
static int emit(unsigned short type,unsigned short code,int value)
{
    struct input_event ev;memset(&ev,0,sizeof(ev));ev.type=type;ev.code=code;ev.value=value;
    return write(uinput_fd,&ev,sizeof(ev))==(ssize_t)sizeof(ev)?0:-1;
}
static int keypress(unsigned short code,bool shift)
{
    if(shift&&emit(EV_KEY,KEY_LEFTSHIFT,1)<0)return -1;
    if(emit(EV_SYN,SYN_REPORT,0)<0||emit(EV_KEY,code,1)<0||emit(EV_SYN,SYN_REPORT,0)<0||
       emit(EV_KEY,code,0)<0||emit(EV_SYN,SYN_REPORT,0)<0)return -1;
    if(shift&&(emit(EV_KEY,KEY_LEFTSHIFT,0)<0||emit(EV_SYN,SYN_REPORT,0)<0))return -1;
    return 0;
}
static int setup_uinput(void)
{
    static const unsigned short codes[]={KEY_0,KEY_1,KEY_2,KEY_3,KEY_4,KEY_5,KEY_6,KEY_7,KEY_8,KEY_9,
        KEY_A,KEY_B,KEY_C,KEY_D,KEY_E,KEY_F,KEY_G,KEY_H,KEY_I,KEY_J,KEY_K,KEY_L,KEY_M,KEY_N,KEY_O,KEY_P,
        KEY_Q,KEY_R,KEY_S,KEY_T,KEY_U,KEY_V,KEY_W,KEY_X,KEY_Y,KEY_Z,KEY_ENTER,KEY_BACKSPACE,KEY_SPACE,
        KEY_LEFTSHIFT,KEY_MINUS,KEY_EQUAL,KEY_COMMA,KEY_DOT,KEY_SLASH,KEY_APOSTROPHE,KEY_SEMICOLON};
    struct uinput_setup setup;size_t i;
    uinput_fd=open(UINPUT,O_WRONLY|O_NONBLOCK|O_CLOEXEC);
    if(uinput_fd<0){fprintf(stderr,"[a03-softkbd] open %s: %s\n",UINPUT,strerror(errno));return -1;}
    if(ioctl(uinput_fd,UI_SET_EVBIT,EV_KEY)<0)goto fail;
    for(i=0;i<sizeof(codes)/sizeof(codes[0]);++i)if(ioctl(uinput_fd,UI_SET_KEYBIT,codes[i])<0)goto fail;
    memset(&setup,0,sizeof(setup));snprintf(setup.name,sizeof(setup.name),"A03 Core Touch Keyboard");
    setup.id.bustype=BUS_VIRTUAL;setup.id.vendor=0x1d6b;setup.id.product=0xa303;setup.id.version=1;
    if(ioctl(uinput_fd,UI_DEV_SETUP,&setup)<0||ioctl(uinput_fd,UI_DEV_CREATE)<0)goto fail;
    usleep(100000);return 0;
fail:
    fprintf(stderr,"[a03-softkbd] configure uinput: %s\n",strerror(errno));close(uinput_fd);uinput_fd=-1;return -1;
}
static void close_uinput(void)
{
    if(uinput_fd>=0){(void)ioctl(uinput_fd,UI_DEV_DESTROY);close(uinput_fd);uinput_fd=-1;}
}
static int test_bit(unsigned int bit,const unsigned long *map)
{
    return (map[bit/BITS_PER_LONG]&(1UL<<(bit%BITS_PER_LONG)))!=0;
}
static int find_touch(struct input_absinfo *xi,struct input_absinfo *yi)
{
    DIR *dir=opendir("/dev/input");struct dirent *entry;
    if(!dir)return -1;
    while((entry=readdir(dir))!=NULL){
        char path[512],name[256]={0};
        unsigned long props[BITS_TO_LONGS(INPUT_PROP_MAX+1)]={0};
        unsigned long evs[BITS_TO_LONGS(EV_MAX+1)]={0};
        unsigned long abs[BITS_TO_LONGS(ABS_MAX+1)]={0};int fd;
        if(strncmp(entry->d_name,"event",5)!=0)continue;
        snprintf(path,sizeof(path),"/dev/input/%s",entry->d_name);
        fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);if(fd<0)continue;
        if(ioctl(fd,EVIOCGNAME(sizeof(name)),name)<0||ioctl(fd,EVIOCGPROP(sizeof(props)),props)<0||
           ioctl(fd,EVIOCGBIT(0,sizeof(evs)),evs)<0||ioctl(fd,EVIOCGBIT(EV_ABS,sizeof(abs)),abs)<0||
           !test_bit(INPUT_PROP_DIRECT,props)||!test_bit(EV_ABS,evs)||
           !test_bit(ABS_MT_POSITION_X,abs)||!test_bit(ABS_MT_POSITION_Y,abs)||
           ioctl(fd,EVIOCGABS(ABS_MT_POSITION_X),xi)<0||ioctl(fd,EVIOCGABS(ABS_MT_POSITION_Y),yi)<0||
           xi->maximum<=xi->minimum||yi->maximum<=yi->minimum){close(fd);continue;}
        closedir(dir);
        fprintf(stderr,"[a03-softkbd] touchscreen %s (%s), X %d..%d Y %d..%d\n",path,name,xi->minimum,xi->maximum,yi->minimum,yi->maximum);
        return fd;
    }
    closedir(dir);return -1;
}
static void draw_keyboard(void)
{
    int panel_h,top,margin=14,gap=9,header_h=54,row_h,row,y;
    panel_h=fb.height*42/100;top=fb.height-panel_h;
    fill_rect(0,top,fb.width,fb.height,0x101827);
    fill_round_rect(7,top+4,fb.width-7,fb.height-4,18,COLOR_PANEL);
    draw_text_center("A03 CORE",(struct rect){18,top+8,fb.width/2,top+42},3,COLOR_MUTED);
    draw_text_center("TOUCH KEYBOARD",(struct rect){fb.width/2,top+8,fb.width-18,top+42},3,COLOR_TEXT);
    row_h=(panel_h-header_h-18-gap*(ROWS-1))/ROWS;
    for(row=0;row<ROWS;++row){
        struct key *keys=get_keys(row);size_t i,n=key_count(row);float total=row_width(row),unit;
        int avail=fb.width-2*margin;float row_px;int x;
        unit=(avail-gap*(int)(n-1))/total;row_px=unit*total+gap*(int)(n-1);x=(fb.width-(int)row_px)/2;
        y=top+header_h+8+row*(row_h+gap);
        for(i=0;i<n;++i){
            int kw=(int)(keys[i].width*unit);struct rect r={x,y,x+kw,y+row_h};
            uint32_t color=COLOR_KEY;char tmp[16];const char *label=key_label(&keys[i],tmp,sizeof(tmp));
            int scale=(strlen(label)<=1)?5:((strlen(label)<=5)?3:2);
            if(keys[i].action==ACT_ENTER||keys[i].action==ACT_SYMBOLS)color=COLOR_ACCENT;
            else if(keys[i].action!=ACT_KEY)color=COLOR_SPECIAL;
            fill_round_rect(r.x0,r.y0+4,r.x1,r.y1+4,11,COLOR_SHADOW);
            fill_round_rect(r.x0,r.y0,r.x1,r.y1,11,color);
            draw_text_center(label,r,scale,COLOR_TEXT);
            key_rects[row][i]=r;x+=kw+gap;
        }
    }
}
static void on_tap(int x,int y,const struct input_absinfo *xi,const struct input_absinfo *yi)
{
    float fx=(float)(x-xi->minimum)*fb.width/(float)(xi->maximum-xi->minimum+1);
    float fy=(float)(y-yi->minimum)*fb.height/(float)(yi->maximum-yi->minimum+1);int row;size_t i;
    if(x<xi->minimum||x>xi->maximum||y<yi->minimum||y>yi->maximum)return;
    for(row=0;row<ROWS;++row){
        struct key *keys=get_keys(row);size_t n=key_count(row);
        for(i=0;i<n;++i){
            struct rect r=key_rects[row][i];struct key *k=&keys[i];
            if(fx<r.x0||fx>=r.x1||fy<r.y0||fy>=r.y1)continue;
            if(k->action==ACT_SHIFT)shifted=!shifted;
            else if(k->action==ACT_SYMBOLS){symbols=!symbols;shifted=false;}
            else{
                unsigned short code=k->code;bool use_shift=shifted||k->force_shift;
                if(k->action==ACT_BACKSPACE)code=KEY_BACKSPACE;
                else if(k->action==ACT_SPACE)code=KEY_SPACE;
                else if(k->action==ACT_ENTER)code=KEY_ENTER;
                if(code)(void)keypress(code,use_shift);
                shifted=false;
            }
            draw_keyboard();return;
        }
    }
}
static void stop_running(int signo){(void)signo;running=0;}
static void touch_loop(int fd,const struct input_absinfo *xi,const struct input_absinfo *yi)
{
    struct input_event ev;bool down=false,have_slot=false;int slot=0,x=xi->minimum,y=yi->minimum;
    draw_keyboard();
    while(running){
        fd_set set;struct timeval tv={.tv_sec=2,.tv_usec=0};int n;
        FD_ZERO(&set);FD_SET(fd,&set);n=select(fd+1,&set,NULL,NULL,&tv);
        if(n<0){if(errno==EINTR)continue;fprintf(stderr,"[a03-softkbd] touchscreen select: %s\n",strerror(errno));break;}
        if(n==0){draw_keyboard();continue;}
        for(;;){
            ssize_t got=read(fd,&ev,sizeof(ev));
            if(got==(ssize_t)sizeof(ev)){
                if(ev.type==EV_ABS){
                    if(ev.code==ABS_MT_SLOT){slot=ev.value;have_slot=true;}
                    else if(!have_slot||slot==0){
                        if(ev.code==ABS_MT_POSITION_X)x=ev.value;
                        else if(ev.code==ABS_MT_POSITION_Y)y=ev.value;
                        else if(ev.code==ABS_MT_TRACKING_ID){if(ev.value>=0)down=true;else if(down){down=false;on_tap(x,y,xi,yi);}}
                    }
                }else if(ev.type==EV_KEY&&ev.code==BTN_TOUCH){
                    if(ev.value)down=true;else if(down){down=false;on_tap(x,y,xi,yi);}
                }
                continue;
            }
            if(got<0&&errno==EINTR)continue;
            if(got<0&&(errno==EAGAIN||errno==EWOULDBLOCK))break;
            return;
        }
    }
}
int main(void)
{
    struct sigaction sa;int wait_count=0;
    memset(&sa,0,sizeof(sa));sa.sa_handler=stop_running;
    sigaction(SIGTERM,&sa,NULL);sigaction(SIGINT,&sa,NULL);sigaction(SIGHUP,&sa,NULL);
    while(running){
        struct input_absinfo xi,yi;int touch_fd;
        memset(&xi,0,sizeof(xi));memset(&yi,0,sizeof(yi));
        if(fb.fd<0&&setup_framebuffer()<0){sleep(2);continue;}
        draw_keyboard();
        if(uinput_fd<0&&setup_uinput()<0){sleep(2);continue;}
        touch_fd=find_touch(&xi,&yi);
        if(touch_fd<0){
            if(wait_count++%15==0)fprintf(stderr,"[a03-softkbd] waiting for direct multitouch device\n");
            sleep(2);continue;
        }
        wait_count=0;touch_loop(touch_fd,&xi,&yi);close(touch_fd);
        if(running)sleep(1);
    }
    close_uinput();close_framebuffer();return 0;
}
