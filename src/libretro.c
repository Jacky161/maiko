#include "version.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "libretro.h"
#include "libretrodefs.h"
#include "emlglob.h"
#include "adr68k.h"
#include "stack.h"
#include "retmacro.h"
#include "lispemul.h"
#include "lspglob.h"
#include "lsptypes.h"
#include "lispmap.h"
#include "ifpage.h"
#include "iopage.h"
#include "byteswapdefs.h"
#include "commondefs.h"
#include "dirdefs.h"
#include "display.h"
#include "initdspdefs.h"
#include "initkbddefs.h"
#include "initsoutdefs.h"
#include "keyboard.h"
#include "keyeventdefs.h"
#include "ldsoutdefs.h"
#include "maindefs.h"
#include "miscstat.h"
#include "storagedefs.h"
#include "timerdefs.h"
#include "unixcommdefs.h"
#include "xcdefs.h"

#define RETRO_SAMPLE_RATE 44100
#define RETRO_FPS 60
#define RETRO_SAMPLES_PER_Frame (RETRO_SAMPLE_RATE / RETRO_FPS)
#define RETRO_FRAME_SLICE_USEC 12000ULL
#define RETRO_MAX_TICKS_PER_FRAME 25

extern int KBDEventFlg;
extern DLword *EmKbdAd068K, *EmKbdAd168K, *EmKbdAd268K, *EmKbdAd368K, *EmKbdAd468K, *EmKbdAd568K,
    *EmRealUtilin68K;
extern DLword *EmCursorBitMap68K;
extern DLword *EmCursorX68K, *EmCursorY68K;
extern DLword *EmMouseX68K, *EmMouseY68K;
extern DLword *CTopKeyevent;
extern int URaid_req;
extern LispPTR *KEYBUFFERING68k;
extern LispPTR *CLastUserActionCell68k;
extern char sysout_name[];
extern unsigned sysout_size;
extern int please_fork;
extern int for_makeinit;
extern fd_set LispReadFds;
extern unsigned LispDisplayRequestedWidth, LispDisplayRequestedHeight;
extern const char *MaikoGitVersion;

/* bits within the EmRealUtilin word */
#define KEYSET_LEFT 8
#define KEYSET_LEFTMIDDLE 9
#define KEYSET_MIDDLE 10
#define KEYSET_RIGHTMIDDLE 11
#define KEYSET_RIGHT 12
/* Mouse buttons */
#define MOUSE_LEFT 13
#define MOUSE_RIGHT 14
#define MOUSE_MIDDLE 15

static const DLword bitmask[16] = {
    1 << 15, 1 << 14, 1 << 13, 1 << 12, 1 << 11, 1 << 10, 1 << 9, 1 << 8,
    1 << 7,  1 << 6,  1 << 5,  1 << 4,  1 << 3,  1 << 2,  1 << 1, 1 << 0
};

/* Libretro callbacks */
static retro_environment_t environ_cb = NULL;
static retro_video_refresh_t video_cb = NULL;
static retro_audio_sample_t audio_cb = NULL;
static retro_audio_sample_batch_t audio_batch_cb = NULL;
static retro_input_poll_t input_poll_cb = NULL;
static retro_input_state_t input_state_cb = NULL;

/* Display state */
int retro_displaywidth = 1024;
int retro_displayheight = 768;
int retro_frame_complete = 0;

static uint32_t *retro_framebuffer = NULL;
static uint32_t retro_foreground_color = 0x00000000U;
static uint32_t retro_background_color = 0x00FFFFFFU;
static uint32_t retro_foreground = 0x00000000U;
static uint32_t retro_background = 0x00FFFFFFU;

static int display_update_needed = 0;
static int min_x = INT_MAX;
static int min_y = INT_MAX;
static int max_x = 0;
static int max_y = 0;

/* Cursor state */
static int cursor_hot_x = 0;
static int cursor_hot_y = 0;
static int prev_cursor_x = 0;
static int prev_cursor_y = 0;
static int prev_cursor_drawn = 0;

/* Input state */
static int retro_vm_initialized = 0;
static int retro_input_polled = 0;
static int retro_frame_ticks = 0;
static uint64_t retro_frame_start_usec = 0;

