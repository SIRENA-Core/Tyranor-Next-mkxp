#ifndef PATH_UTIL_H
#define PATH_UTIL_H

#include <string>

namespace mkxp_path {

inline bool hasTrailingSeparator(const std::string &path)
{
    if (path.empty())
        return false;
    const char last = path[path.size() - 1];
    return last == '/' || last == '\\';
}

inline std::string ensureTrailingSeparator(const std::string &path, char sep = '/')
{
    if (path.empty() || hasTrailingSeparator(path))
        return path;
    return path + sep;
}

inline std::string joinPath(const std::string &dir, const std::string &name)
{
    if (dir.empty())
        return name;
    if (hasTrailingSeparator(dir))
        return dir + name;
    return dir + "/" + name;
}

} // namespace mkxp_path

#endif // PATH_UTIL_H
