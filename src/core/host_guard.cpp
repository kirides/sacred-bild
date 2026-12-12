#include "host_guard.h"

#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cwctype>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    // Builds Gear must never run in, by the hash of what they execute (HostGuard::exeHash): header fields a patcher
    // edits (LAA flag, checksum, timestamp), resources and signatures don't change it.
    // `hostguard_test <exe>` prints an exe's hash.
    constexpr uint64_t kBlockedHashes[] = {
        0x80314D756B151EAB,    // SacredClosedNet.exe: " Compiled on Aug 30 2005 at 15:47:06"
    };

    // The build banner the exe carries as a string, for the same builds (survives a rename and a re-stamped header).
    constexpr char kThirdPartyBanners[][40] = {
        " Compiled on Aug 30 2005 at 15:47:06",
    };

    // Words in the file name that mark a third-party exe.
    constexpr const wchar_t* kThirdPartyNames[] = {L"closednet"};

    std::wstring lower(std::wstring_view s)
    {
        std::wstring out(s);
        for (wchar_t& c : out)
        {
            c = static_cast<wchar_t>(std::towlower(c));
        }
        return out;
    }

    std::wstring fileName(std::wstring_view path)
    {
        const size_t slash = path.find_last_of(L"\\/");
        return lower(slash == std::wstring_view::npos ? path : path.substr(slash + 1));
    }

    bool hasBanner(const uint8_t* base, const IMAGE_NT_HEADERS32* nt)
    {
        const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
        {
            if (std::memcmp(section->Name, ".rsrc", 6) == 0 || !(section->Characteristics & IMAGE_SCN_MEM_READ))
            {
                continue;
            }
            const char* first = reinterpret_cast<const char*>(base + section->VirtualAddress);
            const char* last = first + section->Misc.VirtualSize;
            for (const auto& banner : kThirdPartyBanners)
            {
                const size_t n = std::strlen(banner);
                if (std::search(first, last, banner, banner + n) != last)
                {
                    return true;
                }
            }
        }
        return false;
    }
}

uint64_t HostGuard::exeHash(const wchar_t* path)
{
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return 0;
    }
    const auto readAt = [&](uint32_t offset, void* out, uint32_t size) {
        OVERLAPPED at{};
        at.Offset = offset;
        DWORD got = 0;
        return ReadFile(file, out, size, &got, &at) && got == size;
    };
    uint64_t hash = 0xCBF29CE484222325ull;     // FNV-1a
    const auto add = [&](const void* data, size_t size) {
        for (const uint8_t* p = static_cast<const uint8_t*>(data); size; --size, ++p)
        {
            hash = (hash ^ *p) * 0x100000001B3ull;
        }
    };
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS32 nt{};
    bool ok = readAt(0, &dos, sizeof(dos)) && dos.e_magic == IMAGE_DOS_SIGNATURE && readAt(dos.e_lfanew, &nt, sizeof(nt)) &&
        nt.Signature == IMAGE_NT_SIGNATURE;
    if (ok)
    {
        add(&nt.FileHeader.Machine, sizeof(nt.FileHeader.Machine));
        add(&nt.OptionalHeader.AddressOfEntryPoint, sizeof(DWORD));
        add(&nt.OptionalHeader.ImageBase, sizeof(DWORD));
        uint32_t at = dos.e_lfanew + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
        std::vector<uint8_t> buffer(64 * 1024);
        for (WORD i = 0; ok && i < nt.FileHeader.NumberOfSections; ++i, at += sizeof(IMAGE_SECTION_HEADER))
        {
            IMAGE_SECTION_HEADER section{};
            ok = readAt(at, &section, sizeof(section));
            if (!ok || std::memcmp(section.Name, ".rsrc", 6) == 0)
            {
                continue;
            }
            add(&section.VirtualAddress, sizeof(DWORD));
            add(&section.Misc.VirtualSize, sizeof(DWORD));
            add(&section.Characteristics, sizeof(DWORD));
            for (uint32_t done = 0; ok && done < section.SizeOfRawData;)
            {
                const uint32_t n = std::min<uint32_t>(section.SizeOfRawData - done, static_cast<uint32_t>(buffer.size()));
                ok = readAt(section.PointerToRawData + done, buffer.data(), n);
                add(buffer.data(), ok ? n : 0);
                done += n;
            }
        }
    }
    CloseHandle(file);
    return ok ? hash : 0;
}

HostGuard::Verdict HostGuard::classify(std::wstring_view exePath, const void* imageBase, uint64_t hash)
{
    const std::wstring name = fileName(exePath);
    if (std::find(std::begin(kBlockedHashes), std::end(kBlockedHashes), hash) != std::end(kBlockedHashes))
    {
        return {Host::ThirdParty, "the exe's code is a blocked build's"};
    }
    for (const wchar_t* word : kThirdPartyNames)
    {
        if (name.find(word) != std::wstring::npos)
        {
            return {Host::ThirdParty, "the exe's file name marks a third-party build"};
        }
    }
    if (imageBase)
    {
        const auto* base = static_cast<const uint8_t*>(imageBase);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE)
        {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE && hasBanner(base, nt))
            {
                return {Host::ThirdParty, "the exe carries a third-party build's banner string"};
            }
        }
    }
    if (name == L"gameserver.exe")
    {
        return {Host::GameServer, "the game's server"};
    }
    return {Host::Game, "not a blocked build"};
}

const HostGuard::Verdict& HostGuard::verdict()
{
    static const Verdict v = []
    {
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        return classify(path, GetModuleHandleW(nullptr), exeHash(path));
    }();
    return v;
}

bool HostGuard::gearAllowed()
{
    return verdict().host != Host::ThirdParty;
}