static int mouse_x = 512;
static int mouse_y = 384;
static int last_mouse_x = -1;
static int last_mouse_y = -1;
static int last_mouse_left = 0;
static int last_mouse_middle = 0;
static int last_mouse_right = 0;

/* Audio / Beep state */
static int beep_active = 0;
static int beep_freq = 440;
static unsigned int beep_phase = 0;

/* Keyboard event queue */
#define KBD_QUEUE_SIZE 256
struct kbd_event_entry {
  unsigned keycode;
  int down;
};
static struct kbd_event_entry kbd_queue[KBD_QUEUE_SIZE];
static unsigned kbd_queue_head = 0;
static unsigned kbd_queue_tail = 0;

/* Keymap from libretro RETROK_* to Maiko Sun/Lisp keycodes */
/* clang-format off */
static const int retro_keymap[] = {
  0, RETROK_5,
  1, RETROK_4,
  2, RETROK_6,
  3, RETROK_e,
  4, RETROK_7,
  5, RETROK_d,
  6, RETROK_u,
  7, RETROK_v,
  8, RETROK_RIGHTPAREN, 8, RETROK_0,
  9, RETROK_k,
  10, RETROK_MINUS,
  11, RETROK_p,
  12, RETROK_SLASH,
  13, RETROK_KP_PERIOD,
  14, RETROK_SCROLLOCK,
  15, RETROK_BACKSPACE,
  16, RETROK_3,
  17, RETROK_2,
  18, RETROK_w,
  19, RETROK_q,
  20, RETROK_s,
  21, RETROK_a,
  22, RETROK_LEFTPAREN, 22, RETROK_9,
  23, RETROK_i,
  24, RETROK_x,
  25, RETROK_o,
  26, RETROK_l,
  27, RETROK_COMMA,
  28, RETROK_QUOTE,
  29, RETROK_RIGHTBRACKET,
  31, RETROK_LALT,
  32, RETROK_1,
  33, RETROK_ESCAPE,
  34, RETROK_TAB,
  35, RETROK_f,
  36, RETROK_LCTRL,
  37, RETROK_c,
  38, RETROK_j,
  39, RETROK_b,
  40, RETROK_z,
  41, RETROK_LSHIFT,
  42, RETROK_PERIOD,
  43, RETROK_SEMICOLON, 43, RETROK_COLON,
  44, RETROK_RETURN,
  45, RETROK_BACKQUOTE,
  46, RETROK_DELETE,
  47, RETROK_RCTRL,
  48, RETROK_r,
  49, RETROK_t,
  50, RETROK_g,
  51, RETROK_y,
  52, RETROK_h,
  53, RETROK_8,
  54, RETROK_n,
  55, RETROK_m,
  56, RETROK_CAPSLOCK,
  57, RETROK_SPACE,
  58, RETROK_LEFTBRACKET,
  59, RETROK_EQUALS,
  60, RETROK_RSHIFT,
  61, RETROK_F11, 61, RETROK_PAUSE,
  62, RETROK_HOME,
  63, RETROK_PAGEUP,
  64, RETROK_KP_EQUALS,
  65, RETROK_KP_DIVIDE,
  66, RETROK_F7,
  67, RETROK_F4,
  68, RETROK_F5,
  69, RETROK_KP2, 69, RETROK_DOWN,
  70, RETROK_KP3, 70, RETROK_PAGEDOWN,
  76, RETROK_KP_ENTER,
  80, RETROK_F9,
  81, RETROK_KP7,
  82, RETROK_KP8, 82, RETROK_UP,
  83, RETROK_KP9,
  84, RETROK_KP4, 84, RETROK_LEFT,
  85, RETROK_KP5,
  86, RETROK_LMETA,
  87, RETROK_KP6, 87, RETROK_RIGHT,
  88, RETROK_RMETA, 88, RETROK_RALT,
  89, RETROK_INSERT,
  90, RETROK_END,
  91, RETROK_F12,
  92, RETROK_PRINT,
  93, RETROK_MODE,
  94, RETROK_KP1,
  95, RETROK_KP_MULTIPLY,
  96, RETROK_KP_MINUS,
  97, RETROK_HELP, 97, RETROK_F1,
  98, RETROK_KP0,
  99, RETROK_F2,
  100, RETROK_F3,
  101, RETROK_F6,
  102, RETROK_KP_PLUS,
  104, RETROK_F8,
  105, RETROK_BACKSLASH,
  106, RETROK_F10,
  -1, -1
};
/* clang-format on */

