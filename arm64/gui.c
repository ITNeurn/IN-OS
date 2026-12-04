// gui.c — AArch64 QEMU virt 图形桌面 (ramfb 帧缓冲 + 8x16 字体)
// 移植自 kernel_full.c 的 LFB 渲染层, 去掉 VBE/PS2/PIT/RTC/USB/Harmony 等 x86 耦合
#include "inOS.h"
#include "font_fb.h"
#include "cn_cmds.h"   // P3.5: 中文命令别名 (GUI 命令行支持中文/拼音/英文输入)

// ====================== fw_cfg (QEMU virt MMIO @ 0x09020000) ======================
#define FW_BASE  0x09020000u
#define FW_SEL   (*(volatile uint16_t*)(FW_BASE + 0x08))   // 16-bit big-endian
#define FW_DMA   (*(volatile uint64_t*)(FW_BASE + 0x10))   // 64-bit big-endian

#define FW_WRITE  0x00000010u   // FW_CFG_DMA_CTL_WRITE
#define FW_READ   0x00000002u   // FW_CFG_DMA_CTL_READ
#define FW_SELECT 0x00000008u   // FW_CFG_DMA_CTL_SELECT
#define FW_ERROR  0x00000001u   // FW_CFG_DMA_CTL_ERROR (完成时由 QEMU 置位)

static uint16_t be16(uint16_t v){ return __builtin_bswap16(v); }
static uint32_t be32(uint32_t v){ return __builtin_bswap32(v); }
static uint64_t be64(uint64_t v){ return __builtin_bswap64(v); }

static void fw_sel(uint16_t key){ FW_SEL = be16(key); }
static uint8_t fw_read8(void){ return *(volatile uint8_t*)(FW_BASE + 0x00); }  // 8-bit 访问, 偏移 +1

typedef struct { uint32_t control; uint32_t length; uint64_t address; } fw_dma_t;

static int fw_dma_op(uint16_t sel, int is_write, void *buf, uint32_t len) {
    static volatile fw_dma_t desc __attribute__((aligned(8)));  // 必须 8 对齐: desc.address 是 64 位写
    desc.control = be32(((uint32_t)sel << 16) | FW_SELECT | (is_write ? FW_WRITE : FW_READ));
    desc.length  = be32(len);
    desc.address = be64((uint64_t)(uintptr_t)buf);
    __asm__ volatile("" ::: "memory");
    FW_DMA = be64((uint64_t)(uintptr_t)&desc);   // 64 位写触发 DMA (已验证读路径正确)
    __asm__ volatile("" ::: "memory");
    return (be32(desc.control) & FW_ERROR) ? -1 : 0;
}

static uint16_t fw_find_sz(const char *name, uint32_t *out_size) {
    static unsigned char dirbuf[8192];
    if (fw_dma_op(0x0019, 0, dirbuf, sizeof(dirbuf)) < 0) return 0;
    uint32_t count = be32(*(volatile uint32_t*)dirbuf);
    unsigned char *p = dirbuf + 4;
    for (uint32_t i = 0; i < count && p + 64 <= dirbuf + sizeof(dirbuf); i++) {
        uint16_t sel = be16(*(volatile uint16_t*)(p + 4));
        if (kstrcmp((char*)(p + 8), name) == 0) {
            if (out_size) *out_size = be32(*(volatile uint32_t*)p);   // 目录项前 4 字节 = 文件长度 BE32
            return sel;
        }
        p += 64;
    }
    return 0;
}
static uint16_t fw_find(const char *name) { return fw_find_sz(name, 0); }

// ====================== ramfb 帧缓冲 ======================
#define FB_PHYS   0x44000000ull     // guest RAM 中 (恒等映射, 无 MMU)
#define FB_W      540
#define FB_H      960
#define FB_STRIDE (FB_W * 4)

typedef struct {
    uint64_t addr; uint32_t fourcc; uint32_t flags;
    uint32_t width; uint32_t height; uint32_t stride;
} __attribute__((packed)) ramfb_cfg_t;

static int ramfb_init(void) {
    // 探测签名
    fw_sel(0x0000);
    uint8_t s0=fw_read8(), s1=fw_read8(), s2=fw_read8(), s3=fw_read8();
    kprintf("[fw] signature = %c%c%c%c\n", s0, s1, s2, s3);
    if (!(s0=='Q' && s1=='E' && s2=='M' && s3=='U')) return -1;
    // 读 feature 位图 (0x0001), 确认 DMA 可用 (bit1)
    uint32_t feat = 0; fw_dma_op(0x0001, 0, &feat, 4);   // LE32
    kprintf("[fw] features = 0x%x (DMA=bit1)\n", feat);
    uint16_t key = fw_find("etc/ramfb");
    kprintf("[fw] etc/ramfb key = 0x%x\n", key);
    if (!key) return -2;
    static ramfb_cfg_t cfg __attribute__((aligned(8)));  // 8 对齐: cfg.addr 是 64 位写, 避免 Alignment fault
    cfg.addr   = be64(FB_PHYS);
    cfg.fourcc = be32(0x34325258u);               // XRGB8888 = fourcc('X','R','2','4')
    cfg.flags  = be32(0);
    cfg.width  = be32(FB_W);
    cfg.height = be32(FB_H);
    cfg.stride = be32(FB_STRIDE);
    int wr = fw_dma_op(key, 1, &cfg, sizeof(cfg));
    kprintf("[fw] ramfb config write rc=%d (size=%u)\n", wr, (unsigned)sizeof(cfg));
    if (wr < 0) return -3;
    return 0;
}

static volatile uint8_t *g_fb;
static uint32_t g_fb_w, g_fb_h, g_pitch;
static uint32_t g_bppb = 4;
static int g_swaprb = 0;

static inline uint32_t fb_map(uint32_t c){ if(!g_swaprb) return c; return (c&0x0000FF00u)|((c&0xFFu)<<16)|((c>>16)&0xFFu); }

// P3.5 B2: 中文字库渲染层 (fcn16_text 等), 需在 g_fb 等全局之后引入
#include "gui_cn.h"

// 配色 (0x00RRGGBB)
#define C_DESKTOP  0x0B1020u
#define C_TASKBAR  0x091628u
#define C_ACCENT   0x3FA7E0u
#define C_WINBG    0x16202Eu
#define C_WINFRAME 0x324359u
#define C_TITLEBAR 0x21436Bu
#define C_TITLETX  0xEAf2FAu
#define C_TEXT     0xCBD6E2u
#define C_DIM      0x778699u
#define C_CYAN     0x4FC3F7u
#define C_CYAN2    0x8BE9FDu
#define C_BLUE     0x64B5F6u
#define C_GREEN    0x5BD17Au
#define C_YELLOW   0xFFD54Fu
#define C_RED      0xFF5D5Du
#define C_ORANGE   0xFF8C5Bu
#define C_PURPLE   0xB48BFFu
#define C_PINK     0xFF7AD9u
#define C_GRAY     0x5F6E80u
#define C_EMPTY    0x1D2837u

static int mon_x, mon_y, mon_w, mon_h;
static int term_x, term_y, term_w, term_h, term_rows;

#define TMAX_ROWS 16
#define TERM_ROWH 24          // fcn16 行高 (匹配 FCN16_LH=24 / ASC=19, 与原版 cterm.h 一致)
#define TERM_BYTES 512        // 每行最大字节数 (UTF-8 中文 3 字节/字)
// B2: 终端改为字节缓冲 + 像素光标, 用 fcn16_text 渲染 UTF-8 中文 (8px ASCII / 16px CJK)
static unsigned char term_buf[TMAX_ROWS][TERM_BYTES];
static unsigned char term_at [TMAX_ROWS][TERM_BYTES];
static int term_len[TMAX_ROWS];
static int term_r;            // 当前行
static int term_xb;           // 当前行字节写位置
static int term_xpx;          // 当前行像素光标 (相对 term_bx)
static int term_iw;           // 终端内宽 (像素)
static char g_in[CLI_BUF_SIZE];
static int g_in_len = 0;
static int g_auto = 1;
static volatile int g_gui_quit = 0;   // P3.5: 「退出」命令置位, 主循环检测后返回串口终端
static int g_fmgr_show = 0;           // 文件资源管理器弹出层: 1=显示, 0=隐藏 (不移动监控/终端窗, 保证像素断言)

