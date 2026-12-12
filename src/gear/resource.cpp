#include "resource.h"

#include "log.h"

#include <zlib.h>

namespace Gear
{
    std::string embeddedResource(HMODULE module, const wchar_t* name)
    {
        HRSRC res = FindResourceW(module, name, MAKEINTRESOURCEW(10));
        HGLOBAL data = res ? LoadResource(module, res) : nullptr;
        const auto* bytes = data ? static_cast<const unsigned char*>(LockResource(data)) : nullptr;
        const DWORD size = bytes ? SizeofResource(module, res) : 0;
        if (size < 18 || bytes[0] != 0x1F || bytes[1] != 0x8B)
        {
            return std::string(reinterpret_cast<const char*>(bytes), size);
        }
        // gzip ends with the plain size.
        uint32_t plain = 0;
        std::memcpy(&plain, bytes + size - 4, sizeof plain);
        std::string out(plain, '\0');
        z_stream z{};
        if (inflateInit2(&z, 15 + 16) != Z_OK)
        {
            return {};
        }
        z.next_in = const_cast<Bytef*>(bytes);
        z.avail_in = size;
        z.next_out = reinterpret_cast<Bytef*>(out.data());
        z.avail_out = plain;
        const int result = inflate(&z, Z_FINISH);
        inflateEnd(&z);
        if (result != Z_STREAM_END)
        {
            LOG("Resource: inflating failed ({})", result);
            return {};
        }
        return out;
    }
}