static uint64_t get_time_usec(void) {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return ((uint64_t)tv.tv_sec * 1000000ULL) + (uint64_t)tv.tv_usec;
}

static int map_retro_key(unsigned k) {
  for (int i = 0; retro_keymap[i] != -1; i += 2) {
    if ((unsigned)retro_keymap[i + 1] == k) return retro_keymap[i];
  }
  return -1;
}

void DoRing(void) {
  DLword w, r;
  KBEVENT *kbevent;

  if (EmKbdAd268K == NULL || CTopKeyevent == NULL) return;

  if (((*EmKbdAd268K) & 2113) == 0) { /* Ctrl-shift-NEXT */
    error("******  EMERGENCY Interrupt ******");
    *EmKbdAd268K = KB_ALLUP;
    ((RING *)CTopKeyevent)->read = 0;
    ((RING *)CTopKeyevent)->write = MINKEYEVENT;
  } else if (((*EmKbdAd268K) & 2114) == 0) { /* Ctrl-Shift-DEL */
    *EmKbdAd268K = KB_ALLUP;
    URaid_req = T;
    ((RING *)CTopKeyevent)->read = 0;
    ((RING *)CTopKeyevent)->write = MINKEYEVENT;
  }

  r = RING_READ(CTopKeyevent);
  w = RING_WRITE(CTopKeyevent);

  if (r == w) /* event queue FULL */
    goto KBnext;

  kbevent = (KBEVENT *)(CTopKeyevent + w);
  kbevent->W0 = *EmKbdAd068K;
  kbevent->W1 = *EmKbdAd168K;
  kbevent->W2 = *EmKbdAd268K;
  kbevent->W3 = *EmKbdAd368K;
  kbevent->W4 = *EmKbdAd468K;
  kbevent->W5 = *EmKbdAd568K;
  kbevent->WU = *EmRealUtilin68K;

  if (r == 0) /* Queue was empty */
    ((RING *)CTopKeyevent)->read = w;
  if (w >= MAXKEYEVENT)
    ((RING *)CTopKeyevent)->write = MINKEYEVENT;
  else
    ((RING *)CTopKeyevent)->write = w + KEYEVENTSIZE;

KBnext:
  if (KEYBUFFERING68k != NULL && *KEYBUFFERING68k == NIL) *KEYBUFFERING68k = ATOM_T;
}

void retro_notify_damage(int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  if (x < 0) {
    w += x;
    x = 0;
  }
  if (y < 0) {
    h += y;
    y = 0;
  }
  if (w <= 0 || h <= 0) return;
  if (x >= retro_displaywidth || y >= retro_displayheight) return;

  int x2 = x + w;
  int y2 = y + h;
  if (x2 > retro_displaywidth) x2 = retro_displaywidth;
  if (y2 > retro_displayheight) y2 = retro_displayheight;

  if (x < min_x) min_x = x;
  if (y < min_y) min_y = y;
  if (x2 > max_x) max_x = x2;
  if (y2 > max_y) max_y = y2;
  display_update_needed = 1;
}

void retro_setCursor(int hot_x, int hot_y) {
  cursor_hot_x = hot_x;
  cursor_hot_y = 15 - hot_y;
  if (EmCursorX68K != NULL && EmCursorY68K != NULL) {
    retro_notify_damage((int)(short)(*EmCursorX68K) - cursor_hot_x,
                        (int)(short)(*EmCursorY68K) - cursor_hot_y,
                        CURSORWIDTH, CURSORHEIGHT);
  }
}