// ====================== 帧缓冲原语 ======================
static void fb_putpx(int x,int y,uint32_t c){ if((uint32_t)x>=g_fb_w||(uint32_t)y>=g_fb_h)return; c=fb_map(c); volatile uint8_t*p=g_fb+(uint32_t)y*g_pitch+(uint32_t)x*4; *(volatile uint32_t*)p=c; }
static void fb_fill(int x0,int y0,int x1,int y1,uint32_t c){
    if(x0<0)x0=0; if(y0<0)y0=0; if(x1>(int)g_fb_w-1)x1=(int)g_fb_w-1; if(y1>(int)g_fb_h-1)y1=(int)g_fb_h-1;
    if(x1<x0||y1<y0)return; c=fb_map(c);
    for(int y=y0;y<=y1;y++){ volatile uint32_t*p=(volatile uint32_t*)(g_fb+(uint32_t)y*g_pitch)+x0; for(int x=x0;x<=x1;x++)*p++=c; }
}
static void fb_hline(int x0,int x1,int y,uint32_t c){ fb_fill(x0,y,x1,y,c); }
static void fb_vline(int x,int y0,int y1,uint32_t c){ fb_fill(x,y0,x,y1,c); }
static void fb_frame(int x,int y,int w,int h,uint32_t c){ fb_hline(x,x+w-1,y,c); fb_hline(x,x+w-1,y+h-1,c); fb_vline(x,y,y+h-1,c); fb_vline(x+w-1,y,y+h-1,c); }

// ====================== 8x16 字体 ======================
static void fb_char(int x,int y,unsigned char ch,uint32_t fg,uint32_t bg){
    const unsigned char*g=fb_font8x16[ch&0x7F]; int transp=(bg==0xFF000000u);
    fg=fb_map(fg); if(!transp)bg=fb_map(bg);
    for(int row=0;row<16;row++){ unsigned char bits=g[row]; volatile uint8_t*base=g_fb+(uint32_t)(y+row)*g_pitch+(uint32_t)x*4;
        for(int col=0;col<8;col++){ uint32_t use=(bits&(0x80>>col))?fg:(transp?0xFF000000u:bg); if(use==0xFF000000u){base+=4;continue;} *(volatile uint32_t*)base=use; base+=4; } }
}
static void fb_str(int x,int y,const char*s,uint32_t fg,uint32_t bg){ while(*s){fb_char(x,y,(unsigned char)*s,fg,bg);x+=8;s++;} }
static int u32_str(uint32_t v,char*b){ char t[12];int n=0; if(v==0)t[n++]='0'; while(v){t[n++]=(char)('0'+v%10);v/=10;} for(int i=0;i<n;i++)b[i]=t[n-1-i]; b[n]=0; return n; }
static int fb_u32(int x,int y,uint32_t v,uint32_t fg,uint32_t bg){ char b[12];int n=u32_str(v,b); fb_str(x,y,b,fg,bg); return n*8; }

static uint32_t state_color(task_state_t s){
    switch(s){ case TASK_IDLE:return C_EMPTY; case TASK_WAIT_IR:return C_YELLOW; case TASK_COMPILE_ARM:return C_CYAN;
        case TASK_TRANS_X86:return C_CYAN2; case TASK_CACHE_STORE:return C_BLUE; case TASK_FORWARD_SCHED:return C_PURPLE;
        case TASK_RUNNING:return C_GREEN; case TASK_CRASH_RECOVER:return C_RED; case TASK_FINISH:return C_GRAY;
        case TASK_STUCK_DETECT:return C_ORANGE; case TASK_RETRY_QUEUE:return C_PINK; default:return C_TEXT; }
}

// ====================== 图形终端 (B2: fcn16 中文渲染) ======================
static int term_bx(void){return term_x+10;} static int term_by(void){return term_y+24+8;}
static int term_row_top(int r){return term_by()+r*TERM_ROWH;}
static uint32_t term_attr_col(int attr){ switch(attr){case 1:return C_DIM;case 2:return C_GREEN;case 3:return C_RED;case 4:return C_CYAN;case 5:return C_YELLOW;default:return C_TEXT;} }
// 渲染一整行: 清空行区域, 按 UTF-8 逐字 fcn16_text 绘制 (ASCII 8px / CJK 16px), 裁到终端内宽
static void term_render_row(int r){
    int top=term_row_top(r);
    fb_fill(term_bx(),top,term_bx()+term_iw-1,top+TERM_ROWH-1,C_WINBG);
    int x=0,i=0,L=term_len[r]; const unsigned char*base=term_buf[r];
    // fcn16_text 读到 NUL 为止, 故每码点拷进临时缓冲再渲染 (避免读到行尾旧数据);
    // y 传行顶部 top (原版 cterm.h 约定), 字形 yo 相对行顶定位
    while(i<L && x<term_iw){
        unsigned cp; int m=utf8_dec(base+i,&cp); if(m<1)m=1; if(i+m>L)m=L-i;
        int w=(cp<0x80)?8:16;
        uint32_t col=term_attr_col(term_at[r][i]);
        if(x+w<=term_iw){
            char tmp[5]; int k; for(k=0;k<m&&k<4;k++)tmp[k]=(char)base[i+k]; tmp[k]=0;
            fcn16_text(term_bx()+x,top,tmp,col);
        }
        x+=w; i+=m;
    }
}
static void term_redraw(void){ for(int r=0;r<term_rows;r++) term_render_row(r); }
static void term_scroll(void){
    for(int r=0;r<term_rows-1;r++){ kmemcpy(term_buf[r],term_buf[r+1],TERM_BYTES); kmemcpy(term_at[r],term_at[r+1],TERM_BYTES); term_len[r]=term_len[r+1]; }
    term_len[term_rows-1]=0;
    // 帧缓冲内容整体上移一行 (g_fb 在普通 RAM, 可直接搬运)
    int by=term_by(), h=term_rows*TERM_ROWH; uint32_t b=(uint32_t)term_bx()*g_bppb, wbytes=(uint32_t)term_iw*g_bppb;
    for(int y=0;y<h-TERM_ROWH;y++) kmemcpy((void*)(g_fb+(uint32_t)(by+y)*g_pitch+b),(void*)(g_fb+(uint32_t)(by+y+TERM_ROWH)*g_pitch+b),wbytes);
    term_r=term_rows-1; term_xb=0; term_xpx=0; term_render_row(term_rows-1);
}
static void term_putc(char c,int attr){
    unsigned char uc=(unsigned char)c;
    if(c=='\n'){ term_xb=0; term_xpx=0; term_r++; if(term_r>=term_rows){term_r=term_rows-1;term_scroll();} return; }
    if(c=='\r'){ term_xb=0; term_xpx=0; term_len[term_r]=0; term_render_row(term_r); return; }
    if(c=='\b'){
        if(term_xb>0){
            do{ term_xb--; }while(term_xb>0 && (term_buf[term_r][term_xb]&0xC0)==0x80);
            term_len[term_r]=term_xb;
            int x=0; const unsigned char*p=term_buf[term_r]; int n=term_xb;
            while(n>0){ unsigned cp; int m=utf8_dec(p,&cp); if(m<1)m=1; x+=(cp<0x80)?8:16; p+=m; n-=m; }
            term_xpx=x; term_render_row(term_r);
        } return;
    }
    if(c=='\t'){ for(int i=0;i<4;i++) term_putc(' ',attr); return; }
    if(uc<' ') return;
    int is_lead=((uc&0xC0)!=0x80);            // ASCII/lead=1; UTF-8 续字节=0 (仍需存入缓冲才能完整渲染)
    int w=is_lead?(uc<0x80?8:16):0;
    if(is_lead){
        if(term_xb>=TERM_BYTES-4){ term_putc('\n',attr); }
        if(term_xpx+w>term_iw && term_xpx>0){ term_putc('\n',attr); }
        term_xpx+=w;
    }
    if(term_xb>=TERM_BYTES) term_xb=TERM_BYTES-1;   // 安全钳位
    term_buf[term_r][term_xb]=uc; term_at[term_r][term_xb]=(unsigned char)attr;
    term_xb++; term_len[term_r]=term_xb; term_render_row(term_r);
}
static void ct_putc(char c,int attr){ term_putc(c,attr); }
static void ct_attrs(const char*s,int attr){ while(*s)term_putc(*s++,attr); }
static void term_attrs(const char*s,int attr){ ct_attrs(s,attr); }
static void term_puts(const char*s){ ct_attrs(s,0); }
static void term_clear(void){ for(int r=0;r<TMAX_ROWS;r++) term_len[r]=0; term_r=0; term_xb=0; term_xpx=0; fb_fill(term_bx(),term_by(),term_bx()+term_iw-1,term_by()+term_rows*TERM_ROWH-1,C_WINBG); }

