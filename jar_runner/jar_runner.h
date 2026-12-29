#ifndef JAR_RUNNER_H
#define JAR_RUNNER_H

#include "mocor_api.h"
#include "jvm.h"

#define LCD_W       240
#define LCD_H       320
#define STATUS_H    18
#define JAR_MAGIC   0x4A52554Eu /* "JRUN" */
#define WIN_ID_JAR  0x003300EAu

#define JR_TICK_MS      30u      /* longest wait between VM ticks */
#define JR_TICK_MIN_MS  5u       /* shortest wait: leaves room for key messages */
#define JR_TICK_STEPS   2000000u /* bytecode cap per tick; the real limit is JR_TICK_WALL (22 ms, jvm.h) */

#define RGB565(r,g,b) ((u16)((((r)&0xF8)<<8)|(((g)&0xFC)<<3)|(((b)&0xF8)>>3)))

/* Unified Dark Obsidian + Cyan/Gold palette (matches Music Player, Icons, Boot/Shutdown) */
#define JR_BG       RGB565(6, 32, 31)     /* #06201F -> light #F3FAF5 */
#define JR_BAR      RGB565(3, 40, 38)     /* #032826 -> light #DCE7E1 */
#define JR_BAR2     RGB565(31, 79, 74)    /* #1F4F4A -> light #BCDCD3 */
#define JR_CARD     RGB565(10, 54, 51)    /* #0A3633 -> light #FFFFFF */
#define JR_CARD_HI  RGB565(13, 74, 69)    /* #0D4A45 -> light #B4E2D8 */
#define JR_INK      RGB565(228, 245, 239) /* #E4F5EF -> light #08302E */
#define JR_INK_HI   RGB565(255, 255, 255) /* -> light #082420 */
#define JR_SUB      RGB565(163, 199, 191) /* #A3C7BF -> light #3C5F5B */
#define JR_SUB_HI   RGB565(198, 236, 226) /* -> light #006B61 */
#define JR_ACCENT   RGB565(127, 224, 205) /* #7FE0CD -> light #006B61 */
#define JR_STRIP    RGB565(31, 79, 74)    /* #1F4F4A -> light #BCDCD3 */
#define JR_SCROLL   RGB565(172, 172, 172) /* -> light #606060 */
#define JR_INPUT    RGB565(4, 48, 46)     /* -> light #D0ECE8 */
#define JR_INPUT_B  RGB565(24, 148, 134)  /* -> light #089C88 */
#define JR_POP      RGB565(8, 44, 42)     /* -> light #E8F0E8 */
#define JR_ERR      RGB565(196, 44, 44)

#define MAX_JARS        256
#define ROWS_VISIBLE    5
#define RECENT_CNT      3
#define MAX_STATE       64

typedef struct {
    u16 *path;          /* heap, 0-terminated */
    u16 plen;
    u16 fname[40];
    u16 flen;
    u16 title[40];
    u16 tlen;
    u32 size_bytes;
    u32 hash;           /* of the path: key into the state file */
    u32 seq;            /* play counter value when last played, 0 = never */
    u16 *icon_pix;
    u8  *icon_alpha;
    u16 icon_w, icon_h;
    u8  view;           /* V_* */
    u8  meta_loaded;
} JarFileInfo;

enum { V_AUTO, V_ORIG, V_FULL, V_CNT };                    /* how a small-screen game is shown */
enum { M_LIST, M_RUN, M_LOAD, M_PAUSE, M_OPTS, M_INFO, M_CONFIRM, M_ERROR, M_RENAME };
enum { O_PLAY, O_RENAME, O_PIN, O_VIEW, O_INFO, O_DELSAVE, O_DELAPP, O_CNT };   /* lines of the options menu */
enum { CF_SAVES = 1, CF_GAME = 2 };                        /* what M_CONFIRM is about to delete */
enum { TOAST_NONE, TOAST_NOSAVE, TOAST_SAVEDEL, TOAST_GAMEDEL, TOAST_DELFAIL, TOAST_RENAMED, TOAST_NAMEBACK };

#define NAME_MAX_CH 30
typedef struct { u32 hash, seq; u8 view, pin, nlen, pad; u16 name[NAME_MAX_CH]; } StateEnt;   /* name: given by the user, nlen 0 = none */
typedef struct { u32 magic, seq, cnt; StateEnt e[MAX_STATE]; } JarState;   /* E:\jrun_state.dat */

typedef struct {        /* details screen */
    u16 vendor[40], version[16];
    u16 vlen, rlen;
    u32 saves, save_bytes;
} JarDetails;

typedef struct {
    u32 magic;
    MMI_WIN_ID_T win;
    void *fb;
    u32 stride, lw, lh;
    u8  bpp32, light, big;
    u8  timer_id;
    u8  mode;           /* M_* */
    u8  msel;           /* selected line of the options / pause / confirm menu */
    u8  confirm;        /* CF_* */
    u8  toast;
    u8  more;           /* more than MAX_JARS files (or a path too long): some are not listed */
    u8  was_full;       /* the last frame drawn covered the status bar area */
    u16 jar_cnt, jar_cap;
    u16 sel, top;       /* positions in order[] */
    JarFileInfo *jars;
    u16 order[MAX_JARS];
    JarState st;
    u16 ed[NAME_MAX_CH];    /* rename editor */
    u8  ed_n, ed_mode, ed_key, ed_idx;
    u32 ed_time;
    JarDetails info;
    JErr err;
    Jvm *vm;
    u32 ticks;          /* timer ticks since start */
    u32 frames;         /* frames the game presented */
    u32 last_ms;        /* SCI tick at the previous timer tick */
    u8  hk[8];          /* raw keys currently held (0 = free slot) */
    u32 ht[8];          /* SCI tick of the last event for hk[i] */
} JarApp;

void JarRunner_Open(void);

#endif
