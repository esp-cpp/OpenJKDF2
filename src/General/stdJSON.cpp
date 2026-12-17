#include "stdJSON.h"

// Added (ESP32): no streams, std::filesystem or locales here. Their library
// code needs thread-local storage, which an emulator-SDK core (the Tab5's
// jk.core) cannot have; the files go through stdio instead.
#if !defined(TARGET_ESP32)
#include <iostream>
#include <fstream>
#endif
#include <cstdio>
#include <string>
#include <vector>
#include <cstring>
#include <stdlib.h>
#ifndef _WIN32
#include <unistd.h>
#endif

// Whyyyyyyy are you like this KallistiOS toolchain
#ifdef TARGET_DREAMCAST
#include <cstdio>
#include <cstdlib>

namespace std {
    using ::snprintf;
    using ::strtoll;
    using ::strtoull;
    using ::strtold;
}
#endif

#include <nlohmann/json.hpp>
#include <unordered_map>
#if !defined(TARGET_ESP32)
#include <filesystem>
#include <locale> 
#include <codecvt> 
#endif
#include "jk.h"
#include "stdPlatform.h"

#if !defined(TARGET_ESP32)
namespace fs = std::filesystem;
#endif

#if defined(TARGET_ESP32)
// string (utf8) -> u16string (Added: by hand, without codecvt's locale)
static std::u16string utf8_to_utf16(const std::string& utf8)
{
    std::u16string out;
    for (size_t i = 0; i < utf8.size();) {
        const unsigned char c = utf8[i];
        uint32_t cp;
        size_t n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 0x6) { cp = c & 0x1F; n = 2; }
        else if ((c >> 4) == 0xE) { cp = c & 0x0F; n = 3; }
        else if ((c >> 3) == 0x1E) { cp = c & 0x07; n = 4; }
        else { i++; continue; } // (not a lead byte: skipped)
        if (i + n > utf8.size()) break;
        for (size_t k = 1; k < n; k++) cp = (cp << 6) | (utf8[i + k] & 0x3F);
        i += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(cp));
        }
    }
    return out;
}
// u16string -> string (utf8)
static std::string utf16_to_utf8(const std::u16string& utf16) {
    std::string out;
    for (size_t i = 0; i < utf16.size(); i++) {
        uint32_t cp = utf16[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < utf16.size() && utf16[i + 1] >= 0xDC00 && utf16[i + 1] < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (utf16[++i] - 0xDC00);
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}
#else
// string (utf8) -> u16string
static std::u16string utf8_to_utf16(const std::string& utf8)
{
    std::wstring_convert<std::codecvt_utf8_utf16<char16_t>,char16_t> convert; 
    std::u16string utf16 = convert.from_bytes(utf8);
    return utf16;
}
// u16string -> string (utf8)
static std::string utf16_to_utf8(const std::u16string& utf16) {
    std::wstring_convert<std::codecvt_utf8_utf16<char16_t>,char16_t> convert; 
    std::string utf8 = convert.to_bytes(utf16);
    return utf8;
}
#endif

extern "C"
{

#define CHECK_COMMON(pFpath, pKey) \
    if (!pFpath) { \
        stdJSON_PrintNullWarning();  \
        return 0;  \
    }  \
    if (!pKey) {  \
        stdJSON_PrintNullKeyWarning();  \
        return 0;  \
    } \
    ; \

#define CHECK_COMMON_GET(pFpath, pKey, val) \
    if (!pFpath) { \
        stdJSON_PrintNullWarning();  \
        return val;  \
    }  \
    if (!pKey) {  \
        stdJSON_PrintNullKeyWarning();  \
        return val;  \
    } \
    ; \

#define CHECK_ARGPTR(pPtr) \
    if (!pPtr) { \
        stdJSON_PrintNullPtrWarning();  \
        return 0;  \
    }  \
    ; \

static inline void stdJSON_PrintNullWarning() {
    stdPlatform_Printf("WARN: stdJSON was passed a NULL pFpath.\n");
}

static inline void stdJSON_PrintNullKeyWarning() {
    stdPlatform_Printf("WARN: stdJSON was passed a NULL key.\n");
}

static inline void stdJSON_PrintNullPtrWarning() {
    stdPlatform_Printf("WARN: stdJSON was passed a NULL ptr value.\n");
}

static nlohmann::json stdJSON_OpenAndReadFile(const char* pFpath)
{
#if defined(TARGET_ESP32)
    // Added: through stdio (see the includes)
    nlohmann::json json_file(nlohmann::json::value_t::object);
    FILE* f = fopen(pFpath, "rb");
    if (!f) {
        return json_file;
    }
    std::string text;
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        text.append(buf, n);
    }
    fclose(f);
    nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
    if (!parsed.is_discarded() && parsed.is_object()) {
        json_file = std::move(parsed);
    }
    return json_file;
#else
    fs::path json_path = {pFpath};
    nlohmann::json json_file(nlohmann::json::value_t::object);
    if (!fs::exists(json_path)) {
        return json_file;
    }

    std::ifstream i(json_path);
    // Added: parse without throwing; a corrupt or truncated file (e.g. power
    // lost mid-write) reads as empty settings instead of terminating
    nlohmann::json parsed = nlohmann::json::parse(i, nullptr, false);
    i.close();
    if (!parsed.is_discarded() && parsed.is_object()) {
        json_file = std::move(parsed);
    }

    return json_file;
#endif
}

#if 0
static int stdJSON_WriteToFile(const char* pFpath, nlohmann::json& json_file)
{
    if (!pFpath)
    {
        stdPlatform_Printf("ERROR: Failed to open `(NULL)`!\n");
        return 0;
    }

    printf("asdf %s\n", pFpath);

    FILE* f = fopen("sd:/test_idk.json", "w");
    if (!f) {
        stdPlatform_Printf("ERROR: Failed to open `%s`!\n", pFpath);
        return 0;
    }

    std::string s = json_file.dump(4, ' ', true);
    size_t sz_expect = strlen(s.c_str());
    size_t sz = fwrite(s.c_str(), 1, sz_expect, f);
    if (sz != sz_expect)
    {
        stdPlatform_Printf("ERROR: Failed to write `%s`!\n", pFpath);
        return 0;
    }
    return 1;
}
#endif

static int stdJSON_WriteToFile(const char* pFpath, nlohmann::json& json_file)
{
    if (!pFpath)
    {
        stdPlatform_Printf("ERROR: Failed to open `(NULL)`!\n");
        return 0;
    }

#if defined(TARGET_ESP32)
    // Added: through stdio (see the includes)
    FILE* f = fopen(pFpath, "wb");
    if (!f)
    {
        stdPlatform_Printf("ERROR: Failed to open `%s`!\n", pFpath);
        return 0;
    }
    const std::string text = json_file.dump(4, ' ', true);
    const bool written = fwrite(text.data(), 1, text.size(), f) == text.size();
    if (fclose(f) != 0 || !written)
    {
        stdPlatform_Printf("ERROR: Failed to write `%s`!\n", pFpath);
    }
    return 1;
#else
    fs::path json_path = {pFpath};
    std::ofstream o(json_path);
    if (!o)
    {
        stdPlatform_Printf("ERROR: Failed to open `%s`!\n", pFpath);
        return 0;
    }
    o << json_file.dump(4, ' ', true);
    if (!o)
    {
        stdPlatform_Printf("ERROR: Failed to write `%s`!\n", pFpath);
        return 0;
    }
    return 1;
#endif
}

int stdJSON_SaveInt(const char* pFpath, const char* pKey, int val)
{
    CHECK_COMMON(pFpath, pKey);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    json_file[pKey] = val;
    return stdJSON_WriteToFile(pFpath, json_file);
}

int stdJSON_SaveFloat(const char* pFpath, const char* pKey, flex_t val)
{
    CHECK_COMMON(pFpath, pKey);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    json_file[pKey] = (double)val; // FLEXTODO
    return stdJSON_WriteToFile(pFpath, json_file);
}

int stdJSON_GetInt(const char* pFpath, const char* pKey, int valDefault)
{
    CHECK_COMMON_GET(pFpath, pKey, valDefault);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    if (!json_file.contains(pKey)) {
        stdJSON_SaveInt(pFpath, pKey, valDefault);
        return valDefault;
    }

    auto ret = json_file[pKey];
    if (ret.is_boolean()) {
        return ret.get<bool>() ? 1 : 0;
    }

    if (!ret.is_number()) {
        stdJSON_SaveInt(pFpath, pKey, valDefault);
        return valDefault;
    }

    return ret.get<int>();
}

flex_t stdJSON_GetFloat(const char* pFpath, const char* pKey, flex_t valDefault)
{
    CHECK_COMMON_GET(pFpath, pKey, valDefault);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);

    if (!json_file.contains(pKey)) {
        stdJSON_SaveFloat(pFpath, pKey, valDefault);
        return valDefault;
    }

    auto ret = json_file[pKey];
    if (!ret.is_number()) {
        stdJSON_SaveFloat(pFpath, pKey, valDefault);
        return valDefault;
    }

    return ret.get<double>(); // FLEXTODO
}

int stdJSON_SaveBool(const char* pFpath, const char* pKey, int bVal)
{
    CHECK_COMMON(pFpath, pKey);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    json_file[pKey] = !!bVal;
    return stdJSON_WriteToFile(pFpath, json_file);
}

int stdJSON_GetBool(const char* pFpath, const char* pKey, int bValDefault)
{
    CHECK_COMMON_GET(pFpath, pKey, bValDefault);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    if (!json_file.contains(pKey)) {
        stdJSON_SaveBool(pFpath, pKey, !!bValDefault);
        return bValDefault;
    }

    auto ret = json_file[pKey];
    if (ret.is_number()) {
        return ret.get<int>() != 0 ? 1 : 0;
    }

    if (!ret.is_boolean()) {
        stdJSON_SaveBool(pFpath, pKey, !!bValDefault);
        return bValDefault;
    }

    return ret.get<bool>() ? 1 : 0;
}

int stdJSON_SaveBytes(const char* pFpath, const char* pKey, uint8_t *pData, uint32_t dataLen)
{
    CHECK_COMMON(pFpath, pKey);
    CHECK_ARGPTR(pData);

    std::vector<uint8_t> data(pData, pData+dataLen);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    json_file[pKey] = data;
    return stdJSON_WriteToFile(pFpath, json_file);
}

int stdJSON_GetBytes(const char* pFpath, const char* pKey, uint8_t* pData, uint32_t dataLen)
{
    CHECK_COMMON(pFpath, pKey);
    CHECK_ARGPTR(pData);

    std::vector<uint8_t> out(pData, pData+dataLen);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    auto ret = json_file[pKey];
    if (!ret.is_array()) {
        stdJSON_SaveBytes(pFpath, pKey, out.data(), dataLen);
    }
    else {
        out = json_file[pKey].get<std::vector<uint8_t>>();
    }

    std::copy_n(out.begin(), dataLen, pData);

    return 1;
}

int stdJSON_SetString(const char* pFpath, const char* pKey, const char *pVal)
{
    CHECK_COMMON(pFpath, pKey);
    CHECK_ARGPTR(pVal);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    json_file[pKey] = std::string(pVal);
    return stdJSON_WriteToFile(pFpath, json_file);
}

int stdJSON_GetString(const char* pFpath, const char* pKey, char* pOut, int outSize, const char *pValDefault)
{
    CHECK_COMMON(pFpath, pKey);
    CHECK_ARGPTR(pOut);
    CHECK_ARGPTR(pValDefault);

    std::string out = "";

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    out = json_file.value(std::string(pKey), std::string(pValDefault));
    if (out == std::string(pValDefault)) {
        stdJSON_SetString(pFpath, pKey, pValDefault);
    }
    
    // Fix: _strncpy does NOT NUL-terminate when strlen(src) >= n. The old code
    // clamped n down to strlen(src) then _strncpy'd exactly that many bytes, so
    // pOut was left unterminated and callers read trailing stack garbage after the
    // value (e.g. playerShortName "Max" produced player/ dirs like "Max\x01\x01").
    // Copy min(strlen, outSize-1) bytes and always write the terminator.
    if (outSize > 0) {
        size_t readSize = strlen(out.c_str());
        if (readSize > (size_t)(outSize - 1)) {
            readSize = (size_t)(outSize - 1);
        }
        _strncpy(pOut, out.c_str(), readSize);
        pOut[readSize] = 0;
    }

    return 1;
}

/*
static std::string utf16_to_utf8( std::u16string&& utf16_string )
{
   std::wstring_convert<std::codecvt_utf8_utf16<int16_t>, int16_t> convert;
   auto p = reinterpret_cast<const int16_t *>( utf16_string.data() );
   return convert.to_bytes( p, p + utf16_string.size() );
}

static std::u16string utf8_to_utf16( std::string&& utf8_string )
{
    std::wstring_convert<std::codecvt_utf8_utf16<char16_t>,char16_t> convert; 
    std::u16string dest = convert.from_bytes(utf8_string);
}
*/

int stdJSON_SetWString(const char* pFpath, const char* pKey, const char16_t *pVal)
{
    CHECK_COMMON(pFpath, pKey);
    CHECK_ARGPTR(pVal);

    std::string val = utf16_to_utf8(std::u16string(pVal));

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    json_file[pKey] = val;
    return stdJSON_WriteToFile(pFpath, json_file);
}

int stdJSON_GetWString(const char* pFpath, const char* pKey, char16_t* pOut, int outSize, const char16_t *pValDefault)
{
    CHECK_COMMON(pFpath, pKey);
    CHECK_ARGPTR(pOut);
    CHECK_ARGPTR(pValDefault);

    std::u16string out = std::u16string(pValDefault);
    std::string out_u8 = "";

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    auto ret = json_file[pKey];
    if (!ret.is_string()) {
        stdJSON_SetWString(pFpath, pKey, pValDefault);
    }
    else {
        out_u8 = ret.get<std::string>();
        out = utf8_to_utf16(out_u8);
    }
    
    // Fix: same non-termination bug as stdJSON_GetString (see there). _wcsncpy does
    // not NUL-terminate when wcslen(src) >= n. Copy min(wcslen, outSize-1) and always
    // write the wide terminator so callers don't read trailing garbage.
    if (outSize > 0) {
        size_t readSize = _wcslen(out.data());
        if (readSize > (size_t)(outSize - 1)) {
            readSize = (size_t)(outSize - 1);
        }
        _wcsncpy(pOut, out.data(), readSize);
        pOut[readSize] = 0;
    }

    return 1;
}

int stdJSON_IterateKeys(const char* pFpath, stdJSONCallback_t pCallbackFn, void* pCtx)
{
    CHECK_ARGPTR(pFpath);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);

    for (auto& el : json_file.items())
    {
        std::string out = json_file.value(std::string(el.key().c_str()), std::string(""));
        if (out == std::string("")) {
            stdJSON_SetString(pFpath, el.key().c_str(), "");
        }

        if (pCallbackFn) {
            pCallbackFn(el.key().c_str(), out.c_str(), pCtx);
        }
    }

    //[pKey] = std::string(pVal);
    //return stdJSON_WriteToFile(pFpath, json_file);
    return 1;
}

int stdJSON_EraseKey(const char* pFpath, const char* pKey)
{
    CHECK_COMMON(pFpath, pKey);

    nlohmann::json json_file = stdJSON_OpenAndReadFile(pFpath);
    json_file.erase(pKey);
    return stdJSON_WriteToFile(pFpath, json_file);
}

int stdJSON_EraseAll(const char* pFpath)
{
    CHECK_ARGPTR(pFpath);
    
    nlohmann::json json_file(nlohmann::json::value_t::object);
    return stdJSON_WriteToFile(pFpath, json_file);
}
}