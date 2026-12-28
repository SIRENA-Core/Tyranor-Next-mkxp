#include "mkxp_managed_config.h"

#include "mkxp_utf8.h"
#include "util/json5pp.hpp"

#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace mkxp_host {

namespace {

const size_t kMaxStringArrayItems = 64;
const size_t kMaxStringLength = 128;
const size_t kMaxBindingNameLength = 32;

enum class RuleKind {
    Bool,
    Int,
    Number,
    FontSubList,
    BindingNames,
};

struct Rule {
    const char *key;
    RuleKind kind;
    double min;
    double max;
};

/* Keep sorted/readable; unknown keys are rejected (fail closed). */
const Rule kRules[] = {
    {"winResizable", RuleKind::Bool, 0, 0},
    {"fixedAspectRatio", RuleKind::Bool, 0, 0},
    {"smoothScaling", RuleKind::Int, 0, 3},
    {"smoothScalingDown", RuleKind::Int, 0, 3},
    {"bitmapSmoothScaling", RuleKind::Int, 0, 3},
    {"bitmapSmoothScalingDown", RuleKind::Int, 0, 3},
    {"smoothScalingMipmaps", RuleKind::Bool, 0, 0},
    {"bicubicSharpness", RuleKind::Int, 0, 200},
    {"enableHires", RuleKind::Bool, 0, 0},
    {"textureScalingFactor", RuleKind::Number, 1, 8},
    {"framebufferScalingFactor", RuleKind::Number, 1, 8},
    {"atlasScalingFactor", RuleKind::Number, 1, 8},
    {"vsync", RuleKind::Bool, 0, 0},
    {"syncToRefreshrate", RuleKind::Bool, 0, 0},
    {"fixedFramerate", RuleKind::Int, 0, 240},
    {"frameSkip", RuleKind::Bool, 0, 0},
    {"defScreenW", RuleKind::Int, 0, 4096},
    {"defScreenH", RuleKind::Int, 0, 4096},
    {"integerScalingActive", RuleKind::Bool, 0, 0},
    {"integerScalingLastMile", RuleKind::Bool, 0, 0},
    {"maxTextureSize", RuleKind::Int, 0, 16384},
    {"subImageFix", RuleKind::Bool, 0, 0},
    {"enableBlitting", RuleKind::Bool, 0, 0},
    {"fontSub", RuleKind::FontSubList, 0, 0},
    {"fontScale", RuleKind::Number, 0, 4},
    {"fontKerning", RuleKind::Bool, 0, 0},
    {"fontHinting", RuleKind::Int, 0, 3},
    {"fontHeightReporting", RuleKind::Int, 0, 2},
    {"fontOutlineCrop", RuleKind::Bool, 0, 0},
    {"SESourceCount", RuleKind::Int, 1, 64},
    {"BGMTrackCount", RuleKind::Int, 1, 16},
    {"midiChorus", RuleKind::Bool, 0, 0},
    {"midiReverb", RuleKind::Bool, 0, 0},
    {"bindingNames", RuleKind::BindingNames, 0, 0},
    {"debugMode", RuleKind::Bool, 0, 0},
    {"displayFPS", RuleKind::Bool, 0, 0},
    {"printFPS", RuleKind::Bool, 0, 0},
    {"useScriptNames", RuleKind::Bool, 0, 0},
    {"pathCache", RuleKind::Bool, 0, 0},
    {"JITEnable", RuleKind::Bool, 0, 0},
    {"JITVerboseLevel", RuleKind::Int, 0, 3},
    {"JITMaxCache", RuleKind::Int, 0, 100000},
    {"JITMinCalls", RuleKind::Int, 0, 10000000},
    {"YJITEnable", RuleKind::Bool, 0, 0},
};

const char *const kBindingKeys[] = {"a", "b", "c", "x", "y", "z", "l", "r"};

const Rule *findRule(const std::string &key)
{
    for (const Rule &rule : kRules) {
        if (key == rule.key)
            return &rule;
    }
    return nullptr;
}

bool isBindingKey(const std::string &key)
{
    for (const char *allowed : kBindingKeys) {
        if (key == allowed)
            return true;
    }
    return false;
}

bool hasControlOrNul(const std::string &value)
{
    for (unsigned char c : value) {
        if (c < 0x20 || c == 0x7f)
            return true;
    }
    return false;
}

bool validBindingName(const std::string &value)
{
    if (value.empty() || value.size() > kMaxBindingNameLength)
        return false;
    for (unsigned char c : value) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_';
        if (!ok)
            return false;
    }
    return true;
}