void retro_flipCursor(void) {
  if (EmCursorX68K != NULL && EmCursorY68K != NULL) {
    retro_notify_damage((int)(short)(*EmCursorX68K) - cursor_hot_x,
                        (int)(short)(*EmCursorY68K) - cursor_hot_y,
                        CURSORWIDTH, CURSORHEIGHT);
  }
}

void retro_set_invert(int flag) {
  if (flag) {
    retro_foreground = retro_background_color;
    retro_background = retro_foreground_color;
  } else {
    retro_foreground = retro_foreground_color;
    retro_background = retro_background_color;
  }
  retro_notify_damage(0, 0, retro_displaywidth, retro_displayheight);
}

void retro_setMousePosition(int x, int y) {
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x >= retro_displaywidth) x = retro_displaywidth - 1;
  if (y >= retro_displayheight) y = retro_displayheight - 1;
  mouse_x = x;
  mouse_y = y;
  last_mouse_x = x;
  last_mouse_y = y;
  if (EmCursorX68K != NULL && EmMouseX68K != NULL) {
    *EmCursorX68K = (*((DLword *)EmMouseX68K)) = (short)(mouse_x & 0xFFFF);
  }
  if (EmCursorY68K != NULL && EmMouseY68K != NULL) {
    *EmCursorY68K = (*((DLword *)EmMouseY68K)) = (short)(mouse_y & 0xFFFF);
  }
}

void retro_beep(int on, int freq) {
  beep_active = on ? 1 : 0;
  if (freq > 20 && freq < 20000) {
    beep_freq = freq;
  }
}

void retro_shutdown_requested(void) {
  retro_frame_complete = 1;
  Irq_Stk_End = Irq_Stk_Check = 0;
  if (environ_cb != NULL) {
    environ_cb(RETRO_ENVIRONMENT_SHUTDOWN, NULL);
  }
}

static void retro_bitblt_to_buffer(int _x, int _y, int _w, int _h) {
  if (retro_framebuffer == NULL || DisplayRegion68k == NULL) return;
  DLword *src = DisplayRegion68k;
  const int bitsperword = 8 * (int)sizeof(DLword);
  int sourcepitchwords = retro_displaywidth / bitsperword;
  int xstart = _x / bitsperword;
  int xlimit = (_x + _w + bitsperword - 1) / bitsperword;
  if (xstart < 0) xstart = 0;
  if (xlimit > sourcepitchwords) xlimit = sourcepitchwords;
  if (_y < 0) _y = 0;
  if (_y + _h > retro_displayheight) _h = retro_displayheight - _y;
  if (_h <= 0 || xstart >= xlimit) return;

  int ystart = _y * sourcepitchwords;
  int ylimit = (_y + _h) * sourcepitchwords;
  int dy = _y * retro_displaywidth;

  for (int sy = ystart; sy < ylimit; sy += sourcepitchwords, dy += retro_displaywidth) {
    int dx = xstart * bitsperword;
    for (int sx = xstart; sx < xlimit; sx++, dx += bitsperword) {
      DLword srcw = GETBASEWORD(src, sy + sx);
      for (int b = 0; b < bitsperword; b++) {
        retro_framebuffer[dy + dx + b] = (srcw & bitmask[b]) ? retro_foreground : retro_background;
      }
    }
  }
}

static void retro_update_display(void) {
  if (retro_framebuffer == NULL || DisplayRegion68k == NULL) return;

  if (prev_cursor_drawn) {
    retro_notify_damage(prev_cursor_x, prev_cursor_y, CURSORWIDTH, CURSORHEIGHT);
  }

  int cx = (EmCursorX68K != NULL) ? ((int)(short)(*EmCursorX68K) - cursor_hot_x) : mouse_x;
  int cy = (EmCursorY68K != NULL) ? ((int)(short)(*EmCursorY68K) - cursor_hot_y) : mouse_y;
  retro_notify_damage(cx, cy, CURSORWIDTH, CURSORHEIGHT);

  if (display_update_needed && max_x > min_x && max_y > min_y) {
    retro_bitblt_to_buffer(min_x, min_y, max_x - min_x, max_y - min_y);
    display_update_needed = 0;
    min_x = INT_MAX;
    min_y = INT_MAX;
    max_x = 0;
    max_y = 0;
  }

  if (EmCursorBitMap68K != NULL) {
    for (int row = 0; row < CURSORHEIGHT; row++) {
      int py = cy + row;
      if (py < 0 || py >= retro_displayheight) continue;
      DLword row_bits = GETBASEWORD(EmCursorBitMap68K, row);
      for (int col = 0; col < CURSORWIDTH; col++) {
        int px = cx + col;
        if (px < 0 || px >= retro_displaywidth) continue;
        if (row_bits & bitmask[col]) {
          retro_framebuffer[py * retro_displaywidth + px] = retro_foreground;
        }
      }
    }
    prev_cursor_x = cx;
    prev_cursor_y = cy;
    prev_cursor_drawn = 1;
  }
}

