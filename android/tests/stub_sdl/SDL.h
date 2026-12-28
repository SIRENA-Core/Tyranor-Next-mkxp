#ifndef SDL_STUB_H
#define SDL_STUB_H

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t Uint8;
typedef uint16_t Uint16;
typedef int16_t Sint16;
typedef int32_t Sint32;
typedef uint32_t Uint32;
typedef int32_t SDL_Keycode;
typedef uint16_t SDL_Keymod;
typedef int SDL_bool;
typedef uint32_t SDL_TimerID;

#define SDL_FALSE 0
#define SDL_TRUE 1
#define SDL_PRESSED 1
#define SDL_RELEASED 0

#define SDL_NUM_SCANCODES 512
#define SDL_INIT_TIMER 0x1
#define SDL_INIT_VIDEO 0x20
#define SDL_INIT_GAMECONTROLLER 0x2000
#define SDL_BUTTON_LEFT 1
#define SDL_BUTTON_MIDDLE 2
#define SDL_BUTTON_RIGHT 3
#define SDL_TOUCH_MOUSEID ((Uint32)-1)

/* Event types (values only need to be distinct for the host stub). */
#define SDL_QUIT 0x100
#define SDL_APP_TERMINATING 0x201
#define SDL_APP_LOWMEMORY 0x202
#define SDL_APP_WILLENTERBACKGROUND 0x203
#define SDL_APP_DIDENTERBACKGROUND 0x204
#define SDL_APP_WILLENTERFOREGROUND 0x205
#define SDL_APP_DIDENTERFOREGROUND 0x206
#define SDL_WINDOWEVENT 0x200
#define SDL_KEYDOWN 0x300
#define SDL_KEYUP 0x301
#define SDL_TEXTINPUT 0x303
#define SDL_MOUSEMOTION 0x400
#define SDL_MOUSEBUTTONDOWN 0x401
#define SDL_MOUSEBUTTONUP 0x402
#define SDL_MOUSEWHEEL 0x403
#define SDL_FINGERDOWN 0x700
#define SDL_FINGERUP 0x701
#define SDL_FINGERMOTION 0x702
#define SDL_CONTROLLERAXISMOTION 0x650
#define SDL_CONTROLLERBUTTONDOWN 0x651
#define SDL_CONTROLLERBUTTONUP 0x652
#define SDL_CONTROLLERDEVICEADDED 0x653
#define SDL_CONTROLLERDEVICEREMOVED 0x654

#define SDL_WINDOWEVENT_SIZE_CHANGED 1
#define SDL_WINDOWEVENT_ENTER 2
#define SDL_WINDOWEVENT_LEAVE 3
#define SDL_WINDOWEVENT_CLOSE 4
#define SDL_WINDOWEVENT_FOCUS_GAINED 5
#define SDL_WINDOWEVENT_FOCUS_LOST 6

#define SDL_WINDOW_OPENGL 0x2
#define SDL_WINDOW_FULLSCREEN_DESKTOP 0x1001
#define SDL_WINDOW_ALLOW_HIGHDPI 0x2000
#define SDL_WINDOW_INPUT_FOCUS 0x8
#define SDL_WINDOWPOS_UNDEFINED 0x1FFF0000
#define SDL_GL_DOUBLEBUFFER 5
#define SDL_GL_CONTEXT_FLAGS 17
#define SDL_GL_CONTEXT_DEBUG_FLAG 1
#define SDL_GL_CONTEXT_PROFILE_MASK 21
#define SDL_GL_CONTEXT_PROFILE_ES 4
#define SDL_MESSAGEBOX_ERROR 0x10
#define SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS "a"
#define SDL_HINT_ACCELEROMETER_AS_JOYSTICK "b"
#define SDL_HINT_IME_SHOW_UI "c"
#define SDL_HINT_OPENGL_ES_DRIVER "d"
#define SDL_HINT_ANDROID_BLOCK_ON_PAUSE "e"

#define KMOD_LALT 0x0100
#define KMOD_ALT 0x0300

typedef struct SDL_Window SDL_Window;
typedef void *SDL_GLContext;
typedef struct SDL_RWops SDL_RWops;
typedef struct SDL_Thread SDL_Thread;
typedef struct SDL_mutex SDL_mutex;
typedef struct SDL_cond SDL_cond;
typedef struct SDL_GameController SDL_GameController;

typedef struct SDL_Rect { int x, y, w, h; } SDL_Rect;
typedef struct SDL_Point { int x, y; } SDL_Point;
static inline SDL_bool SDL_PointInRect(const SDL_Point *p, const SDL_Rect *r)
{
    return (p && r && p->x >= r->x && p->x < r->x + r->w &&
            p->y >= r->y && p->y < r->y + r->h) ? SDL_TRUE : SDL_FALSE;
}

typedef struct SDL_DisplayMode {
    Uint32 format;
    int w, h, refresh_rate;
    void *driverdata;
} SDL_DisplayMode;

