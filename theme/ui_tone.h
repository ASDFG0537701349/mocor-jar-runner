/* Light / dark look of the custom apps. The apps are written with the dark palette; when the phone is in light mode every
 * colour goes through ui_light() (theme/night.c, fixed address, installed by theme/build_theme.py). */
#ifndef UI_TONE_H
#define UI_TONE_H
#if defined(JR_HOST) || defined(UI_NO_THEME)   /* UI_NO_THEME: a PAC without the theme stages (pac_build/build_stable.py) */
#define UI_DARK()   1
#define UI_LIGHT(c) (c)
#define UI_FONT(f, h) (f)
#else
#define UI_DARK()   (((unsigned (*)(void))0x88F5295Du)())
#define UI_LIGHT(c) ((unsigned short)((unsigned (*)(unsigned))0x88F52C11u)(c))
/* the chosen text size (theme/text_size.c, installed by pac_build/size_stage.py); h = height of the text box */
#define UI_FONT(f, h) (((unsigned (*)(unsigned, unsigned))0x88F52DC1u)((f), (unsigned)(h)))
#endif
/* Both settings are read once per paint (light / big in the app's state), not once per string */
#define UI_BIG()    (UI_FONT(10, 100) != 10)
#define UI_TONE(c)  (UI_DARK() ? (unsigned short)(c) : UI_LIGHT(c))      /* reads the setting: not for text drawn many times */
#define UI_COLOR(light, c) ((light) ? UI_LIGHT(c) : (unsigned short)(c))
static inline unsigned ui_size(unsigned big, unsigned font, unsigned h)      /* same rule as ui_font() in theme/text_size.c */
{
    unsigned f = font + 3;
    if (!big || h < 2) return font;
    if (f + 2 > h) f = h - 2;
    return f < font ? font : f;
}
#endif
