#ifndef ALC_STUB_H
#define ALC_STUB_H
#ifdef __cplusplus
extern "C" {
#endif
#include <stdint.h>
typedef struct ALCdevice ALCdevice;
typedef struct ALCcontext ALCcontext;
typedef char ALCboolean;
typedef char ALCchar;
typedef int ALCint;
typedef int ALCenum;
#define ALC_FALSE 0
#define ALC_TRUE 1
#define ALC_EXTENSIONS 0x1006
#define ALC_APIENTRY
typedef void (*ALCproc)(void);
ALCdevice *alcOpenDevice(const char *devicename);
ALCboolean alcCloseDevice(ALCdevice *device);
const char *alcGetString(ALCdevice *device, ALCenum param);
ALCproc alcGetProcAddress(ALCdevice *device, const char *funcname);
#ifdef __cplusplus
}
#endif
#endif
