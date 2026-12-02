#ifndef LIBRETRODEFS_H
#define LIBRETRODEFS_H 1

extern int retro_displaywidth;
extern int retro_displayheight;
extern int retro_frame_complete;

void retro_notify_damage(int x, int y, int w, int h);
void retro_setCursor(int hot_x, int hot_y);
void retro_flipCursor(void);
void retro_set_invert(int flag);
void retro_setMousePosition(int x, int y);
void retro_beep(int on, int freq);
void retro_shutdown_requested(void);
void process_Display_events(void *dsp);

#endif /* LIBRETRODEFS_H */
