/*
 * mkxp_utf8.h
 *
 * Standard UTF-8 <-> UTF-16 conversion used by the JNI layer. Java's
 * GetStringUTFChars/NewStringUTF use Modified UTF-8 (CESU-8 surrogate pairs
 * and C0 80 for NUL), which does not match the standard UTF-8 strings used by
 * the native host contract, config JSON and engine logs. These helpers keep
 * the conversion explicit and testable on the build host.
 */

#ifndef MKXP_UTF8_H
#define MKXP_UTF8_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mkxp_host {

/* Strict standard UTF-8 -> UTF-16. Returns false on invalid input. */
bool utf8ToUtf16(const std::string &utf8, std::vector<uint16_t> *out);

/* UTF-16 -> standard UTF-8. Rejects unpaired surrogates. */
bool utf16ToUtf8(const uint16_t *units, size_t count, std::string *out);

/* True when the byte sequence is valid standard UTF-8. */
bool isValidUtf8(const std::string &utf8);

} // namespace mkxp_host

#endif // MKXP_UTF8_H
