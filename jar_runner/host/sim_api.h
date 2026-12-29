/* Host replacements for the firmware calls used by jar_ui.c (JR_SIM build, see sim.c). */
#ifndef SIM_API_H
#define SIM_API_H
#undef FN_MMK_CreateWin
#undef FN_MMK_CloseWin
#undef FN_MMK_GetWinAddData
#undef FN_MMK_IsFocusWin
#undef FN_MMK_PostMsg
#undef FN_MMK_CreateWinTimer
#undef FN_SCI_GetTickCount
#undef FN_MMK_StopTimer
#undef FN_GUIWIN_SetTitleDisplay
#undef FN_GUIWIN_SetSoftkeyDisplay
#undef FN_GUIWIN_SetStbState
#undef FN_MMIDEFAULT_AllowTurnOffBackLight
#undef FN_GUILCD_GetPixelFormat
#undef FN_GUILCD_GetLayerInfo
#undef FN_GUILCD_InvalidateRect
#undef FN_GUISTR_STYLE_Init
#undef FN_GUISTR_DrawTextInRect
#undef FN_SFS_FindFirstFile
#undef FN_SFS_FindNextFile
#undef FN_SFS_FindClose
#undef LCD_DEV_MAIN
#define LCD_DEV_MAIN ((const GUI_LCD_DEV_INFO *)0)
MMI_WIN_ID_T sim_CreateWin(const void *tab, void *add);
uint32_t sim_CloseWin(MMI_WIN_ID_T w);
void *sim_AddData(MMI_WIN_ID_T w);
uint32_t sim_IsFocus(MMI_WIN_ID_T w);
uint32_t sim_PostMsg(MMI_WIN_ID_T w, uint32_t m, void *p, uint32_t n);
uint8_t sim_Timer(MMI_WIN_ID_T w, uint32_t ms, uint32_t per, uint32_t a, uint32_t b);
uint32_t sim_StopTimer(uint8_t id);
uint32_t sim_LayerInfo(const GUI_LCD_DEV_INFO *d, uint32_t *st, uint32_t *w, uint32_t *h, void **fb);
void sim_Text(const GUI_RECT_T *r, const MMI_STRING_T *s, const GUISTR_STYLE_T *st);
SFS_HANDLE sim_FindFirst(const uint16_t *pat, SFS_FIND_DATA_T *fd);
uint32_t sim_FindNext(SFS_HANDLE h, SFS_FIND_DATA_T *fd);
uint32_t sim_FindClose(SFS_HANDLE h);
extern int sim_bpp32, sim_light;
#define FN_MMK_CreateWin sim_CreateWin
#define FN_MMK_CloseWin sim_CloseWin
#define FN_MMK_GetWinAddData sim_AddData
#define FN_MMK_IsFocusWin sim_IsFocus
#define FN_MMK_PostMsg sim_PostMsg
#define FN_MMK_CreateWinTimer sim_Timer
#define FN_SCI_GetTickCount pal_ticks
#define FN_MMK_StopTimer sim_StopTimer
#define FN_GUIWIN_SetTitleDisplay(w, x) ((void)(w))
#define FN_GUIWIN_SetSoftkeyDisplay(w, x, y) ((void)(w))
#define FN_GUIWIN_SetStbState(w) ((void)(w))
#define FN_MMIDEFAULT_AllowTurnOffBackLight(x) ((void)(sim_light = (int)(x)))
#define FN_GUILCD_GetPixelFormat(d) (sim_bpp32 ? 0u : 1u)
#define FN_GUILCD_GetLayerInfo sim_LayerInfo
#define FN_GUILCD_InvalidateRect(d, r) ((void)(r))
#define FN_GUISTR_STYLE_Init(st, al, fo, co) ((st)->align = (al), (st)->font = (fo), (st)->font_color = (uint16_t)(co))
#define FN_GUISTR_DrawTextInRect(d, r, c, s, st, x, y) sim_Text(r, s, st)
#define FN_SFS_FindFirstFile sim_FindFirst
#define FN_SFS_FindNextFile sim_FindNext
#define FN_SFS_FindClose sim_FindClose
#endif