static void RETRO_CALLCONV retro_keyboard_cb(bool down, unsigned keycode,
                                             uint32_t character, uint16_t key_modifiers) {
  (void)character;
  (void)key_modifiers;
  unsigned next_head = (kbd_queue_head + 1) % KBD_QUEUE_SIZE;
  if (next_head != kbd_queue_tail) {
    kbd_queue[kbd_queue_head].keycode = keycode;
    kbd_queue[kbd_queue_head].down = down ? 1 : 0;
    kbd_queue_head = next_head;
  }
}

void process_Display_events(void *dsp) {
  (void)dsp;

  if (!retro_vm_initialized) return;

  /* Drain any queued keyboard events */
  while (kbd_queue_tail != kbd_queue_head) {
    struct kbd_event_entry ev = kbd_queue[kbd_queue_tail];
    kbd_queue_tail = (kbd_queue_tail + 1) % KBD_QUEUE_SIZE;
    int lk = map_retro_key(ev.keycode);
    if (lk != -1) {
      kb_trans((u_short)lk, ev.down ? FALSE : TRUE);
      DoRing();
      if ((KBDEventFlg += 1) > 0) Irq_Stk_End = Irq_Stk_Check = 0;
    }
  }

  /* Poll mouse and joypad state once per frame */
  if (!retro_input_polled && input_state_cb != NULL) {
    retro_input_polled = 1;

    int16_t dx = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X);
    int16_t dy = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y);

    /* Allow D-pad to also move the cursor */
    const int pad_speed = 4;
    if (input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT)) dx -= pad_speed;
    if (input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT)) dx += pad_speed;
    if (input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP)) dy -= pad_speed;
    if (input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN)) dy += pad_speed;

    mouse_x += dx;
    mouse_y += dy;
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_y < 0) mouse_y = 0;
    if (mouse_x >= retro_displaywidth) mouse_x = retro_displaywidth - 1;
    if (mouse_y >= retro_displayheight) mouse_y = retro_displayheight - 1;

    if (mouse_x != last_mouse_x || mouse_y != last_mouse_y) {
      last_mouse_x = mouse_x;
      last_mouse_y = mouse_y;
      if (CLastUserActionCell68k != NULL && MiscStats != NULL) {
        *CLastUserActionCell68k = MiscStats->secondstmp;
      }
      if (EmCursorX68K != NULL && EmMouseX68K != NULL) {
        *EmCursorX68K = (*((DLword *)EmMouseX68K)) = (short)(mouse_x & 0xFFFF);
      }
      if (EmCursorY68K != NULL && EmMouseY68K != NULL) {
        *EmCursorY68K = (*((DLword *)EmMouseY68K)) = (short)(mouse_y & 0xFFFF);
      }
      DoRing();
      if ((KBDEventFlg += 1) > 0) Irq_Stk_End = Irq_Stk_Check = 0;
    }

    int left = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT) ||
               input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A);
    int right = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_RIGHT) ||
                input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B);
    int middle = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_MIDDLE) ||
                 input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X) ||
                 input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y);

    if (left != last_mouse_left || middle != last_mouse_middle || right != last_mouse_right) {
      if (EmRealUtilin68K != NULL) {
        PUTBASEBIT68K(EmRealUtilin68K, MOUSE_LEFT, left ? FALSE : TRUE);
        PUTBASEBIT68K(EmRealUtilin68K, MOUSE_MIDDLE, middle ? FALSE : TRUE);
        PUTBASEBIT68K(EmRealUtilin68K, MOUSE_RIGHT, right ? FALSE : TRUE);
      }
      last_mouse_left = left;
      last_mouse_middle = middle;
      last_mouse_right = right;
      DoRing();
      if ((KBDEventFlg += 1) > 0) Irq_Stk_End = Irq_Stk_Check = 0;
    }
  }

  /* Check if the current frame's execution budget is complete */
  retro_frame_ticks++;
  uint64_t elapsed = get_time_usec() - retro_frame_start_usec;
  if (elapsed >= RETRO_FRAME_SLICE_USEC || retro_frame_ticks >= RETRO_MAX_TICKS_PER_FRAME) {
    retro_frame_complete = 1;
    Irq_Stk_End = Irq_Stk_Check = 0;
  }
}

