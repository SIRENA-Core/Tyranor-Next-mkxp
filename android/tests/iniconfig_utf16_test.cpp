// Regression test: Game.ini saved as UTF-16LE (with BOM) must be parsed like
// the original RPG Maker XP tool output (Library/Scripts/Title under [Game]).
#include "util/iniconfig.h"
#include <cassert>
#include <iostream>
#include <sstream>
#include <string>

static std::string makeUtf16LeIni()
{
    std::string u16 = "\xFF\xFE";
    auto add16 = [&](unsigned int c) {
        u16.push_back((char)(c & 0xFF));
        u16.push_back((char)((c >> 8) & 0xFF));
    };
    const char *ascii = "[Game]\r\nLibrary=RGSS102J.dll\r\nScripts=Data\\Scripts.rxdata\r\nTitle=";
    for (const char *p = ascii; *p; ++p) add16((unsigned char)*p);
    for (unsigned int c : {0x4E2Du, 0x6587u, 0x6807u, 0x9898u}) add16(c);
    add16('\r'); add16('\n');
    return u16;
}

int main()
{
    std::istringstream is(makeUtf16LeIni());
    INIConfiguration ic;
    assert(ic.load(is));
    assert(ic.getStringProperty("Game", "Scripts") == "Data\\Scripts.rxdata");
    assert(ic.getStringProperty("Game", "Title") == "中文标题");
    // UTF-8 with BOM still works
    std::istringstream utf8("\xEF\xBB\xBF[Game]\r\nScripts=Data\\Scripts.rvdata2\r\n");
    INIConfiguration ic2;
    assert(ic2.load(utf8));
    assert(ic2.getStringProperty("Game", "Scripts") == "Data\\Scripts.rvdata2");
    std::cout << "iniconfig_utf16_test: OK\n";
    return 0;
}
