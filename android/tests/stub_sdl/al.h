#ifndef AL_STUB_H
#define AL_STUB_H
#ifdef __cplusplus
extern "C" {
#endif
#include <stdint.h>
#include <float.h>
typedef char ALchar;
typedef char ALbyte;
typedef unsigned char ALubyte;
typedef short ALshort;
typedef unsigned short ALushort;
typedef int ALint;
typedef unsigned int ALuint;
typedef int ALsizei;
typedef float ALfloat;
typedef void ALvoid;
typedef int ALenum;
typedef int ALbitfield;
typedef int ALboolean;
#define AL_FALSE 0
#define AL_TRUE 1
#define AL_NO_ERROR 0
#define AL_SIZE 0x2004
#define AL_BITS 0x2002
#define AL_CHANNELS 0x2003
#define AL_BUFFER 0x1009
#define AL_BUFFERS_PROCESSED 0x1016
#define AL_SOURCE_STATE 0x1010
#define AL_SEC_OFFSET 0x1024
#define AL_GAIN 0x100A
#define AL_PITCH 0x1003
#define AL_FORMAT_MONO8 0x1100
#define AL_FORMAT_STEREO8 0x1101
#define AL_FORMAT_MONO16 0x1102
#define AL_FORMAT_STEREO16 0x1103
#define AL_FORMAT_MONO_FLOAT32 0x10010
#define AL_FORMAT_STEREO_FLOAT32 0x10011
void alGenBuffers(ALsizei n, ALuint *buffers);
void alDeleteBuffers(ALsizei n, const ALuint *buffers);
void alBufferData(ALuint buffer, ALenum format, const ALvoid *data, ALsizei size, ALsizei freq);
void alGetBufferi(ALuint buffer, ALenum param, ALint *value);
void alGenSources(ALsizei n, ALuint *sources);
void alDeleteSources(ALsizei n, const ALuint *sources);
void alSourcei(ALuint source, ALenum param, ALint value);
void alSourceQueueBuffers(ALuint source, ALsizei nb, const ALuint *buffers);
void alSourceUnqueueBuffers(ALuint source, ALsizei nb, ALuint *buffers);
void alGetSourcei(ALuint source, ALenum param, ALint *value);
void alGetSourcef(ALuint source, ALenum param, ALfloat *value);
void alSourcef(ALuint source, ALenum param, ALfloat value);
void alSourcePlay(ALuint source);
void alSourceStop(ALuint source);
void alSourcePause(ALuint source);
#ifdef __cplusplus
}
#endif
#endif