static int init_libretro_display(int w, int h) {
  w = (w + 31) / 32 * 32;
  retro_displaywidth = w;
  retro_displayheight = h;
  mouse_x = w / 2;
  mouse_y = h / 2;

  free(retro_framebuffer);
  retro_framebuffer = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
  if (retro_framebuffer == NULL) {
    return -1;
  }
  for (int i = 0; i < w * h; i++) {
    retro_framebuffer[i] = retro_background;
  }
  return 0;
}

/* ========================================================================
 * Libretro API Implementation
 * ======================================================================== */

RETRO_API void retro_set_environment(retro_environment_t cb) {
  environ_cb = cb;

  struct retro_keyboard_callback kbd_cb = { retro_keyboard_cb };
  cb(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK, &kbd_cb);

  bool no_game = false;
  cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &no_game);
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) {
  video_cb = cb;
}

RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb) {
  audio_cb = cb;
}

RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) {
  audio_batch_cb = cb;
}

RETRO_API void retro_set_input_poll(retro_input_poll_t cb) {
  input_poll_cb = cb;
}

RETRO_API void retro_set_input_state(retro_input_state_t cb) {
  input_state_cb = cb;
}

RETRO_API void retro_init(void) {
  kbd_queue_head = 0;
  kbd_queue_tail = 0;
}

RETRO_API void retro_deinit(void) {
  free(retro_framebuffer);
  retro_framebuffer = NULL;
  retro_vm_initialized = 0;
}

RETRO_API unsigned retro_api_version(void) {
  return RETRO_API_VERSION;
}

RETRO_API void retro_get_system_info(struct retro_system_info *info) {
  memset(info, 0, sizeof(*info));
  info->library_name     = "Maiko (Medley Interlisp)";
  info->library_version  = MaikoGitVersion ? MaikoGitVersion : "3.51";
  info->valid_extensions = "sysout|virtualmem|vm";
  info->need_fullpath    = true;
  info->block_extract    = false;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info) {
  memset(info, 0, sizeof(*info));
  info->geometry.base_width   = (unsigned)retro_displaywidth;
  info->geometry.base_height  = (unsigned)retro_displayheight;
  info->geometry.max_width    = (unsigned)retro_displaywidth;
  info->geometry.max_height   = (unsigned)retro_displayheight;
  info->geometry.aspect_ratio = (float)retro_displaywidth / (float)retro_displayheight;
  info->timing.fps            = (double)RETRO_FPS;
  info->timing.sample_rate    = (double)RETRO_SAMPLE_RATE;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device) {
  (void)port;
  (void)device;
}

RETRO_API void retro_reset(void) {
  /* Full sysout reload is handled via content reload */
}