// gprintf: 带宽度/左对齐, 输出到图形终端
static void vgprintf(int attr,const char*fmt,__builtin_va_list ap){
    while(*fmt){
        if(*fmt!='%'){ct_putc(*fmt++,attr);continue;} fmt++;
        int left=0,zero=0,width=0;
        while(*fmt=='-'||*fmt=='0'){if(*fmt=='-')left=1;else zero=1;fmt++;}
        while(*fmt>='0'&&*fmt<='9'){width=width*10+(*fmt-'0');fmt++;}
        int lng=0; if(*fmt=='l'){lng=1;fmt++;}
        char conv=*fmt; if(conv=='%'){ct_putc('%',attr);fmt++;continue;}
        char tmp[64];int len=0;
        switch(conv){
            case 'd':{long v=lng?(long)__builtin_va_arg(ap,long):(long)__builtin_va_arg(ap,int); if(v<0){tmp[len++]='-';v=-v;} unsigned long uv=(unsigned long)v; char b[24];int i=0;if(uv==0)b[i++]='0';while(uv>0){b[i++]='0'+(int)(uv%10);uv/=10;}while(i>0)tmp[len++]=b[--i];break;}
            case 'u':{unsigned long v=lng?__builtin_va_arg(ap,unsigned long):(unsigned long)__builtin_va_arg(ap,unsigned int); char b[24];int i=0;if(v==0)b[i++]='0';while(v>0){b[i++]='0'+(int)(v%10);v/=10;}while(i>0)tmp[len++]=b[--i];break;}
            case 'x':case 'X':{unsigned long v=lng?__builtin_va_arg(ap,unsigned long):(unsigned long)__builtin_va_arg(ap,unsigned int); char b[24];int i=0;if(v==0)b[i++]='0';while(v>0){int d=(int)(v%16);b[i++]=d<10?'0'+d:(conv=='X'?'A':'a')+d-10;v/=16;}while(i>0)tmp[len++]=b[--i];break;}
            case 's':{const char*s=__builtin_va_arg(ap,const char*);if(!s)s="(null)";while(*s&&len<63)tmp[len++]=*s++;break;}
            case 'c':tmp[len++]=(char)__builtin_va_arg(ap,int);break;
            default:tmp[len++]='?';break;
        }
        int pad=width-len;if(pad<0)pad=0;
        if(!left)while(pad-->0)term_putc(' ',attr);
        for(int i=0;i<len;i++)term_putc(tmp[i],attr);
        if(left)while(pad-->0)term_putc(' ',attr);
        fmt++;
    }
}
static void gprintfa(int attr,const char*fmt,...){__builtin_va_list ap;__builtin_va_start(ap,fmt);vgprintf(attr,fmt,ap);__builtin_va_end(ap);}
#define gprintf(...) gprintfa(0,__VA_ARGS__)

// ====================== 开机动画 (ramfb; 帧数据经 QEMU fw_cfg 外部加载) ======================
// frames.bin 由 extract_frames.py 生成, 布局与 x86 bootanim.h 完全一致:
//   0..767  256 色调色板 (每色 3 字节 RGB)
//   768     帧数 uint32 LE
//   772..   帧偏移表 uint32 LE[n] (相对帧数据区起点 772+4n)
//   帧数据  PackBits RLE: c<128 -> c+1 字面; c>128 -> 257-c 次重复; c=128 nop
// 分辨率必须与生成参数一致 (340x736 竖屏), 按屏幕整数倍放大居中。
// QEMU 参数: -fw_cfg name=opt/in-os/frames,file=frames.bin (缺失则静默跳过, 不影响启动)
// 串口任一字节到达即提前结束 (字符保留给 CLI), 自动化测试不会被 16 秒动画拖住。
#define BA_W 340
#define BA_H 736
#define BA_PIX (BA_W * BA_H)
#define BA_FPS 15
#define BA_MAX_BYTES (4u * 1024u * 1024u)

static uint8_t  ba_fb[BA_PIX];
static uint32_t ba_pal[256];
static uint8_t  ba_raw[BA_MAX_BYTES] __attribute__((aligned(8)));

static void ba_putrun(volatile uint8_t *p, uint32_t cc, int sf) {
    if (g_bppb == 4) { for (int k = 0; k < sf; k++) *(volatile uint32_t *)(p + (uint32_t)k * 4) = cc; }
    else { for (int k = 0; k < sf; k++) p[k] = (uint8_t)cc; }
}

void gui_bootanim_play(void) {
    if (ramfb_init() != 0) return;
    g_fb = (volatile uint8_t*)(uintptr_t)FB_PHYS;
    g_fb_w = FB_W; g_fb_h = FB_H; g_pitch = FB_STRIDE; g_bppb = 4; g_swaprb = 0;
    kmemset((void*)g_fb, 0, (uint64_t)g_pitch * g_fb_h);

    uint32_t flen = 0;
    uint16_t key = fw_find_sz("opt/in-os/frames", &flen);
    if (!key) { kprintf("[bootanim] no fw_cfg opt/in-os/frames, skipped\n"); return; }
    if (flen < 800u || flen > BA_MAX_BYTES) { kprintf("[bootanim] bad size %u, skipped\n", flen); return; }
    if (fw_dma_op(key, 0, ba_raw, flen) < 0) { kprintf("[bootanim] dma read failed\n"); return; }

    const uint8_t *f = ba_raw;
    uint32_t n = (uint32_t)f[768] | ((uint32_t)f[769] << 8) |
                 ((uint32_t)f[770] << 16) | ((uint32_t)f[771] << 24);
    if (n < 1 || n > 10000) { kprintf("[bootanim] bad frame count %u\n", n); return; }
    uint32_t dstart = 772u + 4u * n;
    if (dstart >= flen) return;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t o = (uint32_t)f[772+i*4] | ((uint32_t)f[773+i*4] << 8) |
                     ((uint32_t)f[774+i*4] << 16) | ((uint32_t)f[775+i*4] << 24);
        if (o >= flen - dstart) return;
    }
    kprintf("[bootanim] %u frames, %u bytes, %ux%u @%dfps\n",
            n, flen, (uint32_t)BA_W, (uint32_t)BA_H, BA_FPS);

    for (int i = 0; i < 256; i++)
        ba_pal[i] = fb_map(((uint32_t)f[i*3] << 16) | ((uint32_t)f[i*3+1] << 8) | f[i*3+2]);

    int sf = (int)g_fb_w / BA_W;
    int t  = (int)g_fb_h / BA_H;
    if (t < sf) sf = t;
    if (sf < 1) sf = 1;
    int ox = ((int)g_fb_w - BA_W * sf) / 2;
    int oy = ((int)g_fb_h - BA_H * sf) / 2;
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;

    fb_fill(0, 0, (int)g_fb_w - 1, (int)g_fb_h - 1, 0);
    uint64_t start = plat_tick_ms();
    uint32_t shown = 0;
    for (uint32_t fr = 0; fr < n; fr++) {
        if (plat_rx_pending()) break;   // 串口有输入: 立即跳过, 字符留给 CLI
        uint64_t due = start + (uint64_t)fr * 1000u / BA_FPS;
        uint64_t now = plat_tick_ms();
        if (now < due) { while (plat_tick_ms() < due) { __asm__ volatile("yield"); } }

        uint32_t off = (uint32_t)f[772+fr*4] | ((uint32_t)f[773+fr*4] << 8) |
                       ((uint32_t)f[774+fr*4] << 16) | ((uint32_t)f[775+fr*4] << 24);
        uint32_t end = (fr + 1 < n)
            ? ((uint32_t)f[772+(fr+1)*4] | ((uint32_t)f[773+(fr+1)*4] << 8) |
               ((uint32_t)f[774+(fr+1)*4] << 16) | ((uint32_t)f[775+(fr+1)*4] << 24))
            : (flen - dstart);
        const uint8_t *sp = f + dstart + off;
        const uint8_t *se = f + dstart + end;
        int di = 0;
        while (sp < se && di < BA_PIX) {
            uint8_t c = *sp++;
            if (c < 128) {
                int cnt = c + 1;
                while (cnt-- > 0 && di < BA_PIX && sp < se) ba_fb[di++] = *sp++;
            } else if (c > 128) {
                int cnt = 257 - c;
                uint8_t v = *sp++;
                while (cnt-- > 0 && di < BA_PIX) ba_fb[di++] = v;
            }
        }
        for (int y = 0; y < BA_H; y++) {
            int sy = oy + y * sf;
            const uint8_t *row = ba_fb + y * BA_W;
            for (int ry = 0; ry < sf; ry++) {
                volatile uint8_t *p = g_fb + (uint32_t)(sy + ry) * g_pitch + (uint32_t)ox * g_bppb;
                for (int x = 0; x < BA_W; x++) { ba_putrun(p, ba_pal[row[x]], sf); p += (uint32_t)sf * g_bppb; }
            }
        }
        shown++;
    }
    fb_fill(0, 0, (int)g_fb_w - 1, (int)g_fb_h - 1, 0);
    kprintf("[bootanim] done, %u frames shown\n", shown);
}

