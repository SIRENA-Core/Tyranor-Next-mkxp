/*
 * mkxp_managed_config.h
 *
 * Strict whitelist sanitizer for the managed configuration JSON supplied by
 * the Android host. The game directory never supplies configuration: upstream
 * mkxp.json / userConfPath loading is bypassed on Android and only keys in
 * this whitelist can reach Config::readManaged().
 */

#ifndef MKXP_MANAGED_CONFIG_H
#define MKXP_MANAGED_CONFIG_H

#include "mkxp_host_contract.h"

#include <string>

namespace mkxp_host {

struct ManagedConfigResult {
    ErrorCode error = OK;
    /* Short static reason token (never contains raw input values). */
    const char *reason = nullptr;
    /* Canonical JSON containing only accepted whitelist keys ("{}" when empty). */
    std::string sanitizedJson;
};

ManagedConfigResult sanitizeManagedConfig(const std::string &rawJson);

} // namespace mkxp_host

#endif // MKXP_MANAGED_CONFIG_H