typedef enum SDL_Scancode {
    SDL_SCANCODE_UNKNOWN = 0,
    SDL_SCANCODE_A = 4, SDL_SCANCODE_C = 6, SDL_SCANCODE_D = 7,
    SDL_SCANCODE_Q = 20, SDL_SCANCODE_S = 22, SDL_SCANCODE_W = 26,
    SDL_SCANCODE_X = 27, SDL_SCANCODE_Z = 29,
    SDL_SCANCODE_RETURN = 40, SDL_SCANCODE_ESCAPE = 41, SDL_SCANCODE_SPACE = 44,
    SDL_SCANCODE_F1 = 58, SDL_SCANCODE_F2 = 59, SDL_SCANCODE_F12 = 69,
    SDL_SCANCODE_RIGHT = 79, SDL_SCANCODE_LEFT = 80, SDL_SCANCODE_DOWN = 81,
    SDL_SCANCODE_UP = 82, SDL_SCANCODE_KP_0 = 98, SDL_SCANCODE_LSHIFT = 225
} SDL_Scancode;

typedef enum SDL_GameControllerButton {
    SDL_CONTROLLER_BUTTON_INVALID = -1,
    SDL_CONTROLLER_BUTTON_A = 0, SDL_CONTROLLER_BUTTON_B = 1,
    SDL_CONTROLLER_BUTTON_X = 2, SDL_CONTROLLER_BUTTON_Y = 3,
    SDL_CONTROLLER_BUTTON_LEFTSTICK = 7, SDL_CONTROLLER_BUTTON_RIGHTSTICK = 8,
    SDL_CONTROLLER_BUTTON_LEFTSHOULDER = 9, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER = 10,
    SDL_CONTROLLER_BUTTON_DPAD_UP = 11, SDL_CONTROLLER_BUTTON_DPAD_DOWN = 12,
    SDL_CONTROLLER_BUTTON_DPAD_LEFT = 13, SDL_CONTROLLER_BUTTON_DPAD_RIGHT = 14,
    SDL_CONTROLLER_BUTTON_MAX = 21
} SDL_GameControllerButton;

typedef enum SDL_GameControllerAxis {
    SDL_CONTROLLER_AXIS_INVALID = -1,
    SDL_CONTROLLER_AXIS_LEFTX = 0, SDL_CONTROLLER_AXIS_LEFTY = 1,
    SDL_CONTROLLER_AXIS_RIGHTX = 2, SDL_CONTROLLER_AXIS_RIGHTY = 3,
    SDL_CONTROLLER_AXIS_MAX = 6
} SDL_GameControllerAxis;

typedef struct SDL_Keysym {
    SDL_Scancode scancode;
    SDL_Keycode sym;
    Uint16 mod;
    Uint32 unused;
} SDL_Keysym;

typedef struct SDL_CommonEvent {
    Uint32 type;
    Uint32 timestamp;
} SDL_CommonEvent;

typedef struct SDL_WindowEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint8 event;
    Uint8 padding1, padding2, padding3;
    Sint32 data1;
    Sint32 data2;
} SDL_WindowEvent;

typedef struct SDL_KeyboardEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint8 state;
    Uint8 repeat;
    SDL_Keysym keysym;
} SDL_KeyboardEvent;

typedef struct SDL_TextInputEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    char text[32];
} SDL_TextInputEvent;

typedef struct SDL_TouchFingerEvent {
    Uint32 type;
    Uint32 timestamp;
    long long touchId;
    long long fingerId;
    float x, y, dx, dy, pressure;
    Uint32 windowID;
} SDL_TouchFingerEvent;

typedef struct SDL_MouseButtonEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Uint8 button;
    Uint8 state;
    Uint8 clicks;
    Sint32 x, y;
} SDL_MouseButtonEvent;

typedef struct SDL_MouseMotionEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Uint32 state;
    Sint32 x, y, xrel, yrel;
} SDL_MouseMotionEvent;

typedef struct SDL_MouseWheelEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Uint32 which;
    Sint32 x, y;
} SDL_MouseWheelEvent;

typedef struct SDL_ControllerButtonEvent {
    Uint32 type;
    Uint32 timestamp;
    Sint32 which;
    Uint8 button;
    Uint8 state;
} SDL_ControllerButtonEvent;

typedef struct SDL_ControllerAxisEvent {
    Uint32 type;
    Uint32 timestamp;
    Sint32 which;
    Uint8 axis;
    Sint16 value;
} SDL_ControllerAxisEvent;

typedef struct SDL_ControllerDeviceEvent {
    Uint32 type;
    Uint32 timestamp;
    Sint32 which;
} SDL_ControllerDeviceEvent;

typedef struct SDL_UserEvent {
    Uint32 type;
    Uint32 timestamp;
    Uint32 windowID;
    Sint32 code;
    void *data1;
    void *data2;
} SDL_UserEvent;

