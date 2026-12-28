//
//  systemImpl.cpp
//  Player
//
//  Created by ゾロアーク on 11/22/20.
//

#include "system.h"

#if defined(__WIN32__)
#include <stdlib.h>
#include <windows.h>
#else
#include <locale>
#endif

#include <SDL_loadso.h>
#include <SDL_locale.h>
#include <cstdlib>
#include <cstring>
#include <string>

std::string systemImpl::getSystemLanguage() {
#if defined(__ANDROID__)
    SDL_Locale *locales = SDL_GetPreferredLocales();
    std::string result = "en_US";
    if (locales != nullptr) {
        if (locales[0].language != nullptr) {
            result = locales[0].language;
            if (locales[0].country != nullptr && locales[0].country[0] != '\0')
                result += std::string("_") + locales[0].country;
        }
        SDL_free(locales);
    }
    for (size_t i = 0; i < result.size(); ++i) {
        if (result[i] == '-')
            result[i] = '_';
        else if (result[i] == '.') {
            result.resize(i);
            break;
        }
    }
    return result;
#else
    static char buf[50] = {0};
#if defined(__WIN32__)
    wchar_t wbuf[50] = {0};
    LANGID lid = GetUserDefaultLangID();
    LCIDToLocaleName(lid, wbuf, sizeof(wbuf), 0);
    wcstombs(buf, wbuf, sizeof(buf));
#else
    strncpy(buf, std::locale("").name().c_str(), sizeof(buf));
#endif
    
    for (int i = 0; (size_t)i < strlen(buf); i++) {
#ifdef __WIN32__
        if (buf[i] == '-') {
            buf[i] = '_';
#else
        if (buf[i] == '.') {
            buf[i] = 0;
#endif
            break;
        }
    }
    return std::string(buf);
#endif
}

std::string systemImpl::getUserName() {
    
#ifdef __WIN32__
    // The Ruby binding gets the username from the environment loaded
    // with Ruby instead, should fix getting it from WinAPI at some point
    return std::string("unused");
#else
    char ret[30] = {0};
    char *username = getenv("USER");
    if (username)
        strncpy(ret, username, sizeof(ret) - 1);
    return std::string(ret);
#endif
    
}
    
bool systemImpl::isWine() {
#if MKXPZ_PLATFORM != MKXPZ_PLATFORM_WINDOWS
    return false;
#else
    void *ntdll = SDL_LoadObject("ntdll.dll");
    return SDL_LoadFunction(ntdll, "wine_get_host_version") != 0;
#endif
}

bool systemImpl::isRosetta() {
    return false;
}

systemImpl::WineHostType systemImpl::getRealHostType() {
#if MKXPZ_PLATFORM == MKXPZ_PLATFORM_WINDOWS
    void *ntdll = SDL_LoadObject("ntdll.dll");
    void (*wine_get_host_version)(const char **, const char **) =
    (void (*)(const char **, const char **))SDL_LoadFunction(ntdll, "wine_get_host_version");
    
    if (wine_get_host_version == 0)
        return WineHostType::Windows;
    
    const char *kernel = 0;
    wine_get_host_version(&kernel, 0);

    if (!strcmp(kernel, "Darwin"))
        return WineHostType::Mac;
    if (!strcmp(kernel, "Linux"))
        return WineHostType::Linux;
    return WineHostType::Bsd;
#elif MKXPZ_PLATFORM == MKXPZ_PLATFORM_MACOS
    return WineHostType::Mac;
#elif MKXPZ_PLATFORM == MKXPZ_PLATFORM_LINUX
    return WineHostType::Linux;
#else
    return WineHostType::Bsd;
#endif
}

// HiDPI scaling not supported outside of macOS for now
int systemImpl::getScalingFactor() {
    return 1;
}