RETRO_API bool retro_load_game(const struct retro_game_info *info) {
  if (info == NULL || info->path == NULL || info->path[0] == '\0') {
    fprintf(stderr, "maiko_libretro: No sysout path provided.\n");
    return false;
  }

  enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
  if (environ_cb != NULL && !environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt)) {
    fprintf(stderr, "maiko_libretro: XRGB8888 pixel format is not supported by frontend.\n");
    return false;
  }

  if (access(info->path, R_OK) != 0) {
    perror("maiko_libretro: Cannot read sysout file");
    return false;
  }

  snprintf(sysout_name, MAXPATHLEN, "%s", info->path);

  please_fork = 0;
  FD_ZERO(&LispReadFds);
  FindUnixPipes();

  if (init_libretro_display((int)LispDisplayRequestedWidth, (int)LispDisplayRequestedHeight) != 0) {
    fprintf(stderr, "maiko_libretro: Failed to allocate display buffer.\n");
    return false;
  }

  sysout_size = sysout_loader(sysout_name, sysout_size);

  build_lisp_map();
  init_ifpage(sysout_size);
  init_iopage();
  init_miscstats();
  init_storage();

  set_cursor();

  if (!init_finfo()) {
    fprintf(stderr, "maiko_libretro: Cannot allocate internal file info data.\n");
    return false;
  }

  if (!for_makeinit) {
    init_keyboard(0);
  }

  /* Initialize Lisp stack and registers (without entering infinite dispatch loop) */
  start_lisp();

  retro_vm_initialized = 1;
  retro_notify_damage(0, 0, retro_displaywidth, retro_displayheight);
  return true;
}

RETRO_API bool retro_load_game_special(unsigned game_type, const struct retro_game_info *info,
                                       size_t num_info) {
  (void)game_type;
  (void)info;
  (void)num_info;
  return false;
}

RETRO_API void retro_unload_game(void) {
  retro_vm_initialized = 0;
  free(retro_framebuffer);
  retro_framebuffer = NULL;
}

RETRO_API unsigned retro_get_region(void) {
  return RETRO_REGION_NTSC;
}

RETRO_API size_t retro_serialize_size(void) {
  return 0;
}

RETRO_API bool retro_serialize(void *data, size_t size) {
  (void)data;
  (void)size;
  return false;
}

RETRO_API bool retro_unserialize(const void *data, size_t size) {
  (void)data;
  (void)size;
  return false;
}

RETRO_API void retro_cheat_reset(void) {}

RETRO_API void retro_cheat_set(unsigned index, bool enabled, const char *code) {
  (void)index;
  (void)enabled;
  (void)code;
}

RETRO_API void *retro_get_memory_data(unsigned id) {
  (void)id;
  return NULL;
}

RETRO_API size_t retro_get_memory_size(unsigned id) {
  (void)id;
  return 0;
}

RETRO_API void retro_run(void) {
  if (input_poll_cb != NULL) {
    input_poll_cb();
  }

  if (retro_vm_initialized) {
    retro_frame_complete = 0;
    retro_frame_ticks = 0;
    retro_input_polled = 0;
    retro_frame_start_usec = get_time_usec();

    dispatch();

    retro_update_display();
  }

  if (video_cb != NULL && retro_framebuffer != NULL) {
    video_cb(retro_framebuffer, (unsigned)retro_displaywidth, (unsigned)retro_displayheight,
             (size_t)retro_displaywidth * sizeof(uint32_t));
  }

  if (audio_batch_cb != NULL || audio_cb != NULL) {
    int16_t audio_buf[RETRO_SAMPLES_PER_Frame * 2];
    if (beep_active) {
      unsigned int period = (unsigned int)(RETRO_SAMPLE_RATE / (beep_freq > 0 ? beep_freq : 440));
      if (period < 2) period = 2;
      for (int i = 0; i < RETRO_SAMPLES_PER_Frame; i++) {
        int16_t sample = ((beep_phase % period) < (period / 2)) ? 4096 : -4096;
        beep_phase++;
        audio_buf[i * 2]     = sample;
        audio_buf[i * 2 + 1] = sample;
      }
    } else {
      memset(audio_buf, 0, sizeof(audio_buf));
    }

    if (audio_batch_cb != NULL) {
      audio_batch_cb(audio_buf, RETRO_SAMPLES_PER_Frame);
    } else if (audio_cb != NULL) {
      for (int i = 0; i < RETRO_SAMPLES_PER_Frame; i++) {
        audio_cb(audio_buf[i * 2], audio_buf[i * 2 + 1]);
      }
    }
  }
}
