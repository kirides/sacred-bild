#include "net/object_refs.h"
#include "engine/sacred_addr.h"
#include "sacred/net.h"
#include "log.h"
#include "patch.h"

#include <cstring>

namespace
{
    using PumpFn = void(__fastcall*)(Sacred::cNetPlayers* self);
    PumpFn g_pump = nullptr;
    uint32_t g_requests = 0;

    // Called only while the allocation has no free ref.
    void __fastcall waitForRefs(Sacred::cNetPlayers* self)
    {
        if (!self->refsRequested)
        {
            // The last reply held no usable ref. Logged for the first and then every 10th request.
            if (g_requests++ % 10 == 0)
            {
                LOG("Object refs: none free after the server's last reply, asking again (request {})", g_requests);
            }
            Sacred::Addr::cObjectManager_requestRefs(*Sacred::Addr::g_pObjectManager, 1000);
        }
        self->awaitingRefs = 1;     // the reply clears both flags
        g_pump(self);
    }
}

void ObjectRefs::install()
{
    const uintptr_t site = Sacred::Addr::objectRefWaitPumpCall;
    if (!site || !Sacred::Addr::cObjectManager_requestRefs || !Patch::verify(site, {0xE8}))
    {
        return;
    }
    int32_t rel = 0;
    std::memcpy(&rel, reinterpret_cast<const void*>(site + 1), sizeof(rel));
    g_pump = reinterpret_cast<PumpFn>(site + 5 + rel);
    if (Patch::redirectCall(site, reinterpret_cast<const void*>(&waitForRefs)))
    {
        LOG("Object refs: waiting for the server's refs reads its reply");
    }
}