// ====================== 手机 UI (540x960 竖屏 锁屏/主屏) ======================
// 还原设计稿 _html_portrait_test/html/phone.html: 渐变背景 + 状态栏 + 大时钟 + 2x2 组件 + 底部提示
#define PHONE_GRAD0 0x0A1327u
#define PHONE_GRAD1 0x16294Cu
#define PHONE_GRAD2 0x33518Au
#define PHONE_WHITE 0xFFFFFFu
#define PHONE_DATE  0xC7D5ECu
#define PHONE_WLINE 0xAFC2DEu
#define PHONE_UNLCK 0xDCE6F6u
#define PHONE_LBL   0xDCE8FFu
#define PHONE_GRN   0x7FD1A3u
#define PHONE_PUR   0xC9A3FFu

static uint32_t phone_lerp(uint32_t a, uint32_t b, int t, int tt) {
    int ar = (a >> 16) & 0xff, ag = (a >> 8) & 0xff, ab = a & 0xff;
    int br = (b >> 16) & 0xff, bg = (b >> 8) & 0xff, bb = b & 0xff;
    int r = ar + (br - ar) * t / tt, g = ag + (bg - ag) * t / tt, bl = ab + (bb - ab) * t / tt;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}
static uint32_t phone_grad(int x, int y) {
    int t = ((x * 1000) / ((int)g_fb_w - 1) + (y * 1000) / ((int)g_fb_h - 1)) / 2;   // 135° 对角
    if (t < 550) return phone_lerp(PHONE_GRAD0, PHONE_GRAD1, t, 550);
    return phone_lerp(PHONE_GRAD1, PHONE_GRAD2, t - 550, 450);
}
static void draw_gradient_bg(void) {
    for (int y = 0; y < (int)g_fb_h; y++) {
        volatile uint32_t *p = (volatile uint32_t *)(g_fb + (uint32_t)y * g_pitch);
        for (int x = 0; x < (int)g_fb_w; x++) p[x] = fb_map(phone_grad(x, y));
    }
}
static uint32_t phone_blend(uint32_t dst, uint32_t src, int a) {   // a: 0..255
    int ia = 255 - a;
    int r = (((src >> 16) & 0xff) * a + ((dst >> 16) & 0xff) * ia) / 255;
    int g = (((src >> 8) & 0xff) * a + ((dst >> 8) & 0xff) * ia) / 255;
    int b = ((src & 0xff) * a + (dst & 0xff) * ia) / 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
static void fb_blend_px(int x, int y, uint32_t src, int a) {
    if ((unsigned)x >= g_fb_w || (unsigned)y >= g_fb_h || a <= 0) return;
    if (a >= 255) { fb_putpx(x, y, src); return; }
    volatile uint32_t *p = (volatile uint32_t *)(g_fb + (uint32_t)y * g_pitch) + x;
    *p = phone_blend(*p, src, a);
}
// 圆角矩形: 填充 fa + 1px 描边 ba (alpha 0..255, 0 表示不画该层)
static void fb_rrect(int x, int y, int w, int h, int r, uint32_t fill, int fa, uint32_t border, int ba) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int cx = x + i, cy = y + j;
        if ((unsigned)cx >= g_fb_w || (unsigned)cy >= g_fb_h) continue;
        int outside = 0;
        if (i < r && j < r)             { int dx = r - 1 - i, dy = r - 1 - j; if (dx * dx + dy * dy > r * r) outside = 1; }
        else if (i >= w - r && j < r)    { int dx = i - (w - r), dy = r - 1 - j; if (dx * dx + dy * dy > r * r) outside = 1; }
        else if (i < r && j >= h - r)    { int dx = r - 1 - i, dy = j - (h - r); if (dx * dx + dy * dy > r * r) outside = 1; }
        else if (i >= w - r && j >= h - r){ int dx = i - (w - r), dy = j - (h - r); if (dx * dx + dy * dy > r * r) outside = 1; }
        if (outside) continue;
        volatile uint32_t *p = (volatile uint32_t *)(g_fb + (uint32_t)cy * g_pitch) + cx;
        int edge = (i == 0 || j == 0 || i == w - 1 || j == h - 1);
        if (fa > 0) *p = phone_blend(*p, fill, fa);
        if (edge && ba > 0) *p = phone_blend(*p, border, ba);
    }
}
static void fb_circle(int cx, int cy, int r, uint32_t c) {
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++)
        if (x * x + y * y <= r * r) fb_putpx(cx + x, cy + y, c);
}
// 放大 ASCII 文本 (8x16 字模 scale 倍)
static void fb_str_big(int x, int y, const char *s, uint32_t fg, int scale) {
    while (*s) {
        const unsigned char *g = fb_font8x16[(unsigned char)*s & 0x7F];
        for (int row = 0; row < 16; row++) {
            unsigned char bits = g[row];
            for (int col = 0; col < 8; col++) if (bits & (0x80 >> col))
                fb_fill(x + col * scale, y + row * scale, x + col * scale + scale - 1, y + row * scale + scale - 1, fg);
        }
        x += 8 * scale; s++;
    }
}
// ---- 状态栏 ----
static void draw_status_bar(void) {
    fb_str(22, 14, "09:41", PHONE_WHITE, 0xFF000000u);
    int rx = (int)g_fb_w - 22;
    // 电池 (最右)
    int bw = 22, bh = 11; rx -= bw + 3;
    fb_frame(rx, 16, bw, bh, PHONE_WHITE);
    fb_fill(rx + bw, 19, rx + bw + 2, 24, PHONE_WHITE);
    fb_fill(rx + 2, 18, rx + 2 + (bw - 4) * 78 / 100, 23, PHONE_WHITE);
    rx -= 10;
    // WiFi: 三层弧 + 中心点 (用横线近似)
    for (int k = 0; k < 3; k++) { int ww = 16 - k * 4; fb_hline(rx - ww / 2, rx + ww / 2, 22 + k * 3, PHONE_WHITE); }
    fb_putpx(rx, 32, PHONE_WHITE);
    rx -= 18;
    // 信号: 4 根递增竖条
    for (int k = 0; k < 4; k++) { int hh = 4 + k * 2; fb_fill(rx + k * 4, 26 - hh, rx + k * 4 + 2, 26, PHONE_WHITE); }
    rx -= 6;
    // 运营商 5G (右侧左对齐)
    fcn16_text(rx - fcn16_w("中国移动 5G"), 13, "中国移动 5G", PHONE_WHITE);
}
// ---- 时钟区 ----
static void draw_clock_block(void) {
    int x = 24, y = 80;
    fb_str_big(x, y, "09:41", PHONE_WHITE, 6);        // 96px 高
    fcn16_text(x, y + 104, "星期一 · 10 月 14 日", PHONE_DATE);
    // 天气行
    int wy = y + 134;
    fb_circle(x + 7, wy + 6, 5, 0xFFD54Fu);          // 太阳
    fb_hline(x - 1, x + 15, wy + 6, 0xFFD54Fu); fb_vline(x + 7, wy - 2, wy + 14, 0xFFD54Fu);
    fcn16_text(x + 22, wy, "22° 多云 · 空气质量优 · 适合户外", PHONE_WLINE);
    // 解锁行
    int uy = y + 158;
    fb_circle(x + 7, uy + 7, 6, PHONE_UNLCK);
    fcn16_text(x + 22, uy, "轻触指纹或面容解锁", PHONE_UNLCK);
}
// ---- 组件卡片 ----
static void draw_card_shell(int x, int y, int w, int h) {
    fb_rrect(x, y, w, h, 18, PHONE_WHITE, 31, PHONE_WHITE, 56);   // 填 12% / 描边 22%
}
static void draw_widget_grid(void) {
    int pad = 20, gap = 14, cw = ((int)g_fb_w - pad * 2 - gap) / 2, ch = 132;
    int x0 = pad, x1 = pad + cw + gap, y0 = 330, y1 = 330 + ch + gap;
    // 天气
    draw_card_shell(x0, y0, cw, ch);
    fcn16_text(x0 + 16, y0 + 16, "北京 · 星期三", PHONE_LBL);
    fb_circle(x0 + cw - 24, y0 + 23, 5, 0xFFD54Fu);
    fb_str_big(x0 + 16, y0 + 36, "22", PHONE_WHITE, 3);          // 48px
    fcn16_text(x0 + 16 + 2 * 24, y0 + 40, "°", PHONE_WHITE);
    fcn16_text(x0 + 16, y0 + 92, "最高 24° · 最低 15°", PHONE_WLINE);
    // 音乐
    draw_card_shell(x1, y0, cw, ch);
    fcn16_text(x1 + 16, y0 + 16, "正在播放", PHONE_LBL);
    fb_fill(x1 + cw - 26, y0 + 18, x1 + cw - 23, y0 + 28, PHONE_LBL);   // 音符符干
    fb_circle(x1 + cw - 24, y0 + 30, 3, PHONE_LBL);
    fcn16_text(x1 + 16, y0 + 46, "星河入梦", PHONE_WHITE);
    fcn16_text(x1 + 16, y0 + 68, "陈晓 · 单曲循环", PHONE_WLINE);
    int trx = x1 + 16, trw = cw - 32;
    fb_rrect(trx, y0 + ch - 18, trw, 4, 2, PHONE_WHITE, 36, 0, 0);
    fb_rrect(trx, y0 + ch - 18, trw * 62 / 100, 4, 2, PHONE_PUR, 255, 0, 0);
    // 日程
    draw_card_shell(x0, y1, cw, ch);
    fcn16_text(x0 + 16, y1 + 16, "今日日程", PHONE_LBL);
    fb_frame(x0 + cw - 30, y1 + 16, 12, 11, PHONE_LBL);            // 日历
    fb_hline(x0 + cw - 30, x0 + cw - 19, y1 + 20, PHONE_LBL);
    fcn16_text(x0 + 16, y1 + 42, "10:30 产品评审会", PHONE_WHITE);
    fcn16_text(x0 + 16, y1 + 62, "会议室 A3 · 1 小时", PHONE_WLINE);
    fcn16_text(x0 + 16, y1 + 84, "14:00 设计走查 · 线上", PHONE_WHITE);
    // 运动健康
    draw_card_shell(x1, y1, cw, ch);
    fcn16_text(x1 + 16, y1 + 16, "运动健康", PHONE_LBL);
    fb_circle(x1 + cw - 26, y1 + 22, 3, PHONE_LBL);               // 脚印
    fb_circle(x1 + cw - 19, y1 + 26, 3, PHONE_LBL);
    fcn16_text(x1 + 16, y1 + 44, "8,246 步", PHONE_WHITE);
    fcn16_text(x1 + 16, y1 + 66, "目标完成 82%", PHONE_WLINE);
    int hx = x1 + 16, hw = cw - 32;
    fb_rrect(hx, y1 + ch - 18, hw, 4, 2, PHONE_WHITE, 36, 0, 0);
    fb_rrect(hx, y1 + ch - 18, hw * 82 / 100, 4, 2, PHONE_GRN, 255, 0, 0);
}
// ---- 底部提示 ----
static void draw_bottom_hint(void) {
    int cx = (int)g_fb_w / 2;
    fb_hline(cx - 8, cx + 8, (int)g_fb_h - 40, PHONE_WLINE);   // 简单上尖号
    int tw = fcn16_w("上滑进入桌面 · 底部导航栏已隐藏");
    fcn16_text(cx - tw / 2, (int)g_fb_h - 30, "上滑进入桌面 · 底部导航栏已隐藏", PHONE_WLINE);
}
static void draw_phone_ui(void) {
    draw_gradient_bg();
    draw_status_bar();
    draw_clock_block();
    draw_widget_grid();
    draw_bottom_hint();
}
// 调度器演示节拍 (定时器 ISR 驱动, 与旧桌面一致; 此屏暂不展示其数据, 但保持调度器运行)
static void gui_tick_hook(void) { if (g_auto) sched_demo_tick(); }

