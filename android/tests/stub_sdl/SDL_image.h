#ifndef SDL_IMAGE_STUB_H
#define SDL_IMAGE_STUB_H
#include <SDL.h>
#define IMG_INIT_PNG 1
#define IMG_INIT_JPG 2
#ifdef __cplusplus
extern "C" {
#endif
int IMG_Init(int flags);
void IMG_Quit(void);
#ifdef __cplusplus
}
#endif
#endif
