#ifndef JAR_MOCOR_API_H
#define JAR_MOCOR_API_H

#include <stdint.h>
#include <stddef.h>

#include "jr_pal.h"
typedef uint32_t SFS_HANDLE;
typedef uint32_t MMI_WIN_ID_T;

typedef struct { int16_t left, top, right, bottom; } GUI_RECT_T;
typedef struct { uint16_t *wstr_ptr; uint16_t wstr_len; uint16_t is_ucs2; } MMI_STRING_T;
typedef struct { uint32_t lcd_id, block_id; } GUI_LCD_DEV_INFO;
typedef struct { uint32_t font; uint16_t font_color, pad1; uint32_t align; uint32_t words[9]; } GUISTR_STYLE_T;
/* Verified in UserImg (FAT find fill @0x8856E3BA/0x8856E3D0): attr u16 @+0x14, length u32 @+0x18, name @+0x1C.
 * Firmware struct is 0x23C bytes; keep a larger buffer. */
typedef struct { uint8_t pad0[0x14]; uint16_t attr; uint16_t pad1; uint32_t length; uint16_t name[256]; uint8_t tail[0x80]; } SFS_FIND_DATA_T;
typedef struct { uint32_t msg_id, data; } MMI_WIN_TAB_ITEM_T;

#define FN_SCI_ALLOCA        ((void *(*)(uint32_t, const char *, uint32_t))(0x880A1D3Cu))
#define FN_SCI_FREE          ((void (*)(void *, const char *, uint32_t))(0x880A1D4Cu))

#define FN_MMK_CreateWin     ((MMI_WIN_ID_T (*)(const void *, void *))(0x88364011u))
#define FN_MMK_CloseWin      ((uint32_t (*)(MMI_WIN_ID_T))(0x8836674Fu))
#define FN_MMK_GetWinAddData ((void *(*)(MMI_WIN_ID_T))(0x883652D9u))
#define FN_MMK_IsFocusWin    ((uint32_t (*)(MMI_WIN_ID_T))(0x88365237u))
#define FN_MMK_PostMsg       ((uint32_t (*)(MMI_WIN_ID_T, uint32_t, void *, uint32_t))(0x8835B4F1u))
/* MMK timer as used by the games hub (device-verified): id = CreateWinTimer(win, ms, is_period, 0, 0);
 * expiry arrives as MSG_TIMER 0xF020. */
#define FN_MMK_CreateWinTimer ((uint8_t (*)(MMI_WIN_ID_T, uint32_t, uint32_t, uint32_t, uint32_t))(0x88B4ADB5u))
/* ARM veneer (call at the even address): system tick in ms; 449 firmware callers use it as ms. */
#define FN_SCI_GetTickCount  ((uint32_t (*)(void))(0x880A1D64u))
/* ARM veneers like the one above. date: u8 day, u8 month 1..12, u16 year, u8 weekday; time: u8 sec, min, hour */
#define FN_TM_GetSysDate     ((uint32_t (*)(void *))(0x880A1B2Cu))
#define FN_TM_GetSysTime     ((uint32_t (*)(void *))(0x880A1B34u))
#define FN_MMK_StopTimer     ((uint32_t (*)(uint8_t))(0x88B4ADF3u))

#define FN_GUIWIN_SetTitleDisplay   ((void (*)(MMI_WIN_ID_T, uint32_t))(0x88B4A60Du))
#define FN_GUIWIN_SetSoftkeyDisplay ((void (*)(MMI_WIN_ID_T, uint32_t, uint32_t))(0x88B4A611u))
#define FN_GUIWIN_SetStbState       ((void (*)(MMI_WIN_ID_T))(0x88B4A671u))
#define FN_MMIDEFAULT_AllowTurnOffBackLight ((void (*)(uint32_t))(0x885F44EFu))

#define FN_GUILCD_GetPixelFormat ((uint32_t (*)(const GUI_LCD_DEV_INFO *))(0x88090C19u))
#define FN_GUILCD_GetLayerInfo   ((uint32_t (*)(const GUI_LCD_DEV_INFO *, uint32_t *, uint32_t *, uint32_t *, void **))(0x88B4BD2Du))
#define FN_GUILCD_InvalidateRect ((void (*)(const GUI_LCD_DEV_INFO *, GUI_RECT_T))(0x882EC081u))

