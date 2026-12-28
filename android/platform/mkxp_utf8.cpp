#include "mkxp_utf8.h"

namespace mkxp_host {

namespace {

void appendUtf8(std::string *out, uint32_t cp)
{
    if (cp <= 0x7f) {
        out->push_back(static_cast<char>(cp));
    } else if (cp <= 0x7ff) {
        out->push_back(static_cast<char>(0xc0 | (cp >> 6)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp <= 0xffff) {
        out->push_back(static_cast<char>(0xe0 | (cp >> 12)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
        out->push_back(static_cast<char>(0xf0 | (cp >> 18)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
}

bool isContinuation(unsigned char c)
{
    return (c & 0xc0) == 0x80;
}

} // namespace

bool utf8ToUtf16(const std::string &utf8, std::vector<uint16_t> *out)
{
    if (out == nullptr)
        return false;
    out->clear();
    out->reserve(utf8.size());
    size_t i = 0;
    const size_t n = utf8.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        uint32_t cp = 0;
        size_t extra = 0;
        if (c <= 0x7f) {
            cp = c;
            extra = 0;
        } else if (c >= 0xc2 && c <= 0xdf) {
            cp = c & 0x1f;
            extra = 1;
        } else if (c >= 0xe0 && c <= 0xef) {
            cp = c & 0x0f;
            extra = 2;
        } else if (c >= 0xf0 && c <= 0xf4) {
            cp = c & 0x07;
            extra = 3;
        } else {
            out->clear();
            return false;
        }
        if (i + extra >= n) {
            out->clear();
            return false;
        }
        for (size_t j = 1; j <= extra; ++j) {
            const unsigned char cc = static_cast<unsigned char>(utf8[i + j]);
            if (!isContinuation(cc)) {
                out->clear();
                return false;
            }
            cp = (cp << 6) | (cc & 0x3f);
        }
        /* Reject overlong encodings, UTF-16 surrogates and out-of-range values. */
        if ((extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800) ||
            (extra == 3 && cp < 0x10000) || cp > 0x10ffff ||
            (cp >= 0xd800 && cp <= 0xdfff)) {
            out->clear();
            return false;
        }
        if (cp <= 0xffff) {
            out->push_back(static_cast<uint16_t>(cp));
        } else {
            cp -= 0x10000;
            out->push_back(static_cast<uint16_t>(0xd800 + (cp >> 10)));
            out->push_back(static_cast<uint16_t>(0xdc00 + (cp & 0x3ff)));
        }
        i += extra + 1;
    }
    return true;
}

bool utf16ToUtf8(const uint16_t *units, size_t count, std::string *out)
{
    if (out == nullptr || (units == nullptr && count != 0))
        return false;
    out->clear();
    out->reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const uint16_t u = units[i];
        if (u >= 0xd800 && u <= 0xdbff) {
            if (i + 1 >= count) {
                out->clear();
                return false;
            }
            const uint16_t low = units[i + 1];
            if (low < 0xdc00 || low > 0xdfff) {
                out->clear();
                return false;
            }
            const uint32_t cp = 0x10000 +
                ((static_cast<uint32_t>(u) - 0xd800) << 10) +
                (static_cast<uint32_t>(low) - 0xdc00);
            appendUtf8(out, cp);
            ++i;
        } else if (u >= 0xdc00 && u <= 0xdfff) {
            out->clear();
            return false;
        } else {
            appendUtf8(out, u);
        }
    }
    return true;
}

bool isValidUtf8(const std::string &utf8)
{
    std::vector<uint16_t> units;
    return utf8ToUtf16(utf8, &units);
}

} // namespace mkxp_host
