#pragma once

#include <cstdint>
#include <cstring>

#include <minhook/src/hde/hde64.h>

namespace il2cpp::code_scan {

template <typename Visitor>
void ForEachE8Call(const uint8_t* fn, Visitor&& visit, size_t maxScan = 256) {
    if (!fn) return;
    size_t offset = 0;
    while (offset < maxScan) {
        hde64s hs{};
        unsigned len = hde64_disasm(fn + offset, &hs);
        if (len == 0 || len > 15 || (hs.flags & F_ERROR)) break;
        if (hs.opcode == 0xE8) {
            int32_t rel;
            std::memcpy(&rel, fn + offset + 1, sizeof(rel));
            if (!visit(fn + offset, fn + offset + len + rel)) break;
        }
        if (hs.opcode == 0xC3 || hs.opcode == 0xC2) break;  // ret — stop
        offset += len;
    }
}

inline bool StubIsIcall(const uint8_t* stub, const char* icallSig) {
    if (!stub || !icallSig) return false;
    size_t offset = 0;
    size_t sigLen = std::strlen(icallSig);
    while (offset < 64) {
        hde64s hs{};
        unsigned len = hde64_disasm(stub + offset, &hs);
        if (len == 0 || len > 15 || (hs.flags & F_ERROR)) break;
        if (hs.opcode == 0x8D && hs.modrm == 0x0D) {   // lea rcx,[rip+disp32]
            int32_t disp;
            std::memcpy(&disp, stub + offset + len - 4, sizeof(disp));
            const char* str = reinterpret_cast<const char*>(stub + offset + len + disp);
            if (std::strncmp(str, icallSig, sigLen + 1) == 0) return true;
        }
        if (hs.opcode == 0xC3 || hs.opcode == 0xC2) break;
        offset += len;
    }
    return false;
}

inline uintptr_t FindCallSiteIcall(const uint8_t* fn, const char* icallSig, size_t maxScan = 256) {
    if (!fn || !icallSig) return 0;
    uintptr_t site = 0;
    ForEachE8Call(fn, [&](const uint8_t* callSite, const uint8_t* target) {
        if (StubIsIcall(target, icallSig)) { site = reinterpret_cast<uintptr_t>(callSite); return false; }
        return true;
    }, maxScan);
    return site;
}

inline bool CallsIcall(const uint8_t* fn, const char* icallSig, size_t maxScan = 256) {
    return FindCallSiteIcall(fn, icallSig, maxScan) != 0;
}

}
