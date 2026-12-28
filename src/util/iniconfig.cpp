#include "iniconfig.h"

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <iterator>

namespace {

/* Decode UTF-16 (LE/BE) to UTF-8; returns false on truncated input. */
bool appendUtf8FromUtf16(const std::string &bytes, bool littleEndian, size_t start,
                         std::string &out)
{
    size_t i = start;
    while (i + 1 < bytes.size()) {
        uint16_t unit = littleEndian
            ? static_cast<uint16_t>(static_cast<unsigned char>(bytes[i]) |
                                    (static_cast<unsigned char>(bytes[i + 1]) << 8))
            : static_cast<uint16_t>((static_cast<unsigned char>(bytes[i]) << 8) |
                                    static_cast<unsigned char>(bytes[i + 1]));
        i += 2;
        uint32_t cp = unit;
        if (unit >= 0xD800 && unit <= 0xDBFF) {
            if (i + 1 >= bytes.size())
                return false;
            uint16_t low = littleEndian
                ? static_cast<uint16_t>(static_cast<unsigned char>(bytes[i]) |
                                        (static_cast<unsigned char>(bytes[i + 1]) << 8))
                : static_cast<uint16_t>((static_cast<unsigned char>(bytes[i]) << 8) |
                                        static_cast<unsigned char>(bytes[i + 1]));
            if (low < 0xDC00 || low > 0xDFFF)
                return false;
            i += 2;
            cp = 0x10000 + ((static_cast<uint32_t>(unit - 0xD800) << 10) |
                            static_cast<uint32_t>(low - 0xDC00));
        } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
            return false;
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
    return i == bytes.size();
}

/* Normalize Game.ini bytes to UTF-8 text:
 *  - UTF-16LE/BE with BOM (common for RPG Maker XP tools on Windows)
 *  - UTF-8 with BOM
 *  - otherwise keep the original bytes (Shift-JIS/GBK/etc. handled later by Encoding::convertString). */
std::string decodeIniBytes(const std::string &raw)
{
    const unsigned char *u = reinterpret_cast<const unsigned char *>(raw.data());
    if (raw.size() >= 2 && u[0] == 0xFF && u[1] == 0xFE) {
        std::string out;
        if (appendUtf8FromUtf16(raw, true, 2, out))
            return out;
    } else if (raw.size() >= 2 && u[0] == 0xFE && u[1] == 0xFF) {
        std::string out;
        if (appendUtf8FromUtf16(raw, false, 2, out))
            return out;
    } else if (raw.size() >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) {
        return raw.substr(3);
    } else if (raw.size() >= 4 && u[1] == 0x00 && u[3] == 0x00 &&
               (u[0] == '[' || (u[0] != 0x00 && u[2] == 0x00))) {
        /* Heuristic: BOM-less UTF-16LE ASCII-ish INI. */
        std::string out;
        if (appendUtf8FromUtf16(raw, true, 0, out))
            return out;
    } else if (raw.size() >= 4 && u[0] == 0x00 && u[2] == 0x00 &&
               (u[1] == '[' || u[1] != 0x00)) {
        std::string out;
        if (appendUtf8FromUtf16(raw, false, 0, out))
            return out;
    }
    return raw;
}

} // namespace

std::string toLowerCase(const std::string& str)
{
	std::string lower = str;
	std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
	return lower;
}
 
std::string trim(const std::string& str, const std::string& chars = "\t\n\v\f\r ")
{
	std::string trimmed = str;
	trimmed.erase(trimmed.find_last_not_of(chars) + 1);
	trimmed.erase(0, trimmed.find_first_not_of(chars));
	return trimmed;
}

INIConfiguration::Section::Section (const std::string& sname) : m_Name (sname), m_PropertyMap()
{
}

bool INIConfiguration::Section::getStringProperty (const std::string& name, std::string& outPropStr) const
{
	try
	{
		outPropStr = m_PropertyMap.at(toLowerCase(name)).m_Value;
		return true;
	}
	catch (std::out_of_range& oorexcept)
	{
		return false;
	}
}

bool INIConfiguration::load (std::istream& is)
{
	if (!is.good())
	{
		return false;
	}

	std::string raw((std::istreambuf_iterator<char>(is)),
	                std::istreambuf_iterator<char>());
	if (is.bad())
	{
		return false;
	}
	std::string decoded = decodeIniBytes(raw);
	std::istringstream normalized(decoded);

	std::string currSectionName;

	std::string line;
	std::getline (normalized, line);

	while (!normalized.eof() && !normalized.bad())
	{
		if (line[0] == '[')
		{
			currSectionName = line.substr (1, line.find_last_of (']') - 1);
		}
		else if (line[0] != '#' && line.length() > 2)
		{
			int crloc = line.length() - 1;

			if (crloc >= 0  && line[crloc] == '\r') //check for Windows-style newline
				line.resize (crloc);                //and correct

			size_t equalsPos = line.find_first_of ("=");

			if (equalsPos != std::string::npos)
			{
				std::string key = line.substr (0, equalsPos);
				std::string val = line.substr (equalsPos + 1);

				addProperty (currSectionName, key , val);
			}
		}

		std::getline (normalized, line);
	}

	if (normalized.bad())
	{
		return false;
	}

	return true;
}


std::string INIConfiguration::getStringProperty(const std::string& sname, const std::string& name, const std::string& def) const
{
	auto sectionIt = m_SectionMap.find(toLowerCase(sname));

	if (sectionIt != m_SectionMap.end())
	{
		std::string prop;

		if(sectionIt->second.getStringProperty(name, prop))
		{
			return prop;
		}
	}
	
	return def;
}

void INIConfiguration::addProperty (const std::string& sname, const std::string& name, const std::string& val)
{
	if (m_SectionMap.find (toLowerCase(sname)) == m_SectionMap.end())
	{
		m_SectionMap.emplace (toLowerCase(sname), Section (sname));
	}

	Section::Property p;
	p.m_Name = trim(name);
	p.m_Value = trim(val);

	m_SectionMap.at (toLowerCase(sname)).m_PropertyMap[toLowerCase(p.m_Name)] = p;
}
