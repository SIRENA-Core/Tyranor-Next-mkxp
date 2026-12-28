#ifndef SDL_SOUND_STUB_H
#define SDL_SOUND_STUB_H
#include <SDL.h>
#ifdef __cplusplus
extern "C" {
#endif
int Sound_Init(void);
void Sound_Quit(void);
const char *Sound_GetError(void);
#ifdef __cplusplus
}
#endif
#endif