#define FN_GUISTR_STYLE_Init     ((void (*)(GUISTR_STYLE_T *, uint32_t, uint32_t, uint16_t))(0x8833C681u))
#define FN_GUISTR_DrawTextInRect ((void (*)(const GUI_LCD_DEV_INFO *, const GUI_RECT_T *, const GUI_RECT_T *, const MMI_STRING_T *, const GUISTR_STYLE_T *, uint32_t, int32_t))(0x880B6E97u))

#define FN_SFS_CreateFile    ((SFS_HANDLE (*)(const uint16_t *, uint32_t, uint32_t, uint32_t))(0x885D4403u))
/* 0x885D4E1D takes only the handle ("SFS FAT handler = %x") = CloseFile. NOTE: firmware_map.md lists
 * 0x885D45B5 as CloseFile, but that one takes a path (allocates 0x208 and copies a name). */
#define FN_SFS_CloseFile     ((uint32_t (*)(SFS_HANDLE))(0x885D4E1Du))
#define FN_SFS_WriteFile     ((uint32_t (*)(SFS_HANDLE, const void *, uint32_t, uint32_t *, void *))(0x885D4EA7u))
#define FN_SFS_DeleteFile    ((uint32_t (*)(const uint16_t *, void *))(0x885D4697u))
#define FN_SFS_ReadFile      ((uint32_t (*)(SFS_HANDLE, void *, uint32_t, uint32_t *, void *))(0x885D4E4Fu))
#define FN_SFS_SetFilePointer ((uint32_t (*)(SFS_HANDLE, int64_t, uint32_t))(0x885D4F3Bu))
#define FN_SFS_FindFirstFile ((SFS_HANDLE (*)(const uint16_t *, SFS_FIND_DATA_T *))(0x885D5041u))
#define FN_SFS_FindNextFile  ((uint32_t (*)(SFS_HANDLE, SFS_FIND_DATA_T *))(0x885D5341u))
#define FN_SFS_FindClose     ((uint32_t (*)(SFS_HANDLE))(0x885D537Fu))

extern const GUI_LCD_DEV_INFO k_lcd_dev_main;
#define LCD_DEV_MAIN (&k_lcd_dev_main)

#define SFS_MODE_READ_EXIST    0x31u /* READ | OPEN_EXISTING */
#define SFS_MODE_WRITE_CREATE  0x22u /* WRITE | CREATE_ALWAYS */
#define SFS_SEEK_BEGIN         0u
#define SFS_ATTR_DIR           0x10u

#define MSG_OPEN_WINDOW        0xF021u
#define MSG_CLOSE_WINDOW       0xF022u
#define MSG_LOSE_FOCUS         0xF023u
#define MSG_FULL_PAINT         0xF024u
#define MSG_GET_FOCUS          0xF025u
#define MSG_TIMER              0xF020u

#define KEY_UP                 0x01u
#define KEY_DOWN               0x02u
#define KEY_LEFT               0x03u
#define KEY_RIGHT              0x04u
#define KEY_LSK                0x05u
#define KEY_0                  0x07u
#define KEY_1                  0x08u
#define KEY_2                  0x09u
#define KEY_3                  0x0Au
#define KEY_4                  0x0Bu
#define KEY_5                  0x0Cu
#define KEY_6                  0x0Du
#define KEY_7                  0x0Eu
#define KEY_8                  0x0Fu
#define KEY_9                  0x10u
#define KEY_STAR               0x11u
#define KEY_HASH               0x12u
#define KEY_OK                 0x16u
#define KEY_RSK                0x17u
#define KEY_RED                0x18u
#define KEY_WEB                0x1Bu

#define ALIGN_LEFT_VMID        6u
#define ALIGN_RIGHT_VMID       7u
#define ALIGN_CENTER_VMID      8u
#define GUISTR_STATE_STD       0x19u


#ifdef JR_SIM
#include "host/sim_api.h"
#endif

#endif