// 串口退出检测: 输入 退出/quit/exit/q 回车即返回串口终端
static char g_quit_buf[32]; static int g_quit_len = 0;
static int str_eq_ignore(const char *a, const char *b) {
    while (*a && *b) { char ca = *a, cb = *b; if (ca >= 'A' && ca <= 'Z') ca += 32; if (cb >= 'A' && cb <= 'Z') cb += 32; if (ca != cb) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}
static void phone_serial_poll(void) {
    for (int guard = 0; guard < 64; guard++) {
        int c = plat_getc(); if (c < 0) break; if (c == 0) continue;
        if (c == '\n' || c == '\r') {
            g_quit_buf[g_quit_len] = 0;
            if (str_eq_ignore(g_quit_buf, "quit") || str_eq_ignore(g_quit_buf, "exit") ||
                str_eq_ignore(g_quit_buf, "退出") || (g_quit_len == 1 && (g_quit_buf[0] == 'q' || g_quit_buf[0] == 'Q')))
                g_gui_quit = 1;
            g_quit_len = 0;
        } else if (c == '\b' || c == 0x7F) { if (g_quit_len > 0) g_quit_len--; }
        else if (g_quit_len < 31) g_quit_buf[g_quit_len++] = (char)c;
    }
}

// ====================== 桌面 / 监控窗 (旧版, 已下线, 保留以备后用) ======================
static void draw_window(int x,int y,int w,int h,const char*title){
    fb_fill(x,y,x+w-1,y+h-1,C_WINBG); fb_frame(x,y,w,h,C_WINFRAME);
    fb_fill(x+1,y+1,x+w-2,y+23,C_TITLEBAR); fcn16_text(x+10,y+1,title,C_TITLETX);
    fb_fill(x+w-18,y+8,x+w-11,y+15,C_RED); fb_fill(x+w-32,y+8,x+w-25,y+15,C_YELLOW); fb_fill(x+w-46,y+8,x+w-39,y+15,C_GREEN);
}
static void draw_desktop(void){
    fb_fill(0,0,(int)g_fb_w-1,(int)g_fb_h-1,C_DESKTOP);
    fb_fill(0,0,(int)g_fb_w-1,30,C_TASKBAR);
    fb_hline(0,(int)g_fb_w-1,30,C_ACCENT); fb_hline(0,(int)g_fb_w-1,31,0x1B3A57u);
    fcn16_text(12,4,"IN OS  //  超级调度器图形控制台  (AArch64 / QEMU virt)",0xDCEBFAu);
    draw_window(mon_x,mon_y,mon_w,mon_h,"超级调度器监控  -  任务池 / 流水线 / 看门狗");
    draw_window(term_x,term_y,term_w,term_h,"终端  -  串口命令驱动超级调度器");
}

static const char*const legend_name[]={"等待","编译","翻译","缓存","转发","运行","完成","崩溃","卡死","重试"};
static const uint32_t legend_col[]={C_YELLOW,C_CYAN,C_CYAN2,C_BLUE,C_PURPLE,C_GREEN,C_GRAY,C_RED,C_ORANGE,C_PINK};

static void render_monitor(void){
    const sched_stats_t*st=sched_stats();
    int cx=mon_x+12, top=mon_y+24+6;
    static const char*labl[]={"任务创建","任务完成","崩溃恢复","重试排队"};
    static const char*labr[]={"卡死检测","转发 KB","快照 KB","活动任务"};
    uint32_t vl[]={(uint32_t)st->total_create,(uint32_t)st->total_finish,(uint32_t)st->total_crash,(uint32_t)st->total_retry};
    uint32_t vr[]={(uint32_t)st->total_stuck,(uint32_t)st->total_forward_byte/1024,(uint32_t)st->total_snap_byte/1024,(uint32_t)sched_count_active()};
    int rx=mon_x+mon_w/2;
    // 中文标签用 fcn16 透明渲染, 每帧先清背景; 行距 20 容纳 16px 中文字形
    for(int i=0;i<4;i++){int y=top+i*20;
        fb_fill(cx,y-2,mon_x+mon_w-12,y+19,C_WINBG);
        fcn16_text(cx,y,labl[i],C_DIM); fb_u32(cx+118,y+2,vl[i],C_TEXT,C_WINBG);
        fcn16_text(rx,y,labr[i],C_DIM);
        int e=rx+118+fb_u32(rx+118,y+2,vr[i],C_TEXT,C_WINBG); if(i==3)fb_str(e,y+2,"/64",C_DIM,C_WINBG);}
    int leg_y=top+4*20+2, lx=cx;
    fb_fill(cx,leg_y-2,mon_x+mon_w-12,leg_y+19,C_WINBG);
    for(int i=0;i<10;i++){if(lx+58>mon_x+mon_w-12)break; fb_fill(lx,leg_y+4,lx+7,leg_y+11,legend_col[i]); fcn16_text(lx+12,leg_y,legend_name[i],C_TEXT); lx+=58;}
    int map_y=leg_y+22;
    fb_fill(cx,map_y-2,mon_x+mon_w-12,map_y+19,C_WINBG);
    fcn16_text(cx,map_y,"任务池图",C_DIM); int map_x=cx+76;
    int cell=(mon_w-24-76)/MAX_TASK; if(cell>14)cell=14; if(cell<5)cell=5;
    for(int i=0;i<MAX_TASK;i++){int x=map_x+i*cell; fb_fill(x,map_y,x+cell-2,map_y+13,state_color(task_pool_peek(i)->state));}
    int hdr_y=map_y+22;
    fb_hline(cx,mon_x+mon_w-12,hdr_y-4,0x263445u);
    fb_fill(cx,hdr_y-2,mon_x+mon_w-12,hdr_y+19,C_WINBG);
    fcn16_text(cx,hdr_y,"槽位",C_DIM); fb_str(cx+56,hdr_y+2,"PID",C_DIM,C_WINBG); fcn16_text(cx+112,hdr_y,"状态",C_DIM);
    fcn16_text(cx+210,hdr_y,"优先级",C_DIM); fcn16_text(cx+292,hdr_y,"段号",C_DIM); fcn16_text(cx+356,hdr_y,"重试",C_DIM); fcn16_text(cx+430,hdr_y,"标志",C_DIM);
    fcn16_text(mon_x+mon_w-170,hdr_y,"自动:",C_DIM); fcn16_text(mon_x+mon_w-122,hdr_y,g_auto?"开":"关",g_auto?C_GREEN:C_GRAY); fcn16_text(mon_x+mon_w-96,hdr_y,"看门狗:开",C_GREEN);
    int list_y0=hdr_y+20, list_rows=(mon_y+mon_h-8-list_y0)/16, shown=0;
    for(int i=0;i<MAX_TASK&&shown<list_rows;i++){ task_t*t=task_pool_peek(i); if(t->state==TASK_IDLE)continue; int y=list_y0+shown*16; shown++;
        fb_fill(cx,y,mon_x+mon_w-12,y+15,C_WINBG);
        fb_u32(cx,y,(uint32_t)i,C_TEXT,C_WINBG); fb_u32(cx+56,y,t->pid,C_TEXT,C_WINBG);
        fb_str(cx+112,y,state_name(t->state),state_color(t->state),C_WINBG); fb_str(cx+210,y,prio_name(t->priority),C_TEXT,C_WINBG);
        fb_u32(cx+292,y,t->seg_id,C_TEXT,C_WINBG); fb_u32(cx+356,y,(uint32_t)t->retry_times,C_TEXT,C_WINBG);
        int fx=cx+430; if(t->is_timeout){fb_str(fx,y,"T",C_RED,C_WINBG);fx+=12;} if(t->is_stuck){fb_str(fx,y,"S",C_ORANGE,C_WINBG);fx+=12;} if(!t->is_timeout&&!t->is_stuck)fb_str(fx,y,"-",C_DIM,C_WINBG);
    }
    int y=list_y0+shown*16, yend=list_y0+list_rows*16-1; if(yend>=y)fb_fill(cx,y,mon_x+mon_w-12,yend,C_WINBG);
}

static void render_status(void){
    uint64_t ms=plat_tick_ms(); uint32_t s=(uint32_t)(ms/1000);
    uint32_t hh=s/3600, mm=(s/60)%60, ss=s%60;
    char b[64]; int n=0; const char*p="节拍 "; while(*p)b[n++]=*p++; n+=u32_str((uint32_t)sys_get_tick(),b+n);
    const char*q="  时长 "; while(*q)b[n++]=*q++;
    if(hh<10)b[n++]='0'; n+=u32_str(hh,b+n); b[n++]=':'; if(mm<10)b[n++]='0'; n+=u32_str(mm,b+n); b[n++]=':'; if(ss<10)b[n++]='0'; n+=u32_str(ss,b+n); b[n]=0;
    int w=fcn16_w(b); fb_fill((int)g_fb_w-w-24,0,(int)g_fb_w-12,28,C_TASKBAR); fcn16_text((int)g_fb_w-w-12,4,b,0xDCEBFAu);
}

// ====================== 文件资源管理器 (弹出覆盖层) ======================
// 中文界面, 弹出覆盖在桌面之上; 不挪动监控窗/终端窗, 故 run_gui 像素断言不变。
// 无鼠标驱动: 右上角「终端」按钮为视觉入口, 用命令 终端/关闭 激活返回终端。
static void fmgr_geom(int *x,int *y,int *w,int *h){
    *w=760; *h=470; *x=((int)g_fb_w-*w)/2; *y=70;
    if(*y<36)*y=36;          // 不压任务栏
}
static void render_filemgr(void){
    int x,y,w,h; fmgr_geom(&x,&y,&w,&h);
    draw_window(x,y,w,h,"文件资源管理器");

    // 右上角「终端」入口按钮 (红绿灯在 x+w-46..x+w-11, 按钮放其左侧)
    const char*btn="终端";
    int bw=fcn16_w(btn)+22, bh=18;
    int bx=x+w-bw-58, by=y+4;
    if(bx<x+120)bx=x+120;    // 安全钳位: 不压标题文字
    fb_fill(bx,by,bx+bw,by+bh,C_ACCENT);
    fb_frame(bx,by,bw+1,bh+1,0x6FCBFFu);
    fcn16_text(bx+(bw-fcn16_w(btn))/2,by+1,btn,0x0B1020u);

    // 列头
    int top=y+24+8;
    fcn16_text(x+16,top,"文件名",C_DIM);
    fcn16_text(x+w-120,top,"大小",C_DIM);
    fb_hline(x+12,x+w-12,top+20,0x263445u);

    // 文件列表 (枚举 RAM 盘; 每行先清背景再画, 防透明中文叠加发虚)
    int n=fs_file_count();
    int row_h=24, ly=top+28, row=0, list_bottom=y+h-28;
    if(n<=0){
        fb_fill(x+12,ly,x+w-12,ly+row_h-1,C_WINBG);
        fcn16_text(x+16,ly+4,"(RAM 盘为空 — 可在终端用 快照 等命令创建文件)",C_DIM);
    }else{
        for(int i=0;i<n;i++){
            char name[64]; int sz=0;
            if(fs_file_stat(i,name,&sz)!=0)continue;
            int ry=ly+row*row_h;
            if(ry+row_h>list_bottom)break;
            uint32_t rbg=(row&1)?0x182434u:C_WINBG;
            fb_fill(x+12,ry,x+w-12,ry+row_h-1,rbg);
            fcn16_text(x+16,ry+4,name,C_TEXT);
            char sb[24]; int len=u32_str((uint32_t)sz,sb);
            sb[len++]=' '; sb[len++]='B'; sb[len]=0;
            fb_str(x+w-120,ry+6,sb,C_CYAN2,rbg);
            row++;
        }
        int ey=ly+row*row_h;
        if(ey<list_bottom)fb_fill(x+12,ey,x+w-12,list_bottom-1,C_WINBG);   // 清未用行区防残留
    }

    // 底部提示栏
    int by2=y+h-24;
    fb_hline(x+12,x+w-12,by2-2,0x263445u);
    const char*hint="输入 关闭 或 终端 返回终端    共 ";
    fcn16_text(x+16,by2,hint,C_DIM);
    int cx=x+16+fcn16_w(hint);
    cx+=fb_u32(cx,by2+2,(uint32_t)n,C_CYAN2,C_WINBG);
    fcn16_text(cx,by2," 个文件",C_DIM);
}
// 命令执行/定时刷新后的统一渲染: 监控→状态栏→(覆盖层最后画, 保持最上层)
static void gui_post_exec_render(void){
    render_monitor(); render_status();
    if(g_fmgr_show)render_filemgr();
}

// ====================== GUI 终端命令 ======================
static int tokenize(char*buf,char*args[],int max){int n=0;char*p=buf;while(*p&&n<max){while(*p==' ')*p++=0;if(!*p)break;args[n++]=p;while(*p&&*p!=' ')p++;}if(*p)*p=0;return n;}
static int g_priv=0;   // B2: GUI 终端权限层 (0=用户层, 1=最高权限), 与串口终端一致
static void term_prompt(void){term_attrs(g_priv?"调度器# ":"调度器> ",4);}
static void gui_help(void){
    gprintf("================ 可用命令 ================\n");
    gprintf("  帮助 关于 统计 任务 时间 清屏 (help/about/stat/tasks/time/clear)\n");
    gprintf("  提权 / 降权     切换最高权限 / 回到用户层 (su / jiangquan)\n");
    gprintf("  ---- 以下命令需先[提权] ----\n");
    gprintf("  创建 <进程号> <段号> <优先级1-4>   (create)\n");
    gprintf("  运行 / 单步     批量调度 / 流水线推进一拍 (runall / step)\n");
    gprintf("  快照 <进程号> <十六进制地址> <长度> (snap)\n");
    gprintf("  恢复 / 看门狗 / 自动 / 停止 / 初始化 / 关机\n");
    gprintf("  剔除 <槽位> / 卡死 <槽位>   故障注入: 剔除模块/模拟死锁 (kill/hang)\n");
    gprintf("提示: 不会打中文可直接敲拼音/英文, 如 bangzhu、help、su;\n");
    gprintf("      也可输入英文后回车直接执行 (命令名支持中英双语别名)。\n");
}
static void gui_about(void){
    gprintf("==================================================\n");
    gprintf("  IN OS  (c) 2026  裸机微内核操作系统\n");
    gprintf("  AArch64 EL1 移植版 (ramfb 图形界面, QEMU virt 验证)\n");
    gprintf("  帧缓冲: %ux%u@32 XRGB8888  fb=0x%x pitch=%u\n",g_fb_w,g_fb_h,(uint32_t)(uintptr_t)g_fb,g_pitch);
    gprintf("  平台: PL011 串口, ARM 通用定时器, GICv2 抢占式调度 (100Hz)\n");
    gprintf("  核心: 超级调度器 (任务池 %d / 四级优先级 / 看门狗 / 自愈)\n",MAX_TASK);
    gprintf("  当前权限: %s\n", g_priv?"最高权限":"用户层");
    gprintf("==================================================\n");
}
static void gui_stat(void){
    const sched_stats_t*st=sched_stats();
    gprintf("================ 调度器统计 ================\n");
    gprintf("总创建:%u  总完成:%u  崩溃:%u  重试:%u  卡死:%u\n",(uint32_t)st->total_create,(uint32_t)st->total_finish,(uint32_t)st->total_crash,(uint32_t)st->total_retry,(uint32_t)st->total_stuck);
    gprintf("转发字节:%u  快照字节:%u  活动:%d/%d  节拍:%u  中断:%u\n",(uint32_t)st->total_forward_byte,(uint32_t)st->total_snap_byte,sched_count_active(),MAX_TASK,(uint32_t)sys_get_tick(),(uint32_t)plat_irq_count());
}
static void gui_tasks(void){
    int shown=0;
    gprintf("槽位  进程号  状态        优先级  段号  重试  标志\n");
    for(int i=0;i<MAX_TASK;i++){ task_t*t=task_pool_peek(i); if(!t||t->state==TASK_IDLE)continue; shown++;
        gprintf("槽位%-2d 进程号%-3u 状态%-8s 优先级%-3s 段号%-3u 重试%-2u",i,t->pid,cn_state(t->state),cn_prio((int)t->priority),t->seg_id,(uint32_t)t->retry_times);
        if(t->is_timeout)gprintf(" 超时"); if(t->is_stuck)gprintf(" 卡死"); gprintf("\n");
    }
    if(!shown)gprintf("(当前没有活动任务, 可在提权后用「创建」命令建立)\n");
}

// gui_tick_hook 已在上方「手机 UI」段定义 (定时器 ISR 驱动调度器, 此屏不展示数据但保持运行)
static void gui_irq(void){ gprintf("内核节拍=%u  中断计数=%u  (调度器由 CNTP 定时器 IRQ 驱动)\n",(uint32_t)sys_get_tick(),(uint32_t)plat_irq_count()); }

static void gui_exec(char*args[],int argc){
    if(argc==0)return; const char*cmd=args[0];
    // B2: 中文/拼音/英文别名 + fcn16 中文反馈 + 权限层 (与串口终端一致)
    if(cmd_is(cmd,"提权",AL_SU)){ g_priv=1; gprintfa(2,"已获得最高权限 (提示符 #)。可用「降权」退回用户层。\n"); return; }
    if(cmd_is(cmd,"降权",AL_EXIT)){ g_priv=0; gprintfa(2,"已回到用户层 (提示符 >)。\n"); return; }
    if(cmd_is(cmd,"帮助",AL_HELP)){gui_help();return;}
    if(cmd_is(cmd,"关于",AL_ABOUT)){gui_about();return;}
    if(cmd_is(cmd,"irq",AL_IRQ)){gui_irq();return;}
    // 文件资源管理器: 弹出/收起覆盖层 (无需提权)
    if(cmd_is(cmd,"文件",AL_FILE)){ g_fmgr_show=1; gprintf("[完成] 已打开文件资源管理器 (输入 关闭 或 终端 返回终端)\n"); return; }
    if(cmd_is(cmd,"关闭",AL_FMCLOSE)){
        if(g_fmgr_show){
            g_fmgr_show=0;
            draw_desktop(); render_monitor(); render_status(); term_redraw();   // 恢复被覆盖的桌面与终端文本
            gprintf("[完成] 已关闭文件资源管理器, 焦点返回终端\n");
        } else { gprintfa(3,"文件资源管理器未打开 (输入 文件 打开)\n"); }
        return;
    }
    if(cmd_need_admin(cmd) && !g_priv){ gprintfa(3,"权限不足: 「%s」需要最高权限, 请先执行 提权 (su)。\n",cmd); return; }
    if(cmd_is(cmd,"自动",AL_AUTO)){g_auto=1;gprintfa(2,"[完成] 自动演示流水线 已开启\n");return;}
    if(cmd_is(cmd,"停止",AL_STOP)){g_auto=0;gprintfa(2,"[完成] 自动演示流水线 已停止\n");return;}
    if(cmd_is(cmd,"单步",AL_STEP)){sched_pipeline_step();gprintf("[完成] 流水线推进一拍, 活动任务=%d\n",sched_count_active());return;}
    if(cmd_is(cmd,"清屏",AL_CLEAR)){term_clear();return;}
    if(cmd_is(cmd,"初始化",AL_INIT)){sched_init();gprintfa(2,"[完成] 调度器已初始化\n");return;}
    if(cmd_is(cmd,"创建",AL_CREATE)){ if(argc<4){gprintfa(3,"用法: 创建 <进程号> <段号> <优先级1-4>\n");return;} uint32_t pid=(uint32_t)katoi(args[1]),seg=(uint32_t)katoi(args[2]); int p=katoi(args[3]); if(p<1)p=1;if(p>4)p=4; unsigned char sample[64]; for(int i=0;i<64;i++)sample[i]=(unsigned char)i; int tid=sched_create_task(pid,(task_prio_t)p,seg,sample,64); if(tid>=0)gprintf("[完成] 槽位=%d 进程号=%u 段号=%u 优先级=%s\n",tid,pid,seg,cn_prio(p)); else gprintfa(3,"[错误] 任务池已满\n"); return; }
    if(cmd_is(cmd,"运行",AL_RUN)){int ok=sched_run_all();gprintf("[完成] %d 个任务已执行完毕\n",ok);return;}
    if(cmd_is(cmd,"快照",AL_SNAP)){ if(argc<4){gprintfa(3,"用法: 快照 <进程号> <十六进制地址> <长度>\n");return;} uint32_t pid=(uint32_t)katoi(args[1]),vaddr=(uint32_t)kstrtoul(args[2],16),len=(uint32_t)katoi(args[3]); int got=sched_snapshot(pid,vaddr,len); gprintf("[完成] 快照 进程号=%u 地址=0x%x 字节=%d\n",pid,vaddr,got); return; }
    if(cmd_is(cmd,"恢复",AL_RECV)){int n=sched_recover_crash();gprintf("[完成] 回收了 %d 个崩溃槽位\n",n);return;}
    if(cmd_is(cmd,"统计",AL_STAT)){gui_stat();return;}
    if(cmd_is(cmd,"任务",AL_TASKS)){gui_tasks();return;}
    if(cmd_is(cmd,"看门狗",AL_WDOG)){int s=sched_watchdog();gprintf("[完成] 看门狗扫描: 发现 %d 个卡死任务\n",s);return;}
    if(cmd_is(cmd,"剔除",AL_KILL)){ if(argc<2){gprintfa(3,"用法: 剔除 <槽位>\n");return;} int idx=katoi(args[1]); if(sched_kill_task(idx))gprintf("[完成] 已剔除槽位 %d (崩溃恢复)\n",idx); else gprintfa(3,"[错误] 槽位 %d 无运行模块\n",idx); return; }
    if(cmd_is(cmd,"卡死",AL_HANG)){ if(argc<2){gprintfa(3,"用法: 卡死 <槽位>\n");return;} int idx=katoi(args[1]); if(sched_hang_task(idx))gprintf("[完成] 已注入死锁: 槽位 %d (卡死检测)\n",idx); else gprintfa(3,"[错误] 槽位 %d 无运行模块\n",idx); return; }
    if(cmd_is(cmd,"echo",AL_ECHO)){for(int i=1;i<argc;i++){term_puts(args[i]);if(i<argc-1)term_putc(' ',0);}term_putc('\n',0);return;}
    if(cmd_is(cmd,"退出",AL_QUIT)){g_gui_quit=1;gprintfa(2,"[完成] 正在返回串口终端 (输入 启动UI 可再次进入图形界面)\n");return;}
    if(cmd_is(cmd,"关机",AL_HALT)){gprintfa(2,"[完成] 即将停机。\n");plat_halt();return;}
    gprintfa(3,"[错误] 未知命令: %s (输入 帮助 或 help 查看用法)\n",cmd);
}

static void gui_kb_drain(void){
    for(int guard=0;guard<64;guard++){
        int c=plat_getc(); if(c<0)break; if(c==0)continue;
        if(c==0x0A||c==0x0D){ term_putc('\n',0); g_in[g_in_len]=0; char*args[16]; int ac=tokenize(g_in,args,16); unsigned long _f=irq_save(); gui_exec(args,ac); gui_post_exec_render(); irq_restore(_f); g_in_len=0; term_prompt(); continue; }
        if(c==0x08||c==0x7F){ if(g_in_len>0){ do{ g_in_len--; term_putc('\b',0); }while(g_in_len>0 && ((unsigned char)g_in[g_in_len]&0xC0)==0x80);} continue; }
        if(c==0x1B){ while(g_in_len>0){g_in_len--;term_putc('\b',0);} continue; }
        if(c>=' '&&g_in_len<CLI_BUF_SIZE-1){ g_in[g_in_len++]=(char)c; term_putc((char)c,0); }   // 接受 UTF-8 中文 (0x80-0xFF)
    }
}

void gui_main(void){
    int rc=ramfb_init();
    if(rc!=0){ kprintf("[gui] ramfb init failed (rc=%d), falling back to serial CLI\n",rc); cli_main(); return; }
    g_fb=(volatile uint8_t*)(uintptr_t)FB_PHYS; g_fb_w=FB_W; g_fb_h=FB_H; g_pitch=FB_STRIDE; g_bppb=4; g_swaprb=0;
    kmemset((void*)g_fb,0,(uint64_t)g_pitch*g_fb_h);
    kprintf("[gui] ramfb ready: %ux%u@32 fb=0x%x (phone UI)\n",g_fb_w,g_fb_h,(uint32_t)FB_PHYS);

    sched_init();
    sched_install_tick_hook(gui_tick_hook);   // 调度器由定时器 ISR 驱动 (保持运行, 此屏暂不展示其数据)

    // 桌面钩子: 若已用「设为桌面」安装桌面管理器包, 先在 EL0 跑它 (输出到串口),
    // 再绘制默认手机 UI; 没设则直接用默认 UI。桌面包运行完会返回, 不占用图形循环。
    const char *desk = pkg_desktop_name();
    if (desk) {
        kprintf("[gui] 启动桌面管理器: %s (EL0 运行)...\n", desk);
        pkg_run(desk);
        kprintf("[gui] 桌面管理器已退出, 回退默认手机 UI\n");
    }

    draw_phone_ui();   // 540x960 竖屏: 渐变背景 + 状态栏 + 大时钟 + 2x2 组件 + 底部提示

    uint64_t last=plat_tick_ms();
    g_gui_quit = 0;
    while (!g_gui_quit) {
        phone_serial_poll();   // 串口输入 退出/quit/exit/q 回车 -> 返回串口终端
        uint64_t now=plat_tick_ms();
        if(now-last>=1000){
            last=now;
            // 静态锁屏: 暂不重绘 (保留节拍, 后续可接实时时钟/通知/应用屏)
        }
    }
    sched_install_tick_hook(0);   // 退出 GUI, 卸载 tick hook, 返回串口终端
}

// ---- 公开 framebuffer 接口 (供 widget/wm 绘图用) ----
int gui_fb_width(void)  { return (int)g_fb_w; }
int gui_fb_height(void) { return (int)g_fb_h; }
int gui_fb_ready(void)  { return (g_fb != 0); }

// 公开初始化: 从串口终端路径也能启动 framebuffer (供 wm 测试用)
int gui_fb_init(void) {
    if (g_fb) return 0;   // already ready
    int rc = ramfb_init();
    if (rc != 0) return rc;
    g_fb = (volatile uint8_t*)(uintptr_t)FB_PHYS;
    g_fb_w = FB_W; g_fb_h = FB_H; g_pitch = FB_STRIDE; g_bppb = 4; g_swaprb = 0;
    kmemset((void*)g_fb, 0, (uint64_t)g_pitch * g_fb_h);
    kprintf("[gui] fb ready: %ux%u@32\n", g_fb_w, g_fb_h);
    return 0;
}

void gui_fb_fill(int x0, int y0, int x1, int y1, uint32_t c) {
    fb_fill(x0, y0, x1, y1, c);
}
void gui_fb_putpx(int x, int y, uint32_t c) {
    fb_putpx(x, y, c);
}
void gui_fb_str(int x, int y, const char *s, uint32_t fg, uint32_t bg) {
    fb_str(x, y, s, fg, bg);
}