typedef union SDL_Event {
    Uint32 type;
    SDL_CommonEvent common;
    SDL_WindowEvent window;
    SDL_KeyboardEvent key;
    SDL_TextInputEvent text;
    SDL_TouchFingerEvent tfinger;
    SDL_MouseButtonEvent button;
    SDL_MouseMotionEvent motion;
    SDL_MouseWheelEvent wheel;
    SDL_ControllerButtonEvent cbutton;
    SDL_ControllerAxisEvent caxis;
    SDL_ControllerDeviceEvent cdevice;
    SDL_UserEvent user;
} SDL_Event;

typedef int (*SDL_EventFilter)(void *userdata, SDL_Event *event);


typedef struct SDL_atomic_t { int value; } SDL_atomic_t;

int SDL_Init(Uint32 flags);
void SDL_Quit(void);
const char *SDL_GetError(void);
SDL_bool SDL_SetHint(const char *name, const char *value);
SDL_Window *SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags);
void SDL_DestroyWindow(SDL_Window *window);
void SDL_GetWindowSize(SDL_Window *window, int *w, int *h);
int SDL_GetDisplayMode(int displayIndex, int modeIndex, SDL_DisplayMode *mode);
int SDL_GetDesktopDisplayMode(int displayIndex, SDL_DisplayMode *mode);
int SDL_GetWindowDisplayIndex(SDL_Window *window);
void SDL_SetWindowSize(SDL_Window *window, int w, int h);
void SDL_SetWindowPosition(SDL_Window *window, int x, int y);
void SDL_SetWindowTitle(SDL_Window *window, const char *title);
int SDL_SetWindowFullscreen(SDL_Window *window, Uint32 flags);
int SDL_ShowCursor(int toggle);
SDL_GLContext SDL_GL_CreateContext(SDL_Window *window);
void SDL_GL_DeleteContext(SDL_GLContext context);
void SDL_GL_GetDrawableSize(SDL_Window *window, int *w, int *h);
int SDL_GL_SetSwapInterval(int interval);
int SDL_GL_SetAttribute(int attr, int value);
void SDL_GL_SwapWindow(SDL_Window *window);
int SDL_GL_SwapWindowWithResult(SDL_Window *window);
SDL_Thread *SDL_CreateThread(int (*fn)(void *), const char *name, void *data);
void SDL_WaitThread(SDL_Thread *thread, int *status);
void SDL_Delay(Uint32 ms);
Uint32 SDL_GetTicks(void);
SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode scancode);
int SDL_ShowSimpleMessageBox(Uint32 flags, const char *title, const char *message, SDL_Window *window);
Uint32 SDL_RegisterEvents(int numevents);
void SDL_SetEventFilter(SDL_EventFilter filter, void *userdata);
int SDL_WaitEvent(SDL_Event *event);
int SDL_PollEvent(SDL_Event *event);
int SDL_PushEvent(SDL_Event *event);
SDL_TimerID SDL_AddTimer(Uint32 interval, Uint32 (*callback)(Uint32, void *), void *param);
SDL_bool SDL_RemoveTimer(SDL_TimerID id);
void SDL_StartTextInput(void);
void SDL_StopTextInput(void);
int SDL_SetTextInputRect(const SDL_Rect *rect);
int SDL_JoystickUpdate(void);
int SDL_NumJoysticks(void);
SDL_bool SDL_IsGameController(int joystick_index);
SDL_GameController *SDL_GameControllerOpen(int joystick_index);
void SDL_GameControllerClose(SDL_GameController *gamecontroller);
SDL_bool SDL_GameControllerGetAttached(SDL_GameController *gamecontroller);
int SDL_GameControllerAddMappingsFromRW(SDL_RWops *rw, int freerw);
int SDL_AtomicSet(SDL_atomic_t *a, int v);
int SDL_AtomicGet(SDL_atomic_t *a);
int SDL_AtomicAdd(SDL_atomic_t *a, int v);
SDL_mutex *SDL_CreateMutex(void);
void SDL_DestroyMutex(SDL_mutex *mutex);
int SDL_LockMutex(SDL_mutex *mutex);
int SDL_UnlockMutex(SDL_mutex *mutex);
SDL_cond *SDL_CreateCond(void);
void SDL_DestroyCond(SDL_cond *cond);
int SDL_CondWait(SDL_cond *cond, SDL_mutex *mut);
int SDL_CondWaitTimeout(SDL_cond *cond, SDL_mutex *mut, Uint32 ms);
int SDL_CondSignal(SDL_cond *cond);
int SDL_CondBroadcast(SDL_cond *cond);
SDL_RWops *SDL_RWFromConstMem(const void *mem, int size);
SDL_RWops *SDL_RWFromFile(const char *file, const char *mode);
SDL_RWops *SDL_RWFromFP(FILE *fp, SDL_bool autoclose);
int SDL_RWclose(SDL_RWops *context);
size_t SDL_RWread(SDL_RWops *context, void *ptr, size_t size, size_t maxnum);
long SDL_RWsize(SDL_RWops *context);

#ifdef __cplusplus
}
#endif

#endif
