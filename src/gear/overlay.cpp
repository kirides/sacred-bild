#include "overlay.h"
#include "log.h"
#include "patch.h"
#include "instance.h"

#include <windows.h>
#include <lua.hpp>
#include <map>
#include <detours/detours.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
    struct ModRules
    {
        std::string id;
        std::wstring dir;                                       // the mod's folder
        std::unordered_map<std::string, std::string> files;     // game path (lower case, relative) -> absolute path
        std::unordered_map<std::string, std::string> patches;   // game path -> the patch file (absolute) of a `patch:` rule
        bool saves = false;
        std::string savesRoot;                                  // absolute, no trailing backslash
        bool native = false;                                    // ships game files to merge (Weapon.pak, global.res)
        bool merged = false;                                    // the merged copies of all mods' game files (not a mod)
    };

    std::vector<ModRules> g_rules;
    std::mutex g_servedLock;
    std::unordered_map<std::string, unsigned> g_served;     // game path (lower case) -> opens served from a mod
    std::string g_gameDir;                                      // lower case, no trailing backslash
    bool g_installed = false;
    bool g_server = false;      // inside gameserver.exe: the client's mods' file rules only (no saves, no CreateProcess hook)
    constexpr const char* kHandoff = "SACREDGEAR_OVERLAY_MODS";

    std::string narrow(const std::wstring& s)
    {
        if (s.empty())
        {
            return {};
        }
        const int n = WideCharToMultiByte(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
        std::string out(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_ACP, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
        return out;
    }

    std::wstring widen(const std::string& s)
    {
        if (s.empty())
        {
            return {};
        }
        const int n = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring out(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
        return out;
    }

    std::string lower(std::string s)
    {
        for (char& c : s)
        {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return s;
    }

    std::string backslashes(std::string s)
    {
        std::replace(s.begin(), s.end(), '/', '\\');
        return s;
    }

    // The game-relative lower case form of a path the game opens ("" if it is not under the game folder).
    std::string relative(const char* path)
    {
        std::string p = lower(backslashes(path));
        while (p.rfind(".\\", 0) == 0)
        {
            p.erase(0, 2);
        }
        if (p.size() >= 2 && p[1] == ':')
        {
            if (p.rfind(g_gameDir, 0) == 0 && (p.size() == g_gameDir.size() || p[g_gameDir.size()] == '\\'))
            {
                p.erase(0, g_gameDir.size());
                while (!p.empty() && p[0] == '\\')
                {
                    p.erase(0, 1);
                }
                return p;
            }
            return {};
        }
        if (!p.empty() && p[0] == '\\')
        {
            return {};
        }
        return p;
    }

    bool exists(const std::string& path)
    {
        return GetFileAttributesW(widen(path).c_str()) != INVALID_FILE_ATTRIBUTES;
    }

    void ensureParents(const std::string& path)
    {
        std::wstring w = widen(path);
        for (size_t i = 3; i < w.size(); ++i)
        {
            if (w[i] == L'\\')
            {
                CreateDirectoryW(w.substr(0, i).c_str(), nullptr);
            }
        }
    }

    // --- delta patches: `game\path = patch:file.lua` ------------------------------------------------------------------------
    // The mod ships only what differs from the game's own file: a Lua data file `return {size = n, crc32 = c, ops = {{offset, 'hex'[, replaced]}, ...}}`
    // (offsets in the original, ascending; `hex` replaces `replaced` bytes, default as many as it has; `hex` may be a table of pieces, hex strings and `{byte, count}` fills). The first open of the file builds the patched
    // copy in the mod's `cache\` folder (rebuilt when the patch file or the original changed) and serves that; an original of another size or crc32
    // than the patch was made for is served unpatched (logged once).

    std::string g_gameDirReal;                          // as given, no trailing backslash

    uint32_t crc32Of(const unsigned char* data, size_t n)
    {
        static uint32_t table[256];
        static bool ready = false;
        if (!ready)
        {
            for (uint32_t i = 0; i < 256; ++i)
            {
                uint32_t c = i;
                for (int k = 0; k < 8; ++k)
                {
                    c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                }
                table[i] = c;
            }
            ready = true;
        }
        uint32_t c = 0xFFFFFFFFu;
        for (size_t i = 0; i < n; ++i)
        {
            c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
        }
        return c ^ 0xFFFFFFFFu;
    }

    bool readAll(const std::string& path, std::vector<unsigned char>& out)
    {
        const HANDLE h = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
        {
            return false;
        }
        LARGE_INTEGER size{};
        GetFileSizeEx(h, &size);
        out.resize(static_cast<size_t>(size.QuadPart));
        DWORD got = 0;
        const bool ok = out.empty() || (ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size());
        CloseHandle(h);
        return ok;
    }

    bool writeAll(const std::string& path, const std::vector<unsigned char>& data)
    {
        ensureParents(path);
        const std::string temp = path + ".tmp";
        const HANDLE h = CreateFileW(widen(temp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
        {
            return false;
        }
        DWORD put = 0;
        const bool ok = data.empty() || (WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &put, nullptr) && put == data.size());
        CloseHandle(h);
        if (!ok)
        {
            DeleteFileW(widen(temp).c_str());
            return false;
        }
        return MoveFileExW(widen(temp).c_str(), widen(path).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    }

    int hexValue(char c)
    {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    }

    // A text table (scripts\<lang>\global.res): u32 count; count entries {u32 id, u32 offset (from the file start + 4), u32 flags, u32 length}
    // ascending by id; then the texts, one after the other, UTF-16LE. An id can have several entries (in file order). The patch's `set` gives
    // texts by id (UTF-8, or {text|hex, flags}, or {list = {entry, ...}} for several), `remove` ids.
    struct TextEntry
    {
        uint32_t flags = 0;
        std::vector<unsigned char> text;
    };

    // One entry from the Lua value on top of the stack (a string, or {text|hex, flags}); `current` supplies the default flags.
    bool readTextEntry(lua_State* L, const TextEntry& current, TextEntry& entry, std::string& why)
    {
        entry = current;
        std::string utf8;
        bool haveText = false;
        if (lua_type(L, -1) == LUA_TSTRING)
        {
            size_t n = 0;
            const char* s = lua_tolstring(L, -1, &n);
            utf8.assign(s, n);
            haveText = true;
        }
        else if (lua_istable(L, -1))
        {
            lua_getfield(L, -1, "flags");
            if (lua_isnumber(L, -1))
            {
                entry.flags = static_cast<uint32_t>(lua_tonumber(L, -1));
            }
            lua_pop(L, 1);
            lua_getfield(L, -1, "text");
            if (lua_type(L, -1) == LUA_TSTRING)
            {
                size_t n = 0;
                const char* s = lua_tolstring(L, -1, &n);
                utf8.assign(s, n);
                haveText = true;
            }
            lua_pop(L, 1);
            if (!haveText)
            {
                lua_getfield(L, -1, "hex");
                if (lua_type(L, -1) != LUA_TSTRING)
                {
                    lua_pop(L, 1);
                    why = "a text has neither text nor hex";
                    return false;
                }
                size_t n = 0;
                const char* s = lua_tolstring(L, -1, &n);
                entry.text.clear();
                for (size_t k = 0; k + 1 < n; k += 2)
                {
                    const int hi = hexValue(s[k]), lo = hexValue(s[k + 1]);
                    if (hi < 0 || lo < 0)
                    {
                        lua_pop(L, 1);
                        why = "bad hex in a text";
                        return false;
                    }
                    entry.text.push_back(static_cast<unsigned char>(hi * 16 + lo));
                }
                lua_pop(L, 1);
            }
        }
        else
        {
            why = "a text is neither a string nor a table";
            return false;
        }
        if (haveText)
        {
            const int wide = utf8.empty() ? 0 : MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
            std::wstring w(static_cast<size_t>(wide), L'\0');
            if (wide)
            {
                MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), wide);
            }
            entry.text.assign(reinterpret_cast<const unsigned char*>(w.data()), reinterpret_cast<const unsigned char*>(w.data()) + w.size() * 2);
        }
        return true;
    }

    bool applyTextPatch(lua_State* L, int patch, const std::vector<unsigned char>& original, std::vector<unsigned char>& out, std::string& why)
    {
        std::map<uint32_t, std::vector<TextEntry>> entries;
        auto u32 = [&](size_t at) {
            uint32_t v = 0;
            std::memcpy(&v, original.data() + at, 4);
            return v;
        };
        if (original.size() < 4)
        {
            why = "the text table is too small";
            return false;
        }
        const uint32_t count = u32(0);
        if (4 + static_cast<uint64_t>(count) * 16 > original.size())
        {
            why = "the text table is damaged";
            return false;
        }
        for (uint32_t i = 0; i < count; ++i)
        {
            const size_t e = 4 + static_cast<size_t>(i) * 16;
            const uint64_t from = static_cast<uint64_t>(u32(e + 4)) + 4, length = u32(e + 12);
            if (from + length > original.size())
            {
                why = "the text table is damaged";
                return false;
            }
            TextEntry entry;
            entry.flags = u32(e + 8);
            entry.text.assign(original.begin() + static_cast<size_t>(from), original.begin() + static_cast<size_t>(from + length));
            entries[u32(e)].push_back(std::move(entry));
        }
        lua_getfield(L, patch, "remove");
        if (lua_istable(L, -1))
        {
            const int n = static_cast<int>(lua_objlen(L, -1));
            for (int i = 1; i <= n; ++i)
            {
                lua_rawgeti(L, -1, i);
                if (lua_isnumber(L, -1))
                {
                    entries.erase(static_cast<uint32_t>(lua_tonumber(L, -1)));
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        lua_getfield(L, patch, "set");
        if (lua_istable(L, -1))
        {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0)
            {
                if (!lua_isnumber(L, -2))
                {
                    why = "a text id is not a number";
                    return false;
                }
                const uint32_t id = static_cast<uint32_t>(lua_tonumber(L, -2));
                const TextEntry current = entries.count(id) && !entries[id].empty() ? entries[id].front() : TextEntry{};
                std::vector<TextEntry> list;
                bool multiple = false;
                if (lua_istable(L, -1))
                {
                    lua_getfield(L, -1, "list");
                    multiple = lua_istable(L, -1);
                    if (multiple)
                    {
                        const int n = static_cast<int>(lua_objlen(L, -1));
                        for (int k = 1; k <= n; ++k)
                        {
                            lua_rawgeti(L, -1, k);
                            TextEntry entry;
                            if (!readTextEntry(L, TextEntry{}, entry, why))
                            {
                                return false;
                            }
                            list.push_back(std::move(entry));
                            lua_pop(L, 1);
                        }
                    }
                    lua_pop(L, 1);
                }
                if (!multiple)
                {
                    TextEntry entry;
                    if (!readTextEntry(L, current, entry, why))
                    {
                        return false;
                    }
                    list.push_back(std::move(entry));
                }
                entries[id] = std::move(list);
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        out.clear();
        uint32_t total = 0;
        for (const auto& [id, list] : entries)
        {
            total += static_cast<uint32_t>(list.size());
        }
        auto put = [&](uint32_t v) {
            const unsigned char* p = reinterpret_cast<const unsigned char*>(&v);
            out.insert(out.end(), p, p + 4);
        };
        put(total);
        uint32_t offset = total * 16;
        for (const auto& [id, list] : entries)
        {
            for (const TextEntry& entry : list)
            {
                put(id);
                put(offset);
                put(entry.flags);
                put(static_cast<uint32_t>(entry.text.size()));
                offset += static_cast<uint32_t>(entry.text.size());
            }
        }
        for (const auto& [id, list] : entries)
        {
            for (const TextEntry& entry : list)
            {
                out.insert(out.end(), entry.text.begin(), entry.text.end());
            }
        }
        return true;
    }

    // A word table of records with named fields: `records = {first = word index of record 0, words = words per record, fields = {name = word in the
    // record, ...}}` and `edits = {{record = n | records = {from, to}, <field> = value, ...}, ...}` (a value is an unsigned integer or {f = float};
    // names from constants/*.lua are numbers by then). Every field of an edit is written in the record(s) it names.
    bool wordValue(lua_State* L, int index, uint32_t& word)
    {
        if (lua_isnumber(L, index))
        {
            word = static_cast<uint32_t>(static_cast<int64_t>(lua_tonumber(L, index)));
            return true;
        }
        if (lua_istable(L, index))
        {
            lua_getfield(L, index, "f");
            const bool ok = lua_isnumber(L, -1);
            const float f = static_cast<float>(ok ? lua_tonumber(L, -1) : 0.0);
            lua_pop(L, 1);
            std::memcpy(&word, &f, 4);
            return ok;
        }
        return false;
    }

    bool hasWords(lua_State* L, int patch)         // a patch made of `sections` only
    {
        lua_getfield(L, patch, "sections");
        const bool has = lua_istable(L, -1);
        lua_pop(L, 1);
        return has;
    }

    bool applyWordRecords(lua_State* L, int patch, std::vector<unsigned char>& out, std::string& why)       // `patch`: the patch or one of its `sections`
    {
        lua_getfield(L, patch, "records");
        if (!lua_istable(L, -1))
        {
            why = "a patch with edits needs a records layout";
            return false;
        }
        const int layout = lua_gettop(L);
        auto layoutNumber = [&](const char* field) {
            lua_getfield(L, layout, field);
            const double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
            lua_pop(L, 1);
            return v;
        };
        const double first = layoutNumber("first"), words = layoutNumber("words");
        lua_getfield(L, layout, "fields");
        if (first < 0 || words < 1 || !lua_istable(L, -1))
        {
            why = "bad records layout";
            return false;
        }
        const int fields = lua_gettop(L);
        lua_getfield(L, patch, "edits");
        const int count = static_cast<int>(lua_objlen(L, -1));
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, -1, i);
            const int edit = lua_gettop(L);
            double from = -1, to = -1;
            lua_getfield(L, edit, "record");
            if (lua_isnumber(L, -1))
            {
                from = to = lua_tonumber(L, -1);
            }
            lua_pop(L, 1);
            lua_getfield(L, edit, "records");
            if (lua_istable(L, -1))
            {
                lua_rawgeti(L, -1, 1);
                lua_rawgeti(L, -2, 2);
                from = lua_isnumber(L, -2) ? lua_tonumber(L, -2) : -1;
                to = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
                lua_pop(L, 2);
            }
            lua_pop(L, 1);
            if (from < 0 || to < from)
            {
                why = "edit " + std::to_string(i) + ": no record";
                return false;
            }
            lua_pushnil(L);
            while (lua_next(L, edit) != 0)
            {
                const char* key = lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : "";
                if (std::strcmp(key, "record") != 0 && std::strcmp(key, "records") != 0)
                {
                    lua_getfield(L, fields, key);
                    const double field = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
                    lua_pop(L, 1);
                    uint32_t word = 0;
                    if (field < 0 || !wordValue(L, lua_gettop(L), word))
                    {
                        why = "edit " + std::to_string(i) + ": the field " + key + " is not in the layout or its value is not a number";
                        return false;
                    }
                    for (double r = from; r <= to; r += 1)
                    {
                        const size_t at = static_cast<size_t>(first + r * words + field) * 4;
                        if (at + 4 > out.size())
                        {
                            why = "edit " + std::to_string(i) + " is past the end of the file";
                            return false;
                        }
                        std::memcpy(out.data() + at, &word, 4);
                    }
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 3);
        return true;
    }

    // A table of 32 bit words (balance.bin, sets.bin ...): `ops = {{first word index, {value, ...}}, ...}`, a value is an unsigned integer or {f = float}.
    bool applyWordPatch(lua_State* L, int patch, const std::vector<unsigned char>& original, std::vector<unsigned char>& out, std::string& why)
    {
        if (original.size() % 4)
        {
            why = "the file is not a table of 32 bit words";
            return false;
        }
        out = original;
        lua_getfield(L, patch, "edits");
        const bool records = lua_istable(L, -1);
        lua_pop(L, 1);
        if (records && !applyWordRecords(L, patch, out, why))
        {
            return false;
        }
        lua_getfield(L, patch, "sections");
        if (lua_istable(L, -1))
        {
            const int sections = static_cast<int>(lua_objlen(L, -1));
            for (int k = 1; k <= sections; ++k)
            {
                lua_rawgeti(L, -1, k);
                if (!applyWordRecords(L, lua_gettop(L), out, why))
                {
                    return false;
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        lua_getfield(L, patch, "ops");
        if (!lua_istable(L, -1) && (records || hasWords(L, patch)))
        {
            lua_pop(L, 1);
            return true;
        }
        if (!lua_istable(L, -1))
        {
            why = "the patch has no ops";
            return false;
        }
        const int count = static_cast<int>(lua_objlen(L, -1));
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, -1, i);
            lua_rawgeti(L, -1, 1);
            const double first = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
            lua_pop(L, 1);
            lua_rawgeti(L, -1, 2);
            if (first < 0 || !lua_istable(L, -1))
            {
                why = "bad op " + std::to_string(i);
                return false;
            }
            const int n = static_cast<int>(lua_objlen(L, -1));
            if ((static_cast<size_t>(first) + static_cast<size_t>(n)) * 4 > out.size())
            {
                why = "op " + std::to_string(i) + " is past the end of the file";
                return false;
            }
            for (int k = 1; k <= n; ++k)
            {
                lua_rawgeti(L, -1, k);
                uint32_t word = 0;
                if (lua_isnumber(L, -1))
                {
                    word = static_cast<uint32_t>(static_cast<int64_t>(lua_tonumber(L, -1)));
                }
                else if (lua_istable(L, -1))
                {
                    lua_getfield(L, -1, "f");
                    const float f = static_cast<float>(lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0);
                    lua_pop(L, 1);
                    std::memcpy(&word, &f, 4);
                }
                else
                {
                    why = "bad value in op " + std::to_string(i);
                    return false;
                }
                lua_pop(L, 1);
                std::memcpy(out.data() + (static_cast<size_t>(first) + static_cast<size_t>(k) - 1) * 4, &word, 4);
            }
            lua_pop(L, 2);
        }
        lua_pop(L, 1);
        return true;
    }

    // Compiled script files (FunkCode.bin, StartCode.bin): a stream of instructions `u16 opcode, u16 length (including these 4 bytes), operands`.
    // FunkCode.bin is cut into functions by the table of Vectoren.bin next to it (u32 count, then 84 byte records: char name[64], i32 start,
    // i32 length, ...). The patch (`kind = 'script'`, `file = 'funk' | 'start'`) lists edits; the names in them (CREATURE.X, OPCODE.X) come from the
    // mod's `constants/*.lua` (see loadConstants). Every edit is checked (function unique, opcode, the old bytes) before it is written:
    //   {fn, op, sector = {x, y}, [set_sector = {x, y}], [spawn = {old = {{creature, weight, group}, ...}, new = {...}}]}
    //       the FillSector instruction of the function for that sector (0x34 operand): its spawn table (the last operands, 13 bytes per entry: tag 0x19
    //       and three int32, after a 40 byte header) and/or the sector it fills;
    //   {op, var = 'Name', old = n, new = n}   the SetVar instruction `01 name\0 0B int32` of that variable;
    //   {fn, op, ins = n, at, old = 'hex', new = 'hex'}   a byte range in the n-th instruction.
    struct ScriptInstruction
    {
        size_t offset;
        unsigned opcode;
        size_t length;
    };

    bool scriptInstructions(const std::vector<unsigned char>& data, size_t begin, size_t end, std::vector<ScriptInstruction>& out)
    {
        out.clear();
        size_t at = begin;
        while (at < end)
        {
            if (at + 4 > end || at + 4 > data.size())
            {
                return false;
            }
            const unsigned opcode = data[at] | (data[at + 1] << 8);
            const size_t length = data[at + 2] | (data[at + 3] << 8);
            if (length < 4 || at + length > end)
            {
                return false;
            }
            out.push_back({at, opcode, length});
            at += length;
        }
        return true;
    }

    int32_t le32(const unsigned char* p)
    {
        return static_cast<int32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24));
    }

    void putLe32(std::vector<unsigned char>& out, int32_t value)
    {
        const uint32_t v = static_cast<uint32_t>(value);
        out.insert(out.end(), {static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8), static_cast<unsigned char>(v >> 16),
                               static_cast<unsigned char>(v >> 24)});
    }

    constexpr size_t kFillSectorHeader = 40;
    constexpr size_t kSectorAt = 10;
    constexpr size_t kSpawnEntry = 13;

    // A FillSector instruction with a spawn table: its sector.
    bool fillSectorOf(const std::vector<unsigned char>& data, const ScriptInstruction& ins, int32_t& x, int32_t& y)
    {
        if (ins.length <= kFillSectorHeader || (ins.length - kFillSectorHeader) % kSpawnEntry || data[ins.offset + 9] != 0x34 ||
            data[ins.offset + 18] != 0x35)
        {
            return false;
        }
        x = le32(data.data() + ins.offset + kSectorAt);
        y = le32(data.data() + ins.offset + kSectorAt + 4);
        return true;
    }

    // A SetVar instruction `01 name\0 0B int32`: its name and where the int32 is.
    bool setVarOf(const std::vector<unsigned char>& data, const ScriptInstruction& ins, std::string& name, size_t& valueAt)
    {
        if (ins.length < 11 || data[ins.offset + 4] != 0x01)
        {
            return false;
        }
        size_t z = ins.offset + 5;
        while (z < ins.offset + ins.length && data[z] != 0)
        {
            ++z;
        }
        if (z + 6 != ins.offset + ins.length || data[z + 1] != 0x0B)
        {
            return false;
        }
        name.assign(reinterpret_cast<const char*>(data.data()) + ins.offset + 5, z - (ins.offset + 5));
        valueAt = z + 2;
        return true;
    }

    // The bytes of the spawn table `field` (`old` / `new`) of the edit at the stack top: entries {creature, weight, group} (names or numbers).
    bool spawnBytes(lua_State* L, int edit, const char* field, std::vector<unsigned char>& out, std::string& why)
    {
        out.clear();
        lua_getfield(L, edit, "spawn");
        if (!lua_istable(L, -1))
        {
            lua_pop(L, 1);
            why = "no spawn table";
            return false;
        }
        lua_getfield(L, -1, field);
        if (!lua_istable(L, -1))
        {
            lua_pop(L, 2);
            why = std::string("spawn.") + field + " is not a table";
            return false;
        }
        const int count = static_cast<int>(lua_objlen(L, -1));
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, -1, i);
            out.push_back(0x19);
            for (const char* key : {"creature", "weight", "group"})
            {
                lua_getfield(L, -1, key);
                if (!lua_isnumber(L, -1))
                {
                    lua_pop(L, 4);
                    why = std::string("a spawn entry has no number for ") + key + " (a name that is not in constants?)";
                    return false;
                }
                putLe32(out, static_cast<int32_t>(lua_tonumber(L, -1)));
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 2);
        return true;
    }

    bool pairField(lua_State* L, int edit, const char* field, int32_t& a, int32_t& b)
    {
        lua_getfield(L, edit, field);
        bool ok = lua_istable(L, -1);
        if (ok)
        {
            lua_rawgeti(L, -1, 1);
            lua_rawgeti(L, -2, 2);
            ok = lua_isnumber(L, -2) && lua_isnumber(L, -1);
            a = static_cast<int32_t>(ok ? lua_tonumber(L, -2) : 0);
            b = static_cast<int32_t>(ok ? lua_tonumber(L, -1) : 0);
            lua_pop(L, 2);
        }
        lua_pop(L, 1);
        return ok;
    }

    bool hasField(lua_State* L, int edit, const char* field)
    {
        lua_getfield(L, edit, field);
        const bool has = !lua_isnil(L, -1);
        lua_pop(L, 1);
        return has;
    }

    bool hexField(lua_State* L, int edit, const char* field, std::vector<unsigned char>& out)
    {
        out.clear();
        lua_getfield(L, edit, field);
        if (lua_type(L, -1) == LUA_TNUMBER)             // one byte, e.g. an operand tag by its name (TAG.FLY_TO)
        {
            const double v = lua_tonumber(L, -1);
            lua_pop(L, 1);
            out.push_back(static_cast<unsigned char>(v));
            return v >= 0 && v < 256;
        }
        size_t n = 0;
        const char* hex = lua_isstring(L, -1) ? lua_tolstring(L, -1, &n) : nullptr;
        bool ok = hex && !(n & 1);
        for (size_t k = 0; ok && k < n; k += 2)
        {
            const int hi = hexValue(hex[k]), lo = hexValue(hex[k + 1]);
            ok = hi >= 0 && lo >= 0;
            out.push_back(static_cast<unsigned char>(hi * 16 + lo));
        }
        lua_pop(L, 1);
        return ok;
    }

    // Checks that `original` holds `expect` at `at` and writes `replacement` there (equal sizes, inside [begin, end)).
    bool replaceBytes(const std::vector<unsigned char>& original, std::vector<unsigned char>& out, size_t at, size_t limit,
                      const std::vector<unsigned char>& expect, const std::vector<unsigned char>& replacement, std::string& why)
    {
        if (expect.size() != replacement.size() || at + expect.size() > limit)
        {
            why = "the edit does not fit in the instruction";
            return false;
        }
        if (std::memcmp(original.data() + at, expect.data(), expect.size()) != 0)
        {
            why = "the file has other bytes than the edit expects";
            return false;
        }
        std::memcpy(out.data() + at, replacement.data(), replacement.size());
        return true;
    }

    bool applyScriptPatch(lua_State* L, int patch, const std::vector<unsigned char>& original, const std::string& originalPath,
                          std::vector<unsigned char>& out, std::string& why)
    {
        out = original;
        lua_getfield(L, patch, "file");
        const std::string file = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        const bool funk = file == "funk";
        if (!funk && file != "start")
        {
            why = "a script patch needs file = 'funk' or 'start'";
            return false;
        }
        struct Function
        {
            size_t start, length;
        };
        std::unordered_multimap<std::string, Function> functions;
        if (funk)
        {
            std::vector<unsigned char> table;
            const std::string path = originalPath.substr(0, originalPath.find_last_of('\\') + 1) + "Vectoren.bin";
            if (!readAll(path, table) || table.size() < 4)
            {
                why = "cannot read Vectoren.bin next to the file";
                return false;
            }
            const size_t count = static_cast<size_t>(le32(table.data()));
            if (4 + count * 84 > table.size())
            {
                why = "Vectoren.bin is shorter than its function count";
                return false;
            }
            for (size_t i = 0; i < count; ++i)
            {
                const unsigned char* rec = table.data() + 4 + i * 84;
                const std::string name(reinterpret_cast<const char*>(rec), strnlen(reinterpret_cast<const char*>(rec), 64));
                functions.emplace(name, Function{static_cast<size_t>(le32(rec + 64)), static_cast<size_t>(le32(rec + 68))});
            }
        }
        std::vector<ScriptInstruction> wholeFile;       // StartCode.bin: one stream
        if (!funk && !scriptInstructions(original, 0, original.size(), wholeFile))
        {
            why = "the file is not a stream of instructions";
            return false;
        }
        lua_getfield(L, patch, "edits");
        if (!lua_istable(L, -1))
        {
            why = "the patch has no edits";
            return false;
        }
        const int count = static_cast<int>(lua_objlen(L, -1));
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, -1, i);
            const int edit = lua_gettop(L);
            const std::string label = "edit " + std::to_string(i);
            auto number = [&](const char* field) {
                lua_getfield(L, edit, field);
                const double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
                lua_pop(L, 1);
                return v;
            };
            std::vector<ScriptInstruction> list;
            const std::vector<ScriptInstruction>* instructions = &wholeFile;
            if (funk)
            {
                lua_getfield(L, edit, "fn");
                const std::string name = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
                lua_pop(L, 1);
                if (functions.count(name) != 1)
                {
                    why = label + ": function " + name + " found " + std::to_string(functions.count(name)) + " times";
                    return false;
                }
                const Function f = functions.find(name)->second;
                if (f.start > original.size() || f.start + f.length > original.size() || !scriptInstructions(original, f.start, f.start + f.length, list))
                {
                    why = label + ": function " + name + " is not a run of instructions";
                    return false;
                }
                instructions = &list;
            }
            const unsigned op = static_cast<unsigned>(number("op"));
            std::string problem;
            if (hasField(L, edit, "sector"))
            {
                int32_t x = 0, y = 0;
                if (!pairField(L, edit, "sector", x, y))
                {
                    why = label + ": bad sector";
                    return false;
                }
                const double ins = number("ins");
                size_t found = 0, index = 0;
                for (size_t k = 0; k < instructions->size(); ++k)
                {
                    int32_t sx = 0, sy = 0;
                    const ScriptInstruction& s = (*instructions)[k];
                    if (s.opcode == op && fillSectorOf(original, s, sx, sy) && sx == x && sy == y && (ins < 1 || static_cast<size_t>(ins) == k + 1))
                    {
                        ++found;
                        index = k;
                    }
                }
                if (found != 1)
                {
                    why = label + ": sector " + std::to_string(x) + "/" + std::to_string(y) + " found " + std::to_string(found) + " times";
                    return false;
                }
                const ScriptInstruction& s = (*instructions)[index];
                if (hasField(L, edit, "spawn"))
                {
                    std::vector<unsigned char> oldBytes, newBytes;
                    if (!spawnBytes(L, edit, "old", oldBytes, why) || !spawnBytes(L, edit, "new", newBytes, why))
                    {
                        why = label + ": " + why;
                        return false;
                    }
                    if (s.length - kFillSectorHeader != oldBytes.size() ||
                        !replaceBytes(original, out, s.offset + kFillSectorHeader, s.offset + s.length, oldBytes, newBytes, problem))
                    {
                        why = label + ": the spawn table: " + (problem.empty() ? "another size in the file" : problem);
                        return false;
                    }
                }
                int32_t nx = 0, ny = 0;
                if (hasField(L, edit, "set_sector"))
                {
                    std::vector<unsigned char> oldBytes, newBytes;
                    putLe32(oldBytes, x);
                    putLe32(oldBytes, y);
                    if (!pairField(L, edit, "set_sector", nx, ny))
                    {
                        why = label + ": bad set_sector";
                        return false;
                    }
                    putLe32(newBytes, nx);
                    putLe32(newBytes, ny);
                    if (!replaceBytes(original, out, s.offset + kSectorAt, s.offset + s.length, oldBytes, newBytes, problem))
                    {
                        why = label + ": the sector: " + problem;
                        return false;
                    }
                }
            }
            else if (hasField(L, edit, "var"))
            {
                lua_getfield(L, edit, "var");
                const std::string var = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
                lua_pop(L, 1);
                size_t found = 0, index = 0, valueAt = 0;
                for (size_t k = 0; k < instructions->size(); ++k)
                {
                    std::string name;
                    size_t at = 0;
                    if ((*instructions)[k].opcode == op && setVarOf(original, (*instructions)[k], name, at) && name == var)
                    {
                        ++found;
                        index = k;
                        valueAt = at;
                    }
                }
                if (found != 1 || number("old") < -2147483648.0 || number("new") < -2147483648.0)
                {
                    why = label + ": SetVar " + var + " found " + std::to_string(found) + " times";
                    return false;
                }
                std::vector<unsigned char> oldBytes, newBytes;
                putLe32(oldBytes, static_cast<int32_t>(number("old")));
                putLe32(newBytes, static_cast<int32_t>(number("new")));
                const ScriptInstruction& s = (*instructions)[index];
                if (!replaceBytes(original, out, valueAt, s.offset + s.length, oldBytes, newBytes, problem))
                {
                    why = label + ": the value of " + var + ": " + problem;
                    return false;
                }
            }
            else
            {
                const double ins = number("ins"), at = number("at");
                if (ins < 1 || at < 0 || static_cast<size_t>(ins) > instructions->size() || (*instructions)[static_cast<size_t>(ins) - 1].opcode != op)
                {
                    why = label + ": the instruction is not there or has another opcode";
                    return false;
                }
                const ScriptInstruction& s = (*instructions)[static_cast<size_t>(ins) - 1];
                std::vector<unsigned char> oldBytes, newBytes;
                if (!hexField(L, edit, "old", oldBytes) || !hexField(L, edit, "new", newBytes))
                {
                    why = label + ": bad hex";
                    return false;
                }
                if (!replaceBytes(original, out, s.offset + static_cast<size_t>(at), s.offset + s.length, oldBytes, newBytes, problem))
                {
                    why = label + ": " + problem;
                    return false;
                }
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        return true;
    }

    // The mod's `constants/*.lua`: each file returns a table of names to numbers and becomes the global of its upper case name (creature.lua ->
    // CREATURE) for the patch files. They are plain data too (no libraries).
    std::vector<unsigned char> constantsFiles(const std::string& modDir)
    {
        std::vector<unsigned char> all;
        WIN32_FIND_DATAW fd;
        const HANDLE h = FindFirstFileW(widen(modDir + "\\constants\\*.lua").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE)
        {
            return all;
        }
        do
        {
            std::vector<unsigned char> text;
            if (readAll(modDir + "\\constants\\" + narrow(fd.cFileName), text))
            {
                const std::string name = narrow(fd.cFileName);
                all.insert(all.end(), name.begin(), name.end());
                all.insert(all.end(), text.begin(), text.end());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        return all;
    }

    bool loadConstants(lua_State* L, const std::string& modDir, std::string& why)
    {
        WIN32_FIND_DATAW fd;
        const HANDLE h = FindFirstFileW(widen(modDir + "\\constants\\*.lua").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE)
        {
            return true;
        }
        bool ok = true;
        do
        {
            std::string name = narrow(fd.cFileName);
            const std::string path = modDir + "\\constants\\" + name;
            name.erase(name.size() - 4);
            for (char& c : name)
            {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            if (luaL_loadfile(L, path.c_str()) != 0 || lua_pcall(L, 0, 1, 0) != 0 || !lua_istable(L, -1))
            {
                why = "cannot read constants\\" + narrow(fd.cFileName) + ": " + (lua_isstring(L, -1) ? lua_tostring(L, -1) : "no table");
                ok = false;
                break;
            }
            lua_setglobal(L, name.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        return ok;
    }

    // The bytes of a byte patch op: a hex string, or a table of pieces, each a hex string or a fill `{byte, count}` (run-length encoding of long runs
    // of one value: `{'0a0b', {0, 4096}, 'ff'}`). Appends to `out`; false on anything else (odd hex, bad digit, byte above 255, count above 1 GiB).
    bool appendOpBytes(lua_State* L, int idx, std::vector<unsigned char>& out)
    {
        const auto hexPiece = [&](const char* hex, size_t len)
        {
            if (len & 1)
            {
                return false;
            }
            for (size_t k = 0; k < len; k += 2)
            {
                const int hi = hexValue(hex[k]), lo = hexValue(hex[k + 1]);
                if (hi < 0 || lo < 0)
                {
                    return false;
                }
                out.push_back(static_cast<unsigned char>(hi * 16 + lo));
            }
            return true;
        };
        if (lua_type(L, idx) == LUA_TSTRING)
        {
            size_t len = 0;
            const char* hex = lua_tolstring(L, idx, &len);
            return hexPiece(hex, len);
        }
        if (lua_type(L, idx) != LUA_TTABLE)
        {
            return false;
        }
        const int n = static_cast<int>(lua_objlen(L, idx));
        for (int j = 1; j <= n; ++j)
        {
            lua_rawgeti(L, idx, j);
            bool ok = false;
            if (lua_type(L, -1) == LUA_TSTRING)
            {
                size_t len = 0;
                const char* hex = lua_tolstring(L, -1, &len);
                ok = hexPiece(hex, len);
            }
            else if (lua_type(L, -1) == LUA_TTABLE)
            {
                lua_rawgeti(L, -1, 1);
                lua_rawgeti(L, -2, 2);
                if (lua_isnumber(L, -2) && lua_isnumber(L, -1))
                {
                    const double value = lua_tonumber(L, -2), count = lua_tonumber(L, -1);
                    if (value >= 0 && value <= 255 && count >= 0 && count <= 1073741824.0)
                    {
                        out.insert(out.end(), static_cast<size_t>(count), static_cast<unsigned char>(value));
                        ok = true;
                    }
                }
                lua_pop(L, 2);
            }
            lua_pop(L, 1);
            if (!ok)
            {
                return false;
            }
        }
        return true;
    }

    // Applies the patch file to `original` in memory; false (and a message) if it does not fit.
    bool applyPatch(const std::string& patchFile, const std::string& originalPath, const std::string& modDir, const std::vector<unsigned char>& original,
                    std::vector<unsigned char>& out, std::string& why)
    {
        lua_State* L = luaL_newstate();      // no libraries: the file is data
        if (!L)
        {
            why = "no Lua state";
            return false;
        }
        struct Closer
        {
            lua_State* L;
            ~Closer() { lua_close(L); }
        } closer{L};
        if (!loadConstants(L, modDir, why))
        {
            return false;
        }
        if (luaL_loadfile(L, patchFile.c_str()) != 0 || lua_pcall(L, 0, 1, 0) != 0 || !lua_istable(L, -1))
        {
            why = std::string("cannot read the patch: ") + (lua_isstring(L, -1) ? lua_tostring(L, -1) : "no table");
            return false;
        }
        lua_getfield(L, -1, "kind");
        const std::string patchKind = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        if (patchKind == "script")
        {
            // no size or crc32: every edit is checked against the bytes it replaces
            return applyScriptPatch(L, lua_gettop(L), original, originalPath, out, why);
        }
        lua_getfield(L, -1, "size");
        const double size = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
        lua_pop(L, 1);
        lua_getfield(L, -1, "crc32");
        const double crc = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
        lua_pop(L, 1);
        if (size != static_cast<double>(original.size()) || (crc >= 0 && static_cast<uint32_t>(crc) != crc32Of(original.data(), original.size())))
        {
            why = "the game's file is not the one the patch was made for (size or crc32 differs)";
            return false;
        }
        lua_getfield(L, -1, "kind");
        const std::string kind = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        if (kind == "texts")
        {
            return applyTextPatch(L, lua_gettop(L), original, out, why);
        }
        if (kind == "words")
        {
            return applyWordPatch(L, lua_gettop(L), original, out, why);
        }
        lua_getfield(L, -1, "ops");
        if (!lua_istable(L, -1))
        {
            why = "the patch has no ops";
            return false;
        }
        out.clear();
        out.reserve(original.size() + 4096);
        size_t at = 0;
        std::vector<unsigned char> piece;
        const int count = static_cast<int>(lua_objlen(L, -1));
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, -1, i);
            lua_rawgeti(L, -1, 1);
            lua_rawgeti(L, -2, 2);
            lua_rawgeti(L, -3, 3);
            const double off = lua_isnumber(L, -3) ? lua_tonumber(L, -3) : -1;
            piece.clear();
            if (!appendOpBytes(L, lua_gettop(L) - 1, piece))
            {
                why = "bad data in op " + std::to_string(i);
                return false;
            }
            const size_t replaced = lua_isnumber(L, -1) ? static_cast<size_t>(lua_tonumber(L, -1)) : piece.size();
            if (off < 0 || static_cast<size_t>(off) < at || static_cast<size_t>(off) + replaced > original.size())
            {
                why = "bad op " + std::to_string(i);
                return false;
            }
            out.insert(out.end(), original.begin() + at, original.begin() + static_cast<size_t>(off));
            out.insert(out.end(), piece.begin(), piece.end());
            at = static_cast<size_t>(off) + replaced;
            lua_pop(L, 4);
        }
        out.insert(out.end(), original.begin() + at, original.end());
        return true;
    }

    std::mutex g_patchLock;
    std::unordered_map<std::string, bool> g_patchDone;      // cache path -> built (or fell back)

    // Makes sure the patched copy of `rel` exists (building it); false if the original should be served instead.
    bool ensurePatched(const ModRules& r, const std::string& rel, const std::string& patchFile, const std::string& cache)
    {
        std::lock_guard guard(g_patchLock);
        const auto done = g_patchDone.find(cache);
        if (done != g_patchDone.end())
        {
            return done->second;
        }
        bool ok = false;
        std::vector<unsigned char> original, patchText;
        const std::string originalPath = g_gameDirReal + "\\" + rel;
        if (!readAll(originalPath, original) || !readAll(patchFile, patchText))
        {
            LOG("Overlay: {}: patch {}: cannot read the original or the patch", r.id, rel);
        }
        else
        {
            // the cache stays valid while the patch file and the original are the same
            char key[96];
            const std::vector<unsigned char> constants = constantsFiles(narrow(r.dir));
            std::snprintf(key, sizeof(key), "%08x-%08x-%zu-%08x", crc32Of(patchText.data(), patchText.size()), crc32Of(original.data(), original.size()),
                          original.size(), crc32Of(constants.data(), constants.size()));
            std::vector<unsigned char> stored;
            const std::string keyFile = cache + ".key";
            if (exists(cache) && readAll(keyFile, stored) && std::string(stored.begin(), stored.end()) == key)
            {
                ok = true;
            }
            else
            {
                std::vector<unsigned char> patched;
                std::string why;
                if (!applyPatch(patchFile, originalPath, narrow(r.dir), original, patched, why))
                {
                    LOG("Overlay: {}: patch {} not applied: {}", r.id, rel, why);
                }
                else if (!writeAll(cache, patched))
                {
                    LOG("Overlay: {}: patch {}: cannot write {}", r.id, rel, cache);
                }
                else
                {
                    writeAll(keyFile, std::vector<unsigned char>(key, key + std::strlen(key)));
                    LOG("Overlay: {}: patched {} ({} -> {} bytes)", r.id, rel, original.size(), patched.size());
                    ok = true;
                }
            }
        }
        g_patchDone[cache] = ok;
        return ok;
    }

    // The mod path a game path maps to; false if no rule applies. `write`: the call may create the file.
    bool map(const char* path, std::string& out, bool write, bool count = true)
    {
        if (g_rules.empty() || !path || !*path)
        {
            return false;
        }
        const std::string rel = relative(path);
        if (rel.empty())
        {
            return false;
        }
        for (const ModRules& r : g_rules)
        {
            const auto it = r.files.find(rel);
            if (it != r.files.end() && !write)
            {
                const auto patch = r.patches.find(rel);
                if (patch != r.patches.end() && !ensurePatched(r, rel, patch->second, it->second))
                {
                    continue;       // the original is served
                }
            }
            if (it != r.files.end() && (write || exists(it->second)))
            {
                out = it->second;
                if (count)
                {
                    std::lock_guard guard(g_servedLock);
                    if (++g_served[rel] == 1 && g_server)
                    {
                        LOG("Overlay: the gameserver opened {} -> {} (mod {})", rel, out, r.id);
                    }
                }
                return true;
            }
            if (r.saves && (rel == "save" || rel.rfind("save\\", 0) == 0))
            {
                out = r.savesRoot + (rel.size() > 4 ? rel.substr(4) : std::string{});
                // keep the case the game used for the part below the folder
                if (rel.size() > 5)
                {
                    std::string orig = backslashes(path);
                    const size_t at = lower(orig).find("save\\");
                    if (at != std::string::npos)
                    {
                        out = r.savesRoot + "\\" + orig.substr(at + 5);
                    }
                }
                if (write)
                {
                    ensureParents(out);
                }
                if (count)
                {
                    std::lock_guard guard(g_servedLock);
                    ++g_served[rel];
                }
                return true;
            }
        }
        return false;
    }

    using CreateFileAFn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
    using GetFileAttributesAFn = DWORD(WINAPI*)(LPCSTR);
    using GetFileAttributesExAFn = BOOL(WINAPI*)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
    using FindFirstFileAFn = HANDLE(WINAPI*)(LPCSTR, LPWIN32_FIND_DATAA);
    using CopyFileAFn = BOOL(WINAPI*)(LPCSTR, LPCSTR, BOOL);
    using DeleteFileAFn = BOOL(WINAPI*)(LPCSTR);
    using CreateDirectoryAFn = BOOL(WINAPI*)(LPCSTR, LPSECURITY_ATTRIBUTES);
    using SetFileAttributesAFn = BOOL(WINAPI*)(LPCSTR, DWORD);

    CreateFileAFn g_createFile = nullptr;
    GetFileAttributesAFn g_getAttributes = nullptr;
    GetFileAttributesExAFn g_getAttributesEx = nullptr;
    FindFirstFileAFn g_findFirst = nullptr;
    CopyFileAFn g_copyFile = nullptr;
    DeleteFileAFn g_deleteFile = nullptr;
    CreateDirectoryAFn g_createDirectory = nullptr;
    SetFileAttributesAFn g_setAttributes = nullptr;

    HANDLE WINAPI hookCreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition,
                                  DWORD flags, HANDLE templ)
    {
        std::string mapped;
        const bool write = (access & (GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0 ||
                           (disposition != OPEN_EXISTING && disposition != TRUNCATE_EXISTING);
        if (map(name, mapped, write))
        {
            return g_createFile(mapped.c_str(), access, share, sa, disposition, flags, templ);
        }
        return g_createFile(name, access, share, sa, disposition, flags, templ);
    }

    DWORD WINAPI hookGetFileAttributesA(LPCSTR name)
    {
        std::string mapped;
        return map(name, mapped, false) ? g_getAttributes(mapped.c_str()) : g_getAttributes(name);
    }

    BOOL WINAPI hookGetFileAttributesExA(LPCSTR name, GET_FILEEX_INFO_LEVELS level, LPVOID info)
    {
        std::string mapped;
        return map(name, mapped, false) ? g_getAttributesEx(mapped.c_str(), level, info) : g_getAttributesEx(name, level, info);
    }

    HANDLE WINAPI hookFindFirstFileA(LPCSTR name, LPWIN32_FIND_DATAA data)
    {
        std::string mapped;
        return map(name, mapped, false) ? g_findFirst(mapped.c_str(), data) : g_findFirst(name, data);
    }

    BOOL WINAPI hookCopyFileA(LPCSTR from, LPCSTR to, BOOL failIfExists)
    {
        std::string a, b;
        const bool ma = map(from, a, false), mb = map(to, b, true);
        return g_copyFile(ma ? a.c_str() : from, mb ? b.c_str() : to, failIfExists);
    }

    BOOL WINAPI hookDeleteFileA(LPCSTR name)
    {
        std::string mapped;
        return map(name, mapped, false) ? g_deleteFile(mapped.c_str()) : g_deleteFile(name);
    }

    BOOL WINAPI hookCreateDirectoryA(LPCSTR name, LPSECURITY_ATTRIBUTES sa)
    {
        std::string mapped;
        return map(name, mapped, true) ? g_createDirectory(mapped.c_str(), sa) : g_createDirectory(name, sa);
    }

    BOOL WINAPI hookSetFileAttributesA(LPCSTR name, DWORD attributes)
    {
        std::string mapped;
        return map(name, mapped, false) ? g_setAttributes(mapped.c_str(), attributes) : g_setAttributes(name, attributes);
    }

    std::string trim(const std::string& s)
    {
        const size_t b = s.find_first_not_of(" \t\r");
        return b == std::string::npos ? std::string{} : s.substr(b, s.find_last_not_of(" \t\r") - b + 1);
    }

    std::string readAll(const std::wstring& path)
    {
        std::ifstream file(path, std::ios::binary);
        std::stringstream ss;
        ss << file.rdbuf();
        return ss.str();
    }

    // The player's flag for `id` in gear_mods.json (the run's own copy in an automation run): 1 on, 0 off, -1 none.
    // A scan, not a JSON parser: finds "mods", then the object of `id`, then its own "enabled" (depth 1 of that object).
    int stateFlag(const std::wstring& gameDir, const std::string& id)
    {
        const std::wstring path = Instance::automation()
            ? Instance::directory(gameDir) + L"\\gear_mods.json"
            : gameDir + L"\\mods\\gear_mods.json";
        const std::string text = readAll(path);
        size_t at = text.find("\"mods\"");
        if (at == std::string::npos)
        {
            return -1;
        }
        at = text.find("\"" + id + "\"", at);
        if (at == std::string::npos)
        {
            return -1;
        }
        at = text.find('{', at);
        if (at == std::string::npos)
        {
            return -1;
        }
        int depth = 0;
        for (size_t i = at; i < text.size(); ++i)
        {
            const char c = text[i];
            if (c == '"')
            {
                const size_t end = [&] {
                    size_t j = i + 1;
                    while (j < text.size() && text[j] != '"')
                    {
                        j += text[j] == '\\' ? 2 : 1;
                    }
                    return j;
                }();
                if (depth == 1 && text.compare(i, 9, "\"enabled\"") == 0)
                {
                    const size_t colon = text.find(':', end);
                    const size_t v = colon == std::string::npos ? colon : text.find_first_not_of(" \t\r\n", colon + 1);
                    if (v != std::string::npos)
                    {
                        return text.compare(v, 4, "true") == 0 ? 1 : text.compare(v, 5, "false") == 0 ? 0 : -1;
                    }
                }
                i = end;
            }
            else if (c == '{' || c == '[')
            {
                ++depth;
            }
            else if (c == '}' || c == ']')
            {
                if (--depth == 0)
                {
                    break;
                }
            }
        }
        return -1;
    }

    // Whether the mod is switched on, as the mod manager sees it: the player's flag, else mod.lua's top-level `enabled = false`.
    // A mod that is off gets no overlay: its files are not served and its save folder is not used.
    bool modEnabled(const std::wstring& gameDir, const std::wstring& modDir, const std::string& id)
    {
        const int flag = stateFlag(gameDir, id);
        if (flag >= 0)
        {
            return flag == 1;
        }
        std::stringstream lines(readAll(modDir + L"\\mod.lua"));
        std::string line;
        while (std::getline(lines, line))
        {
            const size_t b = line.find_first_not_of(" \t");
            if (b != std::string::npos && b <= 4 && line.compare(b, 7, "enabled") == 0)
            {
                const size_t eq = line.find('=', b + 7);
                const size_t v = eq == std::string::npos ? eq : line.find_first_not_of(" \t", eq + 1);
                if (v != std::string::npos && line.compare(v, 5, "false") == 0)
                {
                    return false;
                }
            }
        }
        return true;
    }

    using CreateProcessAFn = BOOL(WINAPI*)(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD,
                                           LPVOID, LPCSTR, LPSTARTUPINFOA, LPPROCESS_INFORMATION);
    CreateProcessAFn g_createProcess = nullptr;
    std::string g_handoff;      // the mods with file rules, comma separated

    // The gameserver that sacred.exe starts for a LAN game or a hosted game reads the data files itself (balance.bin,
    // the scripts): it must see the same ones as the client. Gear gets into it as SacredBild does, by Detours, and
    // hands it the ids of the mods the client overlays through the environment (the child inherits it).
    BOOL WINAPI hookCreateProcessA(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES processAttr, LPSECURITY_ATTRIBUTES threadAttr,
                                   BOOL inherit, DWORD flags, LPVOID env, LPCSTR dir, LPSTARTUPINFOA startup,
                                   LPPROCESS_INFORMATION info)
    {
        const char* name = app ? std::strrchr(app, '\\') : nullptr;
        if (app && _stricmp(name ? name + 1 : app, "GameServer.exe") == 0)
        {
            if (env)
            {
                LOG("Overlay: the gameserver gets its own environment: the mods' files are not handed to it");
            }
            else
            {
                SetEnvironmentVariableA(kHandoff, g_handoff.c_str());
                HMODULE self = nullptr;
                char dll[MAX_PATH] = {};
                GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(&hookCreateProcessA), &self);
                GetModuleFileNameA(self, dll, MAX_PATH);
                if (DetourCreateProcessWithDllExA(app, cmd, processAttr, threadAttr, inherit, flags, env, dir, startup, info,
                                                  dll, g_createProcess))
                {
                    LOG("Overlay: {} started with Sacred Gear, mods: {}", app, g_handoff);
                    return TRUE;
                }
                LOG("Overlay: starting {} with Sacred Gear failed ({}); starting it without", app, GetLastError());
            }
        }
        return g_createProcess(app, cmd, processAttr, threadAttr, inherit, flags, env, dir, startup, info);
    }

    void hookServerLaunch()
    {
        g_handoff.clear();
        for (const ModRules& r : g_rules)
        {
            if ((!r.files.empty() || r.native) && !r.merged)
            {
                g_handoff += (g_handoff.empty() ? "" : ",") + r.id;
            }
        }
        if (g_handoff.empty())
        {
            return;
        }
        g_createProcess = reinterpret_cast<CreateProcessAFn>(
            Patch::iat("KERNEL32.dll", "CreateProcessA", reinterpret_cast<void*>(&hookCreateProcessA)));
        if (!g_createProcess)
        {
            LOG("Overlay: CreateProcessA is not imported: a gameserver will not get the mods' files");
        }
    }

    // The mods the run uses: `-gear-mods=a,b` on the command line, else all.
    std::vector<std::string> selectedMods()
    {
        std::string cmd = GetCommandLineA();
        const size_t at = cmd.find("-gear-mods=");
        std::vector<std::string> out;
        if (at == std::string::npos)
        {
            return out;
        }
        std::string list = cmd.substr(at + 11);
        list = list.substr(0, list.find_first_of(" \t"));
        std::stringstream ss(list);
        std::string item;
        while (std::getline(ss, item, ','))
        {
            if (!item.empty())
            {
                out.push_back(item);
            }
        }
        return out;
    }

    // --- the game's own files in a mod (as the Sacred ModKit builds them) ---------------------------------------------------------
    // A mod folder in the game's layout: PAK\ITEMSnn.PAK, PAK\MODELSnn.PAK, PAK\TEXTUREnn.PAK (nn 00..15: the game's add-on paks, loaded
    // by the game itself next to its own) are served as they are; PAK\Weapon.pak and PAK\Creature.pak (records) and scripts\<language>\global.res (texts) have no
    // add-on form: every mod's are merged into copies of the game's (a later mod wins a record or text two have), built once in
    // SacredGear-native\ and served instead of the game's. The game rebuilds PAK\Models.tmp and Texture.TMP itself when the paks change.

    struct NativeSource
    {
        std::string id;
        std::string path;       // absolute
    };
    std::map<std::string, std::vector<NativeSource>> g_nativeMerges;   // game path (lower case) -> the mods' files, in mod order
    std::map<std::string, std::vector<NativeSource>> g_scriptMerges;   // script set ("bin\\type_npc_elve", lower case) -> the mods' sets
    std::vector<NativeSource> g_worldMerges;                            // the mods' World folders (Static.PAK, sectors.keyx, sectors.wldx)
    std::vector<std::pair<std::string, std::string>> g_soundPaks;       // the mods' own sound.pak (served by id, src/gear/sounds.cpp)

    // The files of a script set of the game (bin\<set>\): run once when a game starts, the functions and their table, the quest code.
    constexpr const char* kScriptFiles[] = {"startcode.bin", "funkcode.bin", "vectoren.bin", "questcode.bin", "questpoolcode.bin"};

    void findScriptSets(const std::string& dir, const std::string& relative, ModRules& rules)
    {
        if (exists(dir + "\\StartCode.bin"))
        {
            g_scriptMerges[lower(relative)].push_back({rules.id, dir});
            rules.native = true;
        }
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(widen(dir + "\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE)
        {
            return;
        }
        do
        {
            const std::string name = narrow(fd.cFileName);
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && name != "." && name != "..")
            {
                findScriptSets(dir + "\\" + name, relative + "\\" + name, rules);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    // SCRIPTS\CUSTOMMOTION.TXT: motions for slots of the game's models (MODEL = "X.GRN", then MOTION_<slot> = "Y.GRN" lines), read when
    // the game rebuilds PAK\Models.tmp. The game has none; the mods' texts are joined.
    constexpr const char* kCustomMotion = "scripts\\custommotion.txt";

    bool isAddonPak(const std::string& name)
    {
        for (const char* prefix : {"items", "models", "texture"})
        {
            const size_t n = std::strlen(prefix);
            if (name.size() == n + 6 && name.compare(0, n, prefix) == 0 && std::isdigit(static_cast<unsigned char>(name[n])) &&
                std::isdigit(static_cast<unsigned char>(name[n + 1])) && name.compare(n + 2, 4, ".pak") == 0)
            {
                return true;
            }
        }
        return false;
    }

    void readNative(const std::string& dir, ModRules& rules)
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(widen(dir + "\\PAK\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    continue;
                }
                const std::string name = lower(narrow(fd.cFileName)), game = "pak\\" + name, path = dir + "\\PAK\\" + narrow(fd.cFileName);
                if (isAddonPak(name))
                {
                    if (exists(g_gameDirReal + "\\" + game))
                    {
                        LOG("Overlay: {}: the game has its own {}: the mod's is not used (give the mod another add-on number)", rules.id, game);
                        continue;
                    }
                    for (const ModRules& other : g_rules)
                    {
                        if (other.files.count(game))
                        {
                            LOG("Overlay: {}: {} is also {}'s: {}'s is used", rules.id, game, other.id, other.id);
                        }
                    }
                    rules.files.try_emplace(game, path);
                }
                else if (name == "sound.pak")
                {
                    g_soundPaks.emplace_back(rules.id, path);
                    rules.native = true;
                }
                else if (name == "weapon.pak" || name == "creature.pak" || name == "mixed.pak" || name == "sndprofiles.pak")
                {
                    g_nativeMerges[game].push_back({rules.id, path});
                    rules.native = true;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        h = FindFirstFileW(widen(dir + "\\scripts\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                const std::string language = narrow(fd.cFileName);
                const std::string path = dir + "\\scripts\\" + language + "\\global.res";
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && language != "." && language != ".." && exists(path))
                {
                    g_nativeMerges["scripts\\" + lower(language) + "\\global.res"].push_back({rules.id, path});
                    rules.native = true;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        if (exists(dir + "\\SCRIPTS\\CUSTOMMOTION.TXT"))
        {
            g_nativeMerges[kCustomMotion].push_back({rules.id, dir + "\\SCRIPTS\\CUSTOMMOTION.TXT"});
            rules.native = true;
        }
        findScriptSets(dir + "\\bin", "bin", rules);
        if (exists(dir + "\\bin\\Balance.bin"))
        {
            g_nativeMerges["bin\\balance.bin"].push_back({rules.id, dir + "\\bin\\Balance.bin"});
            rules.native = true;
        }
        if (exists(dir + "\\World\\sectors.keyx") || exists(dir + "\\World\\Static.PAK"))
        {
            g_worldMerges.push_back({rules.id, dir + "\\World"});
            rules.native = true;
        }
    }

    bool appendText(std::vector<unsigned char>& into, const std::vector<unsigned char>& mod)
    {
        if (!into.empty() && into.back() != '\n')
        {
            into.push_back('\r');
            into.push_back('\n');
        }
        into.insert(into.end(), mod.begin(), mod.end());
        return true;
    }

    uint32_t le32At(const std::vector<unsigned char>& d, size_t at)
    {
        uint32_t v = 0;
        std::memcpy(&v, d.data() + at, 4);
        return v;
    }

    // A pak of fixed-size records keyed by a type id: a 0x100-byte header (count at +4), then the records. Weapon.pak: 0x102-byte
    // records with the item type at +0x80 (and zeroed room); Creature.pak: 0x56-byte records with the object type at +0 (the engine
    // keys a type by its last record, so a replaced record keeps its place).
    struct RecordPak
    {
        const char* signature;
        const char* name;
        size_t size;
        size_t key;
        bool lastWins;    // the engine keys a type by its last record (else the first)
    };
    constexpr RecordPak kWeaponPak{"WPN", "Weapon.pak", 0x102, 0x80, false};
    constexpr RecordPak kCreaturePak{"CIF", "Creature.pak", 0x56, 0, true};

    bool mergeRecords(const RecordPak& pak, std::vector<unsigned char>& into, const std::vector<unsigned char>& mod, std::string& why)
    {
        constexpr size_t header = 0x100;
        const size_t size = pak.size;
        if (into.size() < header || mod.size() < header || std::memcmp(into.data(), pak.signature, 3) != 0 ||
            std::memcmp(mod.data(), pak.signature, 3) != 0)
        {
            why = std::string("not a ") + pak.name;
            return false;
        }
        uint32_t count = le32At(into, 4);
        const uint32_t add = le32At(mod, 4);
        if (header + static_cast<uint64_t>(count) * size > into.size() || header + static_cast<uint64_t>(add) * size > mod.size())
        {
            why = std::string("a ") + pak.name + " is damaged";
            return false;
        }
        std::unordered_map<uint32_t, uint32_t> byType;
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t type = le32At(into, header + i * size + pak.key);
            if (pak.lastWins)
            {
                byType[type] = i;
            }
            else
            {
                byType.try_emplace(type, i);
            }
        }
        for (uint32_t k = 0; k < add; ++k)
        {
            const size_t from = header + k * size;
            const uint32_t type = le32At(mod, from + pak.key);
            const auto found = byType.find(type);
            const uint32_t index = found != byType.end() ? found->second : count++;
            byType[type] = index;
            const size_t at = header + static_cast<size_t>(index) * size;
            if (into.size() < at + size)
            {
                into.resize(at + size, 0);
            }
            std::memcpy(into.data() + at, mod.data() + from, size);
        }
        std::memcpy(into.data() + 4, &count, 4);
        return true;
    }

    // bin\Balance.bin: a file of fixed values (a block of global values and tables). A mod ships the whole file with its values; the
    // bytes in which it differs from the game's are laid over (a later mod wins a byte two change). A file of another size is refused.
    // sndProfiles.pak (SPF): a 0x100-byte header (+4 entry count, 8192), {u32 0x23, u32 offset, u32 0xB8} per entry, then the 0xB8-byte
    // profiles (char[32] name, empty in unused slots; +0x38 64 u16 sound ids: 8 events of 8 variants). A mod's pak holds its own and changed
    // profiles (the others with an empty name): each named one replaces the game's of that index.
    bool mergeProfiles(std::vector<unsigned char>& into, const std::vector<unsigned char>& mod, std::string& why)
    {
        constexpr size_t kRecord = 0xB8;
        auto count = [](const std::vector<unsigned char>& pak) {
            uint32_t n = 0;
            if (pak.size() >= 0x100 && std::memcmp(pak.data(), "SPF", 3) == 0)
            {
                std::memcpy(&n, pak.data() + 4, 4);
            }
            return pak.size() >= 0x100 + size_t(n) * 12 ? n : 0u;
        };
        const uint32_t ours = count(into), theirs = count(mod);
        if (!ours || !theirs)
        {
            why = "not a sndProfiles.pak";
            return false;
        }
        for (uint32_t i = 0; i < theirs && i < ours; ++i)
        {
            uint32_t from[3], to[3];
            std::memcpy(from, mod.data() + 0x100 + size_t(i) * 12, 12);
            std::memcpy(to, into.data() + 0x100 + size_t(i) * 12, 12);
            if (from[2] != kRecord || to[2] != kRecord || from[1] + kRecord > mod.size() || to[1] + kRecord > into.size() || mod[from[1]] == 0)
            {
                continue;
            }
            std::memcpy(into.data() + to[1], mod.data() + from[1], kRecord);
        }
        return true;
    }

    bool mergeChangedBytes(std::vector<unsigned char>& into, const std::vector<unsigned char>& game, const std::vector<unsigned char>& mod, std::string& why)
    {
        if (mod.size() != game.size())
        {
            why = "its size (" + std::to_string(mod.size()) + ") is not the game's (" + std::to_string(game.size()) + ")";
            return false;
        }
        for (size_t i = 0; i < mod.size(); ++i)
        {
            if (mod[i] != game[i])
            {
                into[i] = mod[i];
            }
        }
        return true;
    }

    // global.res: the mod's texts replace the ones of the same key (all entries of it), new keys go in key order.
    bool mergeTexts(std::vector<unsigned char>& into, const std::vector<unsigned char>& mod, std::string& why)
    {
        std::map<uint32_t, std::vector<TextEntry>> entries;
        auto read = [&](const std::vector<unsigned char>& table, bool replace) {
            if (table.size() < 4 || 4 + static_cast<uint64_t>(le32At(table, 0)) * 16 > table.size())
            {
                return false;
            }
            std::map<uint32_t, std::vector<TextEntry>> own;
            for (uint32_t i = 0, n = le32At(table, 0); i < n; ++i)
            {
                const size_t e = 4 + static_cast<size_t>(i) * 16;
                const uint64_t from = static_cast<uint64_t>(le32At(table, e + 4)) + 4, length = le32At(table, e + 12);
                if (from + length > table.size())
                {
                    return false;
                }
                TextEntry entry;
                entry.flags = le32At(table, e + 8);
                entry.text.assign(table.begin() + static_cast<size_t>(from), table.begin() + static_cast<size_t>(from + length));
                own[le32At(table, e)].push_back(std::move(entry));
            }
            for (auto& [key, list] : own)
            {
                if (replace || !entries.count(key))
                {
                    entries[key] = std::move(list);
                }
            }
            return true;
        };
        if (!read(into, false) || !read(mod, true))
        {
            why = "a text table is damaged";
            return false;
        }
        into.clear();
        uint32_t total = 0;
        for (const auto& [key, list] : entries)
        {
            total += static_cast<uint32_t>(list.size());
        }
        auto put = [&](uint32_t v) {
            const unsigned char* p = reinterpret_cast<const unsigned char*>(&v);
            into.insert(into.end(), p, p + 4);
        };
        put(total);
        uint32_t offset = total * 16;
        for (const auto& [key, list] : entries)
        {
            for (const TextEntry& entry : list)
            {
                put(key);
                put(offset);
                put(entry.flags);
                put(static_cast<uint32_t>(entry.text.size()));
                offset += static_cast<uint32_t>(entry.text.size());
            }
        }
        for (const auto& [key, list] : entries)
        {
            for (const TextEntry& entry : list)
            {
                into.insert(into.end(), entry.text.begin(), entry.text.end());
            }
        }
        return true;
    }

    // A script set in memory. Code is a list of instructions (u16 opcode, u16 size with the header, payload); the function table
    // (Vectoren.bin) holds the count, an empty entry 0 and per function 0x54 bytes: name[0x40], offset and size in FunkCode.bin, three
    // numbers of the game. The quest table follows it (a count, 0x124 bytes per quest: id, name, two numbers, the table places of the
    // quest's functions QIS_Trigger/OnEnter/OnSetUp/OnExit/OnLose<id> at +0x10C, its state at +0x120; a new game takes the places from
    // the file, and an id without a record is no quest), then other data of the game, kept as it is.
    struct ScriptFunction
    {
        std::string name;
        unsigned char tail[12]{};               // +0x48..0x54 of the entry
        std::vector<unsigned char> code;
    };

    struct ScriptSetData
    {
        std::vector<unsigned char> start, quests, questPool, rest;   // rest: after the quest table
        std::vector<ScriptFunction> functions;
        bool hasQuestTable = false;
        std::vector<std::vector<unsigned char>> questRecords;
    };

    constexpr size_t kFunctionEntry = 0x54;
    constexpr size_t kQuestRecord = 0x124;
    constexpr uint16_t kDefDialog = 0x28;

    bool readScriptSet(const std::string& dir, ScriptSetData& set, std::string& key, std::string& why)
    {
        std::vector<unsigned char> files[5];
        for (int i = 0; i < 5; ++i)
        {
            const std::string path = dir + "\\" + kScriptFiles[i];
            if (exists(path) && !readAll(path, files[i]))
            {
                why = std::string("cannot read ") + kScriptFiles[i];
                return false;
            }
            key += "-" + std::to_string(files[i].size()) + "-" + std::to_string(crc32Of(files[i].data(), files[i].size()));
        }
        set.start = std::move(files[0]);
        set.quests = std::move(files[3]);
        set.questPool = std::move(files[4]);
        const std::vector<unsigned char>& code = files[1];
        const std::vector<unsigned char>& table = files[2];
        if (table.empty())
        {
            return true;
        }
        const uint32_t count = table.size() >= 4 ? le32At(table, 0) : 0;
        const uint64_t end = 4 + static_cast<uint64_t>(count) * kFunctionEntry;
        if (count < 1 || end > table.size())
        {
            why = "Vectoren.bin is not a function table";
            return false;
        }
        for (uint32_t i = 1; i < count; ++i)
        {
            const unsigned char* e = table.data() + 4 + static_cast<size_t>(i) * kFunctionEntry;
            const uint32_t offset = le32At(table, 4 + i * kFunctionEntry + 0x40), size = le32At(table, 4 + i * kFunctionEntry + 0x44);
            if (static_cast<uint64_t>(offset) + size > code.size())
            {
                why = "a function lies outside FunkCode.bin";
                return false;
            }
            ScriptFunction f;
            f.name.assign(reinterpret_cast<const char*>(e), strnlen(reinterpret_cast<const char*>(e), 0x40));
            std::memcpy(f.tail, e + 0x48, sizeof(f.tail));
            f.code.assign(code.begin() + offset, code.begin() + offset + size);
            set.functions.push_back(std::move(f));
        }
        size_t restAt = static_cast<size_t>(end);
        if (table.size() >= restAt + 4)
        {
            const uint32_t quests = le32At(table, restAt);
            if (restAt + 4 + static_cast<uint64_t>(quests) * kQuestRecord <= table.size())
            {
                set.hasQuestTable = true;
                for (uint32_t i = 0; i < quests; ++i)
                {
                    const auto at = table.begin() + static_cast<ptrdiff_t>(restAt + 4 + i * kQuestRecord);
                    set.questRecords.emplace_back(at, at + kQuestRecord);
                }
                restAt += 4 + quests * kQuestRecord;
            }
        }
        set.rest.assign(table.begin() + static_cast<ptrdiff_t>(restAt), table.end());
        return true;
    }

    // The mod's code after the game's; its functions replace the game's of the same name (in place, so the table keeps its order) or are
    // appended; a DefDialog the mod adds names its dialog function by its place in the table (1 = the first), so it is pointed there.
    void mergeScriptSet(ScriptSetData& into, ScriptSetData&& mod)
    {
        for (ScriptFunction& f : mod.functions)
        {
            auto at = std::find_if(into.functions.begin(), into.functions.end(), [&](const ScriptFunction& g) { return g.name == f.name; });
            if (at != into.functions.end())
            {
                *at = std::move(f);
            }
            else
            {
                into.functions.push_back(std::move(f));
            }
        }
        for (size_t pos = 0; pos + 4 <= mod.start.size();)
        {
            uint16_t op = 0, size = 0;
            std::memcpy(&op, mod.start.data() + pos, 2);
            std::memcpy(&size, mod.start.data() + pos + 2, 2);
            if (size < 4 || pos + size > mod.start.size())
            {
                break;
            }
            unsigned char* p = mod.start.data() + pos + 4;
            if (op == kDefDialog && size == 4 + 80 && le32At(mod.start, pos + 4) == 0xFFFFFFFFu)
            {
                const std::string name = "Dialog:" + std::string(reinterpret_cast<const char*>(p + 4), strnlen(reinterpret_cast<const char*>(p + 4), 64));
                for (size_t i = 0; i < into.functions.size(); ++i)
                {
                    if (into.functions[i].name == name)
                    {
                        const int32_t index = static_cast<int32_t>(i + 1);
                        std::memcpy(p + 68, &index, 4);
                        break;
                    }
                }
            }
            pos += size;
        }
        for (std::vector<unsigned char>& q : mod.questRecords)
        {
            const uint32_t id = le32At(q, 0);
            if (id == 0)
            {
                continue;
            }
            if (!into.hasQuestTable)
            {
                into.hasQuestTable = true;
                into.questRecords.emplace_back(kQuestRecord, 0);   // the empty first record
            }
            auto at = std::find_if(into.questRecords.begin(), into.questRecords.end(), [&](const std::vector<unsigned char>& r) { return le32At(r, 0) == id; });
            if (at != into.questRecords.end())
            {
                *at = std::move(q);
            }
            else
            {
                into.questRecords.push_back(std::move(q));
            }
        }
        into.start.insert(into.start.end(), mod.start.begin(), mod.start.end());
        into.quests.insert(into.quests.end(), mod.quests.begin(), mod.quests.end());
        into.questPool.insert(into.questPool.end(), mod.questPool.begin(), mod.questPool.end());
    }

    // FunkCode.bin and Vectoren.bin of a set.
    void writeFunctions(const ScriptSetData& set, std::vector<unsigned char>& code, std::vector<unsigned char>& table)
    {
        const uint32_t count = static_cast<uint32_t>(set.functions.size() + 1);
        table.assign(4 + static_cast<size_t>(count) * kFunctionEntry, 0);
        std::memcpy(table.data(), &count, 4);
        code.clear();
        for (size_t i = 0; i < set.functions.size(); ++i)
        {
            const ScriptFunction& f = set.functions[i];
            unsigned char* e = table.data() + 4 + (i + 1) * kFunctionEntry;
            std::memcpy(e, f.name.data(), std::min<size_t>(f.name.size(), 0x3F));
            const uint32_t offset = static_cast<uint32_t>(code.size()), size = static_cast<uint32_t>(f.code.size());
            std::memcpy(e + 0x40, &offset, 4);
            std::memcpy(e + 0x44, &size, 4);
            std::memcpy(e + 0x48, f.tail, sizeof(f.tail));
            code.insert(code.end(), f.code.begin(), f.code.end());
        }
        if (set.hasQuestTable)
        {
            // the quests' functions by name; a name twice: the last one, as the game's own table has it
            std::unordered_map<std::string, int32_t> places;
            for (size_t i = 0; i < set.functions.size(); ++i)
            {
                places[set.functions[i].name] = static_cast<int32_t>(i + 1);
            }
            static const char* const handlers[] = {"QIS_Trigger", "QIS_OnEnter", "QIS_OnSetUp", "QIS_OnExit", "QIS_OnLose"};
            const uint32_t quests = static_cast<uint32_t>(set.questRecords.size());
            table.insert(table.end(), reinterpret_cast<const unsigned char*>(&quests), reinterpret_cast<const unsigned char*>(&quests) + 4);
            for (const std::vector<unsigned char>& record : set.questRecords)
            {
                std::vector<unsigned char> q = record;
                const uint32_t id = le32At(q, 0);
                for (int h = 0; id != 0 && h < 5; ++h)
                {
                    const auto it = places.find(handlers[h] + std::to_string(id));
                    const int32_t place = it == places.end() ? 0 : it->second;
                    std::memcpy(q.data() + 0x10C + h * 4, &place, 4);
                }
                table.insert(table.end(), q.begin(), q.end());
            }
        }
        table.insert(table.end(), set.rest.begin(), set.rest.end());
    }

    // Each script set the mods add code to: the game's set with every mod's merged in, built once in SacredGear-native\bin\<set>\.
    void buildScriptMerges(const std::string& root, ModRules& merged)
    {
        for (const auto& [set, sources] : g_scriptMerges)
        {
            ScriptSetData data;
            std::string key, why, ids;
            if (!exists(g_gameDirReal + "\\" + set + "\\StartCode.bin") || !readScriptSet(g_gameDirReal + "\\" + set, data, key, why))
            {
                LOG("Overlay: the game has no script set {}{}{}: the mods' code for it is not used", set, why.empty() ? "" : ": ", why);
                continue;
            }
            bool ok = true;
            for (const NativeSource& source : sources)
            {
                ScriptSetData mod;
                if (!readScriptSet(source.path, mod, key, why))
                {
                    LOG("Overlay: {}: script set {} not merged: {}", source.id, set, why);
                    ok = false;
                    break;
                }
                mergeScriptSet(data, std::move(mod));
                ids += (ids.empty() ? "" : ", ") + source.id;
            }
            if (!ok)
            {
                continue;
            }
            std::vector<unsigned char> files[5];
            files[0] = data.start;
            writeFunctions(data, files[1], files[2]);
            files[3] = data.quests;
            files[4] = data.questPool;
            const std::string cache = root + "\\" + set;
            std::vector<unsigned char> stored;
            if (!(exists(cache + "\\startcode.bin") && readAll(cache + "\\set.key", stored) && std::string(stored.begin(), stored.end()) == key))
            {
                bool written = true;
                for (int i = 0; i < 5 && written; ++i)
                {
                    written = writeAll(cache + "\\" + kScriptFiles[i], files[i]);
                }
                if (!written)
                {
                    LOG("Overlay: cannot write {}: the mods' code for {} is not used", cache, set);
                    continue;
                }
                writeAll(cache + "\\set.key", std::vector<unsigned char>(key.begin(), key.end()));
            }
            for (const char* file : kScriptFiles)
            {
                merged.files[set + "\\" + file] = cache + "\\" + file;
            }
            LOG("Overlay: script set {} merged from {} ({} functions)", set, ids, data.functions.size());
        }
    }

    // --- the world (World\Static.PAK, sectors.keyx, sectors.wldx) --------------------------------------------------------------
    // A mod's world files hold only what it changes, each in the game's layout (the Sacred ModKit's WorldPatch): Static.PAK a directory pak of
    // 64-byte object records that name their slot by their own id (+0x00); sectors.keyx the 0x300-byte records of the changed sectors (id at
    // +0x24, stream offset +0xEC and size +0xF0 into the mod's sectors.wldx); sectors.wldx those zlib streams. Merged over the game's, in mod
    // order (a later mod wins an object or a sector): a record replaces the game's of its id, ids after the game's last extend the pak (its
    // directory grows, the game's records move up by as much); a sector's record replaces the game's, its stream appended to a copy of the
    // game's sectors.wldx. The copies are built once in SacredGear-native\World\ (kept while the game's files, by size and time, and every
    // mod's, by size and crc, are the same). Big files: streamed, never whole in memory.

    struct FileOut
    {
        HANDLE h = INVALID_HANDLE_VALUE;
        ~FileOut()
        {
            if (h != INVALID_HANDLE_VALUE)
            {
                CloseHandle(h);
            }
        }
        bool write(const void* data, size_t n)
        {
            DWORD put = 0;
            return n == 0 || (WriteFile(h, data, static_cast<DWORD>(n), &put, nullptr) && put == n);
        }
        bool writeAt(uint64_t at, const void* data, size_t n)
        {
            LARGE_INTEGER to{};
            to.QuadPart = static_cast<LONGLONG>(at);
            return SetFilePointerEx(h, to, nullptr, FILE_BEGIN) && write(data, n);
        }
    };

    // `n` bytes of `from` (an open file, at `offset`) appended to `out`.
    bool copyRange(HANDLE from, uint64_t offset, uint64_t n, FileOut& out)
    {
        std::vector<unsigned char> buffer(4u << 20);
        LARGE_INTEGER to{};
        to.QuadPart = static_cast<LONGLONG>(offset);
        if (!SetFilePointerEx(from, to, nullptr, FILE_BEGIN))
        {
            return false;
        }
        while (n > 0)
        {
            const DWORD want = static_cast<DWORD>(std::min<uint64_t>(n, buffer.size()));
            DWORD got = 0;
            if (!ReadFile(from, buffer.data(), want, &got, nullptr) || got != want || !out.write(buffer.data(), got))
            {
                return false;
            }
            n -= got;
        }
        return true;
    }

    std::string fileStamp(const std::string& path)
    {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW(widen(path).c_str(), GetFileExInfoStandard, &a))
        {
            return "none";
        }
        return std::to_string((uint64_t(a.nFileSizeHigh) << 32) | a.nFileSizeLow) + "@" +
               std::to_string((uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime);
    }

    bool mergeStatics(const std::string& game, const std::map<uint32_t, std::array<unsigned char, 64>>& objects, const std::string& out, std::string& why)
    {
        const HANDLE in = CreateFileW(widen(game).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (in == INVALID_HANDLE_VALUE)
        {
            why = "cannot read the game's Static.PAK";
            return false;
        }
        struct Closer { HANDLE h; ~Closer() { CloseHandle(h); } } closeIn{in};
        LARGE_INTEGER size{};
        GetFileSizeEx(in, &size);
        std::vector<unsigned char> head(0x100);
        DWORD got = 0;
        if (!ReadFile(in, head.data(), 0x100, &got, nullptr) || got != 0x100 || std::memcmp(head.data(), "OBJ", 3) != 0)
        {
            why = "the game's Static.PAK is not an object pak";
            return false;
        }
        const uint32_t count = le32At(head, 4);
        std::vector<unsigned char> dir(static_cast<size_t>(count) * 12);
        if (!ReadFile(in, dir.data(), static_cast<DWORD>(dir.size()), &got, nullptr) || got != dir.size())
        {
            why = "the game's Static.PAK is damaged";
            return false;
        }
        const uint32_t total = std::max<uint32_t>(count, objects.empty() ? 0 : objects.rbegin()->first + 1);
        const uint32_t shift = (total - count) * 12;
        const uint64_t end = static_cast<uint64_t>(size.QuadPart) + shift;
        std::memcpy(head.data() + 4, &total, 4);
        std::vector<unsigned char> newDir(static_cast<size_t>(total) * 12);
        for (uint32_t i = 0; i < total; ++i)
        {
            uint32_t entry[3];
            if (i < count)
            {
                std::memcpy(entry, dir.data() + i * 12, 12);
                entry[1] += shift;
            }
            else
            {
                entry[0] = 134;
                entry[1] = static_cast<uint32_t>(end + uint64_t(i - count) * 64);
                entry[2] = 64;
            }
            std::memcpy(newDir.data() + i * 12, entry, 12);
        }
        ensureParents(out);
        FileOut o;
        o.h = CreateFileW(widen(out + ".tmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        const uint64_t records = static_cast<uint64_t>(size.QuadPart) - 0x100 - dir.size();
        std::vector<unsigned char> blank(static_cast<size_t>(total - count) * 64, 0);
        bool ok = o.h != INVALID_HANDLE_VALUE && o.write(head.data(), head.size()) && o.write(newDir.data(), newDir.size()) &&
                  copyRange(in, 0x100 + dir.size(), records, o) && o.write(blank.data(), blank.size());
        for (const auto& [id, record] : objects)
        {
            uint32_t at = 0;
            std::memcpy(&at, newDir.data() + size_t(id) * 12 + 4, 4);
            ok = ok && o.writeAt(at, record.data(), record.size());
        }
        CloseHandle(o.h);
        o.h = INVALID_HANDLE_VALUE;
        if (!ok || !MoveFileExW(widen(out + ".tmp").c_str(), widen(out).c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            DeleteFileW(widen(out + ".tmp").c_str());
            why = "cannot write " + out;
            return false;
        }
        return true;
    }

    void buildWorldMerge(const std::string& root, ModRules& merged)
    {
        if (g_worldMerges.empty())
        {
            return;
        }
        const std::string gameStatic = g_gameDirReal + "\\World\\Static.PAK", gameKeyx = g_gameDirReal + "\\World\\sectors.keyx",
                          gameWldx = g_gameDirReal + "\\World\\sectors.wldx";
        std::string key = "2-" + fileStamp(gameStatic) + "-" + fileStamp(gameKeyx) + "-" + fileStamp(gameWldx);   // 2: new sectors
        std::map<uint32_t, std::array<unsigned char, 64>> objects;
        std::map<uint32_t, std::pair<std::vector<unsigned char>, std::vector<unsigned char>>> sectors;   // id -> keyx record, stream
        std::string ids;
        for (const NativeSource& source : g_worldMerges)
        {
            std::vector<unsigned char> pak, keyx, wldx;
            readAll(source.path + "\\Static.PAK", pak);
            readAll(source.path + "\\sectors.keyx", keyx);
            readAll(source.path + "\\sectors.wldx", wldx);
            key += "-" + std::to_string(pak.size()) + "." + std::to_string(crc32Of(pak.data(), pak.size())) + "." + std::to_string(keyx.size()) + "." +
                   std::to_string(crc32Of(keyx.data(), keyx.size())) + "." + std::to_string(wldx.size()) + "." + std::to_string(crc32Of(wldx.data(), wldx.size()));
            bool used = false;
            if (pak.size() >= 0x100 && std::memcmp(pak.data(), "OBJ", 3) == 0)
            {
                for (uint32_t i = 0, n = le32At(pak, 4); i < n && 0x100 + uint64_t(i + 1) * 12 <= pak.size(); ++i)
                {
                    const uint32_t at = le32At(pak, 0x100 + i * 12 + 4), sz = le32At(pak, 0x100 + i * 12 + 8);
                    if (sz == 64 && uint64_t(at) + 64 <= pak.size())
                    {
                        std::array<unsigned char, 64> r;
                        std::memcpy(r.data(), pak.data() + at, 64);
                        objects[le32At(pak, at)] = r;
                        used = true;
                    }
                }
            }
            if (keyx.size() >= 0x100)
            {
                for (uint32_t i = 0, n = le32At(keyx, 4); i < n && 0x100 + uint64_t(i + 1) * 0x300 <= keyx.size(); ++i)
                {
                    const size_t r = 0x100 + size_t(i) * 0x300;
                    const uint32_t at = le32At(keyx, r + 0xEC), sz = le32At(keyx, r + 0xF0);
                    if (uint64_t(at) + sz <= wldx.size())
                    {
                        sectors[le32At(keyx, r + 0x24)] = {std::vector<unsigned char>(keyx.begin() + r, keyx.begin() + r + 0x300),
                                                           std::vector<unsigned char>(wldx.begin() + at, wldx.begin() + at + sz)};
                        used = true;
                    }
                }
            }
            if (used)
            {
                ids += (ids.empty() ? "" : ", ") + source.id;
            }
            else
            {
                LOG("Overlay: {}: World\\ has no object or sector records the game can use", source.id);
            }
        }
        if (ids.empty())
        {
            return;
        }
        const std::string dir = root + "\\world";
        std::vector<unsigned char> stored;
        const bool fresh = exists(dir + "\\static.pak") && exists(dir + "\\sectors.keyx") && exists(dir + "\\sectors.wldx") &&
                           readAll(dir + "\\world.key", stored) && std::string(stored.begin(), stored.end()) == key;
        if (!fresh)
        {
            std::string why;
            if (!mergeStatics(gameStatic, objects, dir + "\\static.pak", why))
            {
                LOG("Overlay: the world of {} is not used: {}", ids, why);
                return;
            }
            std::vector<unsigned char> keyx;
            if (!readAll(gameKeyx, keyx) || keyx.size() < 0x100)
            {
                LOG("Overlay: cannot read the game's sectors.keyx: the world of {} is not used", ids);
                return;
            }
            std::map<uint32_t, size_t> index;
            for (uint32_t i = 0, n = le32At(keyx, 4); i < n && 0x100 + uint64_t(i + 1) * 0x300 <= keyx.size(); ++i)
            {
                index[le32At(keyx, 0x100 + size_t(i) * 0x300 + 0x24)] = 0x100 + size_t(i) * 0x300;
            }
            if (!CopyFileW(widen(gameWldx).c_str(), widen(dir + "\\sectors.wldx.tmp").c_str(), FALSE))
            {
                LOG("Overlay: cannot copy the game's sectors.wldx: the world of {} is not used", ids);
                return;
            }
            FileOut o;
            o.h = CreateFileW(widen(dir + "\\sectors.wldx.tmp").c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            LARGE_INTEGER size{};
            bool ok = o.h != INVALID_HANDLE_VALUE && GetFileSizeEx(o.h, &size);
            uint64_t at = static_cast<uint64_t>(size.QuadPart);
            uint32_t last = 0;
            for (const auto& [id, r] : index)
            {
                last = (std::max)(last, id);
            }
            std::vector<std::pair<std::vector<unsigned char>, std::vector<unsigned char>>*> added;
            for (auto& [id, sector] : sectors)
            {
                const auto found = index.find(id);
                if (found == index.end())
                {
                    if (id > last)
                    {
                        added.push_back(&sector);   // in id order (the map's)
                    }
                    else
                    {
                        LOG("Overlay: the world: sector {} is not the game's; left out", id);
                    }
                    continue;
                }
                const uint32_t offset = static_cast<uint32_t>(at), length = static_cast<uint32_t>(sector.second.size());
                std::memcpy(sector.first.data() + 0xEC, &offset, 4);
                std::memcpy(sector.first.data() + 0xF0, &length, 4);
                std::memcpy(keyx.data() + found->second, sector.first.data(), 0x300);
                ok = ok && o.write(sector.second.data(), sector.second.size());
                at += length;
            }
            // new sectors (a mod's records with the ids after the game's last, on map cells no sector has: +0x20 row * 100 + column):
            // appended to sectors.keyx in id order, each only as the next id (the engine's list has count + 1 slots, by id; the new
            // sector's objects name it at +0x0C); their neighbours (+0x2C, eight u16: NW, N, NE, E, SE, S, SW, W) and the sectors around
            // them that point at them are set from the map cells. The engine finds a sector by its tiles (cWorld::precalcSectorLookup, a
            // 128 x 128 table built from the list), so a sector on an empty cell is part of the world.
            if (!added.empty())
            {
                std::map<uint32_t, size_t> byCell;
                for (const auto& [id, r] : index)
                {
                    byCell[le32At(keyx, r + 0x20)] = r;
                }
                uint32_t count = le32At(keyx, 4);
                std::vector<size_t> made;
                for (auto* s : added)
                {
                    auto& sector = *s;
                    const uint32_t cell = le32At(sector.first, 0x20), id = le32At(sector.first, 0x24);
                    if (byCell.contains(cell) || cell >= 100 * 100 || id != last + 1)
                    {
                        LOG("Overlay: the world: new sector {} on map cell {}, {} is not the next id or not on an empty cell; left out", id, cell % 100, cell / 100);
                        continue;
                    }
                    last = id;
                    const uint32_t offset = static_cast<uint32_t>(at), length = static_cast<uint32_t>(sector.second.size());
                    std::memcpy(sector.first.data() + 0xEC, &offset, 4);
                    std::memcpy(sector.first.data() + 0xF0, &length, 4);
                    keyx.resize(0x100 + size_t(count) * 0x300);
                    keyx.insert(keyx.end(), sector.first.begin(), sector.first.end());
                    byCell[cell] = 0x100 + size_t(count) * 0x300;
                    made.push_back(0x100 + size_t(count) * 0x300);
                    ++count;
                    ok = ok && o.write(sector.second.data(), sector.second.size());
                    at += length;
                }
                std::memcpy(keyx.data() + 4, &count, 4);
                static constexpr int dc[8] = {-1, 0, 1, 1, 1, 0, -1, -1}, dr[8] = {-1, -1, -1, 0, 1, 1, 1, 0};
                for (const size_t r : made)
                {
                    const int cell = static_cast<int>(le32At(keyx, r + 0x20)), c = cell % 100, w = cell / 100;
                    const uint16_t self = static_cast<uint16_t>(le32At(keyx, r + 0x24));
                    for (int k = 0; k < 8; ++k)
                    {
                        const int nc = c + dc[k], nr = w + dr[k];
                        const auto n = nc < 0 || nr < 0 || nc >= 100 || nr >= 100 ? byCell.end() : byCell.find(uint32_t(nr * 100 + nc));
                        const uint16_t other = n == byCell.end() ? 0 : static_cast<uint16_t>(le32At(keyx, n->second + 0x24));
                        std::memcpy(keyx.data() + r + 0x2C + k * 2, &other, 2);
                        if (n != byCell.end())
                        {
                            std::memcpy(keyx.data() + n->second + 0x2C + ((k + 4) % 8) * 2, &self, 2);
                        }
                    }
                }
                LOG("Overlay: the world: {} new sector(s), {} in all", made.size(), count);
            }
            CloseHandle(o.h);
            o.h = INVALID_HANDLE_VALUE;
            if (!ok || !MoveFileExW(widen(dir + "\\sectors.wldx.tmp").c_str(), widen(dir + "\\sectors.wldx").c_str(), MOVEFILE_REPLACE_EXISTING) ||
                !writeAll(dir + "\\sectors.keyx", keyx))
            {
                LOG("Overlay: cannot write the merged sectors: the world of {} is not used", ids);
                return;
            }
            writeAll(dir + "\\world.key", std::vector<unsigned char>(key.begin(), key.end()));
        }
        merged.files["world\\static.pak"] = dir + "\\static.pak";
        merged.files["world\\sectors.keyx"] = dir + "\\sectors.keyx";
        merged.files["world\\sectors.wldx"] = dir + "\\sectors.wldx";
        LOG("Overlay: the world merged from {} ({} objects, {} sectors{})", ids, objects.size(), sectors.size(), fresh ? ", kept" : "");
    }

    // mixed.pak (MIX): a 0x100-byte header (+4 entry count), {u32 tag 99, u32 offset, u32 size} per entry, then the sprite groups (an
    // empty group is 16 zero bytes). There is no add-on mixed pak: a mod's mixed.pak holds only its own groups (the other entries size
    // 0), put into a copy of the game's, which grows. A piece (0x40 bytes after the 16-byte group header) whose texture index (+0x20) is 0
    // names its texture in its first 32 bytes, which the engine skips: the merge puts in that texture's Texture.TMP index, counted over
    // texture.pak and the TEXTUREnn.PAK in use (nn rising, each pak's count at +4 after the ones before).
    std::unordered_map<std::string, uint32_t> g_textureIndex;   // texture name (lower case) -> Texture.TMP index
    std::string g_textureKey;                                  // the texture paks in use (part of mixed.pak's cache key)

    std::string pakEntryName(const std::vector<unsigned char>& pak, size_t at)
    {
        std::string name;
        for (size_t i = 0; i < 0x20 && at + i < pak.size() && pak[at + i] != 0; ++i)
        {
            name.push_back(static_cast<char>(pak[at + i]));
        }
        return lower(name);
    }

    void buildTextureIndex()
    {
        g_textureIndex.clear();
        uint32_t first = 0;
        const HANDLE h = CreateFileW(widen(g_gameDirReal + "\\pak\\texture.pak").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE)
        {
            unsigned char head[8]{};
            DWORD got = 0;
            if (ReadFile(h, head, sizeof(head), &got, nullptr) && got == sizeof(head))
            {
                std::memcpy(&first, head + 4, 4);
            }
            CloseHandle(h);
        }
        g_textureKey = std::to_string(first);
        for (int n = 0; n < 16; ++n)
        {
            char name[32];
            std::snprintf(name, sizeof(name), "pak\\texture%02d.pak", n);
            std::string path;
            for (const ModRules& r : g_rules)
            {
                const auto f = r.files.find(name);
                if (f != r.files.end())
                {
                    path = f->second;    // the first mod's, as served
                    break;
                }
            }
            if (path.empty() && exists(g_gameDirReal + "\\" + name))
            {
                path = g_gameDirReal + "\\" + name;
            }
            std::vector<unsigned char> pak;
            if (path.empty() || !readAll(path, pak) || pak.size() < 0x100)
            {
                continue;
            }
            const uint32_t count = le32At(pak, 4);
            g_textureKey += "-" + std::to_string(n) + ":" + std::to_string(pak.size()) + ":" + std::to_string(crc32Of(pak.data(), pak.size()));
            for (uint32_t i = 1; i < count && 0x100 + (i + 1) * 12ull <= pak.size(); ++i)
            {
                const uint32_t offset = le32At(pak, 0x100 + i * 12 + 4), size = le32At(pak, 0x100 + i * 12 + 8);
                if (size >= 0x20 && offset + static_cast<uint64_t>(size) <= pak.size())
                {
                    g_textureIndex.try_emplace(pakEntryName(pak, offset), first + i);
                }
            }
            first += count;
        }
    }

    bool readMixed(const std::vector<unsigned char>& pak, std::vector<std::vector<unsigned char>>& out)
    {
        if (pak.size() < 0x100 || std::memcmp(pak.data(), "MIX", 3) != 0)
        {
            return false;
        }
        const uint32_t count = le32At(pak, 4);
        if (0x100 + static_cast<uint64_t>(count) * 12 > pak.size())
        {
            return false;
        }
        out.assign(count, {});
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t offset = le32At(pak, 0x100 + i * 12 + 4), size = le32At(pak, 0x100 + i * 12 + 8);
            if (size > 0 && offset + static_cast<uint64_t>(size) <= pak.size())
            {
                out[i].assign(pak.begin() + offset, pak.begin() + offset + size);
            }
        }
        return true;
    }

    bool mergeMixed(std::vector<unsigned char>& into, const std::vector<unsigned char>& mod, std::string& why)
    {
        std::vector<std::vector<unsigned char>> groups, add;
        if (!readMixed(into, groups) || !readMixed(mod, add))
        {
            why = "not a mixed.pak";
            return false;
        }
        unsigned unresolved = 0;
        for (size_t id = 0; id < add.size(); ++id)
        {
            std::vector<unsigned char>& g = add[id];
            if (g.empty())
            {
                continue;
            }
            const uint32_t pieces = g.size() >= 16 ? le32At(g, 0) : 0;
            for (uint32_t p = 0; p < pieces && 16 + (p + 1) * 0x40ull <= g.size(); ++p)
            {
                const size_t at = 16 + p * 0x40;
                if (le32At(g, at + 0x20) != 0 || g[at] == 0)
                {
                    continue;
                }
                const auto found = g_textureIndex.find(pakEntryName(g, at));
                if (found == g_textureIndex.end())
                {
                    ++unresolved;
                    continue;
                }
                std::memcpy(g.data() + at + 0x20, &found->second, 4);
            }
            if (groups.size() <= id)
            {
                groups.resize(id + 1);
            }
            groups[id] = std::move(g);
        }
        if (unresolved != 0)
        {
            LOG("Overlay: mixed.pak: {} sprite piece(s) name a texture no texture pak in use has", unresolved);
        }
        const uint32_t count = static_cast<uint32_t>(groups.size());
        size_t total = 0x100 + static_cast<size_t>(count) * 12;
        for (const auto& g : groups)
        {
            total += g.empty() ? 16 : g.size();
        }
        std::vector<unsigned char> out(total, 0);
        std::memcpy(out.data(), into.data(), 0x100);
        std::memcpy(out.data() + 4, &count, 4);
        size_t at = 0x100 + static_cast<size_t>(count) * 12;
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t tag = 99, offset = static_cast<uint32_t>(at), size = groups[i].empty() ? 16 : static_cast<uint32_t>(groups[i].size());
            std::memcpy(out.data() + 0x100 + i * 12, &tag, 4);
            std::memcpy(out.data() + 0x100 + i * 12 + 4, &offset, 4);
            std::memcpy(out.data() + 0x100 + i * 12 + 8, &size, 4);
            if (!groups[i].empty())
            {
                std::memcpy(out.data() + at, groups[i].data(), size);
            }
            at += size;
        }
        into = std::move(out);
        return true;
    }

    // Builds the merged copies (kept while the game's file and every mod's are the same) and the rules that serve them.
    void buildNativeMerges()
    {
        if (g_nativeMerges.empty() && g_scriptMerges.empty() && g_worldMerges.empty())
        {
            return;
        }
        ModRules merged;
        merged.id = "(game files of the mods)";
        merged.merged = true;
        const std::string root = g_gameDirReal + "\\SacredGear-native";
        merged.dir = widen(root);
        if (g_nativeMerges.count("pak\\mixed.pak"))
        {
            buildTextureIndex();
        }
        for (const auto& [game, sources] : g_nativeMerges)
        {
            std::vector<unsigned char> data;
            if (!readAll(g_gameDirReal + "\\" + game, data) && game != kCustomMotion)
            {
                LOG("Overlay: cannot read the game's {}: the mods' records and texts for it are not used", game);
                continue;
            }
            const std::vector<unsigned char> original = data;
            std::string key = std::to_string(data.size()) + "-" + std::to_string(crc32Of(data.data(), data.size()));
            if (game == "pak\\mixed.pak")
            {
                key += "-t" + g_textureKey;
            }
            std::string ids;
            bool ok = true;
            for (const NativeSource& source : sources)
            {
                std::vector<unsigned char> mod;
                std::string why;
                if (!readAll(source.path, mod))
                {
                    LOG("Overlay: {}: cannot read {}", source.id, source.path);
                    continue;
                }
                key += "-" + std::to_string(mod.size()) + "-" + std::to_string(crc32Of(mod.data(), mod.size()));
                const bool done = game == "pak\\weapon.pak"     ? mergeRecords(kWeaponPak, data, mod, why)
                                  : game == "pak\\creature.pak" ? mergeRecords(kCreaturePak, data, mod, why)
                                  : game == "bin\\balance.bin"  ? mergeChangedBytes(data, original, mod, why)
                                  : game == kCustomMotion       ? appendText(data, mod)
                                  : game == "pak\\mixed.pak"    ? mergeMixed(data, mod, why)
                                  : game == "pak\\sndprofiles.pak" ? mergeProfiles(data, mod, why)
                                                                : mergeTexts(data, mod, why);
                if (!done)
                {
                    LOG("Overlay: {}: {} not merged: {}", source.id, game, why);
                    ok = false;
                    break;
                }
                ids += (ids.empty() ? "" : ", ") + source.id;
            }
            if (!ok || ids.empty())
            {
                continue;
            }
            const std::string cache = root + "\\" + game;
            std::vector<unsigned char> stored;
            if (!(exists(cache) && readAll(cache + ".key", stored) && std::string(stored.begin(), stored.end()) == key))
            {
                if (!writeAll(cache, data))
                {
                    LOG("Overlay: cannot write {}: the mods' records and texts for {} are not used", cache, game);
                    continue;
                }
                writeAll(cache + ".key", std::vector<unsigned char>(key.begin(), key.end()));
            }
            merged.files[game] = cache;
            LOG("Overlay: {} merged from {} ({} bytes)", game, ids, data.size());
        }
        buildScriptMerges(root, merged);
        buildWorldMerge(root, merged);
        if (!merged.files.empty())
        {
            g_rules.push_back(std::move(merged));     // last: a mod's own overlay.txt rule for the same file wins
        }
    }

    // Reads mods\<id>\overlay.txt (if there is one) and the game files of the mod.
    bool readRules(const std::wstring& modDir, const std::string& id, ModRules& rules)
    {
        rules.id = id;
        rules.dir = modDir;
        readNative(narrow(modDir), rules);
        std::ifstream file(modDir + L"\\overlay.txt");
        if (!file)
        {
            return !rules.files.empty() || rules.native;
        }
        const std::string dir = narrow(modDir);
        std::string line;
        int lineNo = 0;
        while (std::getline(file, line))
        {
            ++lineNo;
            const size_t hash = line.find('#');
            if (hash != std::string::npos)
            {
                line.erase(hash);
            }
            line = trim(line);
            if (line.empty())
            {
                continue;
            }
            const size_t eq = line.find('=');
            if (eq == std::string::npos)
            {
                LOG("Overlay: {}\\overlay.txt:{}: no '=': {}", id, lineNo, line);
                continue;
            }
            const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
            if (value.find("..") != std::string::npos || (value.size() > 1 && value[1] == ':') || value.rfind('\\', 0) == 0)
            {
                LOG("Overlay: {}\\overlay.txt:{}: the target must be inside the mod's folder: {}", id, lineNo, value);
                continue;
            }
            if (lower(key) == "saves")
            {
                if (g_server)
                {
                    continue;       // the gameserver has no savegames
                }
                rules.saves = true;
                rules.savesRoot = dir + "\\" + backslashes(value);
                while (!rules.savesRoot.empty() && rules.savesRoot.back() == '\\')
                {
                    rules.savesRoot.pop_back();
                }
                ensureParents(rules.savesRoot + "\\x");
                CreateDirectoryW(widen(rules.savesRoot).c_str(), nullptr);
            }
            else
            {
                std::string game = lower(backslashes(key));
                while (game.rfind(".\\", 0) == 0)
                {
                    game.erase(0, 2);
                }
                if (lower(value).rfind("patch:", 0) == 0)
                {
                    // a delta patch: the patch file is in the mod, the patched copy is made in cache\<game path>
                    const std::string patchFile = trim(value.substr(6));
                    rules.patches[game] = dir + "\\" + backslashes(patchFile);
                    rules.files[game] = dir + "\\cache\\" + game;
                }
                else
                {
                    rules.files[game] = dir + "\\" + backslashes(value);
                }
            }
        }
        return !rules.files.empty() || rules.saves || rules.native;
    }
}

bool Overlay::install(const std::wstring& gameDir)
{
    if (g_installed)
    {
        return true;
    }
    g_gameDirReal = narrow(gameDir);
    while (!g_gameDirReal.empty() && g_gameDirReal.back() == '\\')
    {
        g_gameDirReal.pop_back();
    }
    g_gameDir = lower(narrow(gameDir));
    while (!g_gameDir.empty() && g_gameDir.back() == '\\')
    {
        g_gameDir.pop_back();
    }
    std::vector<std::string> selected = selectedMods();
    if (g_server)
    {
        // The client decided which mods apply (the ones it overlays itself): the same ids, read from the same folder.
        selected.clear();
        char list[2048] = {};
        GetEnvironmentVariableA(kHandoff, list, sizeof(list) - 1);
        std::stringstream ss(list);
        std::string item;
        while (std::getline(ss, item, ','))
        {
            if (!item.empty())
            {
                selected.push_back(item);
            }
        }
        if (selected.empty())
        {
            return false;
        }
    }
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((gameDir + L"\\mods\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            const std::wstring name = fd.cFileName;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || name == L"." || name == L"..")
            {
                continue;
            }
            const std::string id = narrow(name);
            if (!selected.empty() && std::find(selected.begin(), selected.end(), id) == selected.end())
            {
                continue;
            }
            if (!g_server && !modEnabled(gameDir, gameDir + L"\\mods\\" + name, id))
            {
                LOG("Overlay: mod {} is switched off: no file rules, saves untouched", id);
                continue;
            }
            ModRules rules;
            if (readRules(gameDir + L"\\mods\\" + name, id, rules) && !(g_server && rules.files.empty() && !rules.native))
            {
                LOG("Overlay: mod {}: {} file rule(s){}", id, rules.files.size(),
                    rules.saves ? ", saves in " + rules.savesRoot : std::string{});
                g_rules.push_back(std::move(rules));
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    buildNativeMerges();
    if (g_rules.empty())
    {
        return false;
    }
    // The exe's imports, and SacredBild's (ddraw.dll reads the language files itself): the same kernel32 functions.
    auto hook = [](const char* name, void* replacement) {
        // gameserver.exe lacks most of these imports: not worth a log line there
        void* previous = Patch::iat("KERNEL32.dll", name, replacement, g_server);
        // SacredBild reads the language files with these two
        if (!g_server && (std::strcmp(name, "CreateFileA") == 0 || std::strcmp(name, "GetFileAttributesA") == 0))
        {
            Patch::iat("ddraw.dll", "KERNEL32.dll", name, replacement);
        }
        return previous;
    };
    g_createFile = reinterpret_cast<CreateFileAFn>(hook("CreateFileA", reinterpret_cast<void*>(&hookCreateFileA)));
    g_getAttributes = reinterpret_cast<GetFileAttributesAFn>(hook("GetFileAttributesA", reinterpret_cast<void*>(&hookGetFileAttributesA)));
    g_getAttributesEx = reinterpret_cast<GetFileAttributesExAFn>(hook("GetFileAttributesExA", reinterpret_cast<void*>(&hookGetFileAttributesExA)));
    g_findFirst = reinterpret_cast<FindFirstFileAFn>(hook("FindFirstFileA", reinterpret_cast<void*>(&hookFindFirstFileA)));
    g_copyFile = reinterpret_cast<CopyFileAFn>(hook("CopyFileA", reinterpret_cast<void*>(&hookCopyFileA)));
    g_deleteFile = reinterpret_cast<DeleteFileAFn>(hook("DeleteFileA", reinterpret_cast<void*>(&hookDeleteFileA)));
    g_createDirectory = reinterpret_cast<CreateDirectoryAFn>(hook("CreateDirectoryA", reinterpret_cast<void*>(&hookCreateDirectoryA)));
    g_setAttributes = reinterpret_cast<SetFileAttributesAFn>(hook("SetFileAttributesA", reinterpret_cast<void*>(&hookSetFileAttributesA)));
    // gameserver.exe imports only CreateFileA, FindFirstFileA and DeleteFileA of these: it needs just the open.
    g_installed = g_createFile && (g_server || (g_getAttributes && g_findFirst));
    if (!g_installed)
    {
        LOG("Overlay: the game's file functions are not imported as expected: overlay off");
        g_rules.clear();
        return false;
    }
    LOG("Overlay: the {} file functions are hooked ({} mod(s))", g_server ? "gameserver's" : "game's", g_rules.size());
    if (!g_server)
    {
        hookServerLaunch();
    }
    return true;
}

DWORD Overlay::startGameServerForTest(int seconds)
{
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string app = exe;
    app.erase(app.find_last_of('\\') + 1);
    app += "GameServer.exe";
    std::string dir = app.substr(0, app.find_last_of('\\'));
    STARTUPINFOA startup = {sizeof(startup)};
    PROCESS_INFORMATION info = {};
    // As the game starts it: through the import's hook when the overlay installed one, else the plain call.
    const BOOL ok = g_createProcess
        ? hookCreateProcessA(app.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &startup, &info)
        : CreateProcessA(app.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &startup, &info);
    if (!ok)
    {
        return 0;
    }
    WaitForSingleObject(info.hProcess, static_cast<DWORD>(seconds) * 1000);
    TerminateProcess(info.hProcess, 0);
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return info.dwProcessId;
}

bool Overlay::installServer(const std::wstring& gameDir)
{
    g_server = true;
    return install(gameDir);
}

unsigned Overlay::served(const std::string& path)
{
    std::string rel = lower(backslashes(path));
    while (rel.rfind(".\\", 0) == 0)
    {
        rel.erase(0, 2);
    }
    std::lock_guard guard(g_servedLock);
    const auto it = g_served.find(rel);
    return it == g_served.end() ? 0 : it->second;
}

std::vector<std::pair<std::string, std::string>> Overlay::soundPaks()
{
    return g_soundPaks;
}

std::string Overlay::resolve(const std::string& path)
{
    std::string mapped;
    return map(path.c_str(), mapped, false, false) ? mapped : path;
}

std::vector<std::string> Overlay::changers(const std::string& fileName)
{
    const std::string name = lower(fileName);
    const auto matches = [&name](const std::string& path) {
        return path == name || (path.size() > name.size() && path.compare(path.size() - name.size(), name.size(), name) == 0 &&
                                path[path.size() - name.size() - 1] == '\\');
    };
    std::vector<std::string> out;
    for (const ModRules& r : g_rules)
    {
        const auto has = [&matches](const auto& rules) {
            return std::any_of(rules.begin(), rules.end(), [&matches](const auto& rule) { return matches(rule.first); });
        };
        if (r.merged)
        {
            continue;
        }
        if (has(r.files) || has(r.patches))
        {
            out.push_back(r.id);
        }
    }
    for (const auto& [game, sources] : g_nativeMerges)
    {
        if (matches(game))
        {
            for (const NativeSource& source : sources)
            {
                if (std::find(out.begin(), out.end(), source.id) == out.end())
                {
                    out.push_back(source.id);
                }
            }
        }
    }
    for (const auto& [set, sources] : g_scriptMerges)
    {
        if (std::any_of(std::begin(kScriptFiles), std::end(kScriptFiles), [&](const char* file) { return matches(set + "\\" + file); }))
        {
            for (const NativeSource& source : sources)
            {
                if (std::find(out.begin(), out.end(), source.id) == out.end())
                {
                    out.push_back(source.id);
                }
            }
        }
    }
    return out;
}

bool Overlay::info(const std::string& id, size_t& files, std::string& saves)
{
    for (const ModRules& r : g_rules)
    {
        if (r.id == id)
        {
            files = r.files.size();
            saves = r.saves ? r.savesRoot : std::string{};
            return true;
        }
    }
    return false;
}