bool validFontSubName(const std::string &value)
{
    if (value.empty() || value.size() > kMaxStringLength)
        return false;
    if (!isValidUtf8(value) || hasControlOrNul(value))
        return false;
    for (char c : value) {
        if (c == '/' || c == '\\')
            return false;
    }
    return true;
}

ManagedConfigResult fail(ErrorCode code, const char *reason)
{
    ManagedConfigResult result;
    result.error = code;
    result.reason = reason;
    return result;
}

bool sanitizeFontSubList(const json5pp::value &value, json5pp::value &out)
{
    if (!value.is_array())
        return false;
    const auto &items = value.as_array();
    if (items.size() > kMaxStringArrayItems)
        return false;
    std::vector<json5pp::value> sanitized;
    sanitized.reserve(items.size());
    for (const json5pp::value &item : items) {
        if (!item.is_string())
            return false;
        const std::string &name = item.as_string();
        if (!validFontSubName(name))
            return false;
        sanitized.push_back(json5pp::value(name));
    }
    out = json5pp::value(json5pp::array({}));
    for (const json5pp::value &item : sanitized)
        out.as_array().push_back(item);
    return true;
}

bool sanitizeBindingNames(const json5pp::value &value, json5pp::value &out)
{
    if (!value.is_object())
        return false;
    json5pp::value result = json5pp::object({});
    for (const auto &entry : value.as_object()) {
        if (!isBindingKey(entry.first))
            return false;
        if (!entry.second.is_string())
            return false;
        const std::string &name = entry.second.as_string();
        if (!validBindingName(name))
            return false;
        result.as_object()[entry.first] = json5pp::value(name);
    }
    out = result;
    return true;
}

} // namespace

ManagedConfigResult sanitizeManagedConfig(const std::string &rawJson)
{
    if (rawJson.empty()) {
        ManagedConfigResult result;
        result.sanitizedJson = "{}";
        return result;
    }
    if (rawJson.size() > 64 * 1024)
        return fail(INVALID_CONFIG, "config_size");

    json5pp::value parsed;
    try {
        parsed = json5pp::parse5(rawJson);
    } catch (const std::exception &) {
        return fail(INVALID_CONFIG, "json_parse");
    }
    if (!parsed.is_object())
        return fail(INVALID_CONFIG, "json_object_required");

    json5pp::value sanitized = json5pp::object({});
    auto &out = sanitized.as_object();
    for (const auto &entry : parsed.as_object()) {
        const std::string &key = entry.first;
        const json5pp::value &value = entry.second;
        const Rule *rule = findRule(key);
        if (rule == nullptr)
            return fail(INVALID_CONFIG, "unknown_key");
        switch (rule->kind) {
        case RuleKind::Bool:
            if (!value.is_boolean())
                return fail(INVALID_CONFIG, "bool_type");
            out[key] = json5pp::value(value.as_boolean());
            break;
        case RuleKind::Int:
            if (!value.is_integer())
                return fail(INVALID_CONFIG, "int_type");
            if (value.as_integer() < rule->min || value.as_integer() > rule->max)
                return fail(INVALID_CONFIG, "int_range");
            out[key] = json5pp::value(value.as_integer());
            break;
        case RuleKind::Number: {
            if (!value.is_number())
                return fail(INVALID_CONFIG, "number_type");
            const double number = value.as_number();
            if (!std::isfinite(number) || number < rule->min || number > rule->max)
                return fail(INVALID_CONFIG, "number_range");
            out[key] = json5pp::value(number);
            break;
        }
        case RuleKind::FontSubList: {
            json5pp::value list;
            if (!sanitizeFontSubList(value, list))
                return fail(INVALID_CONFIG, "font_sub");
            out[key] = list;
            break;
        }
        case RuleKind::BindingNames: {
            json5pp::value names;
            if (!sanitizeBindingNames(value, names))
                return fail(INVALID_CONFIG, "binding_names");
            out[key] = names;
            break;
        }
        }
    }

    ManagedConfigResult result;
    result.sanitizedJson = sanitized.stringify();
    return result;
}

} // namespace mkxp_host
