/*
 * host_sdl_stub.h
 *
 * Test-only host implementation of the small SDL/AL subset used by
 * src/eventthread.cpp. Backed by pthreads + a real event queue so the pause /
 * resume concurrency and event-filter lifetime can be exercised on the build
 * host. Never used in the Android build.
 */

#ifndef HOST_SDL_STUB_H
#define HOST_SDL_STUB_H

#ifdef __cplusplus
extern "C" {
#endif

void hostSdlResetState(void);
int hostSdlFilterInstalled(void);
int hostSdlFilterCalls(void);
int hostSdlAudioPauseCount(void);
int hostSdlAudioResumeCount(void);
void hostSdlResetAudioCounts(void);
void hostSdlSetCondWaitDelayMs(int ms);

#ifdef __cplusplus
}
#endif

#endif // HOST_SDL_STUB_H
