/*
 *  MinHook - The Minimalistic API Hooking Library for x64/x86
 *  Copyright (C) 2009-2017 Tsuda Kageyu.
 *  All rights reserved.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions
 *  are met:
 *
 *   1. Redistributions of source code must retain the above copyright
 *      notice, this list of conditions and the following disclaimer.
 *   2. Redistributions in binary form must reproduce the above copyright
 *      notice, this list of conditions and the following disclaimer in the
 *      documentation and/or other materials provided with the distribution.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 *  "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 *  TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 *  PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER
 *  OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 *  EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 *  PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 *  PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
 *  LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
 *  NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 *  SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include <windows.h>
#include "buffer.h"

// Size of each memory block. (= page size of VirtualAlloc)
#define MEMORY_BLOCK_SIZE 0x1000

// Max range for seeking a memory block. (= 1024MB, extended fallback = 1792MB)
#define MAX_MEMORY_RANGE          0x40000000
#define MAX_EXTENDED_MEMORY_RANGE 0x70000000
#define PREALLOC_PRIMARY_RANGE    0x30000000
#define PREALLOC_FALLBACK_RANGE   0x60000000

// Memory protection flags to check the executable address.
#define PAGE_EXECUTE_FLAGS \
    (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)

// Memory slot.
typedef struct _MEMORY_SLOT
{
    union
    {
        struct _MEMORY_SLOT *pNext;
        UINT8 buffer[MEMORY_SLOT_SIZE];
    };
} MEMORY_SLOT, *PMEMORY_SLOT;

// Memory block info. Placed at the head of each block.
typedef struct _MEMORY_BLOCK
{
    struct _MEMORY_BLOCK *pNext;
    PMEMORY_SLOT pFree;         // First element of the free slot list.
    UINT usedCount;
    BOOL isPreallocated;
} MEMORY_BLOCK, *PMEMORY_BLOCK;

//-------------------------------------------------------------------------
// Global Variables:
//-------------------------------------------------------------------------

// First element of the memory block list.
PMEMORY_BLOCK g_pMemoryBlocks;

//-------------------------------------------------------------------------
VOID InitializeBuffer(VOID)
{
    // Nothing to do for now.
}

//-------------------------------------------------------------------------
VOID UninitializeBuffer(VOID)
{
    PMEMORY_BLOCK pBlock = g_pMemoryBlocks;
    g_pMemoryBlocks = NULL;

    while (pBlock)
    {
        PMEMORY_BLOCK pNext = pBlock->pNext;
        VirtualFree(pBlock, 0, MEM_RELEASE);
        pBlock = pNext;
    }
}

//-------------------------------------------------------------------------
#if defined(_M_X64) || defined(__x86_64__)
static LPVOID FindPrevFreeRegion(LPVOID pAddress, LPVOID pMinAddr, DWORD dwAllocationGranularity)
{
    ULONG_PTR tryAddr = (ULONG_PTR)pAddress;

    // Round down to the allocation granularity.
    tryAddr -= tryAddr % dwAllocationGranularity;

    // Start from the previous allocation granularity multiply.
    tryAddr -= dwAllocationGranularity;

    while (tryAddr >= (ULONG_PTR)pMinAddr)
    {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery((LPVOID)tryAddr, &mbi, sizeof(mbi)) == 0)
            break;

        if (mbi.State == MEM_FREE)
            return (LPVOID)tryAddr;

        if ((ULONG_PTR)mbi.AllocationBase < dwAllocationGranularity)
            break;

        tryAddr = (ULONG_PTR)mbi.AllocationBase - dwAllocationGranularity;
    }

    return NULL;
}
#endif

//-------------------------------------------------------------------------
#if defined(_M_X64) || defined(__x86_64__)
static LPVOID FindNextFreeRegion(LPVOID pAddress, LPVOID pMaxAddr, DWORD dwAllocationGranularity)
{
    ULONG_PTR tryAddr = (ULONG_PTR)pAddress;

    // Round down to the allocation granularity.
    tryAddr -= tryAddr % dwAllocationGranularity;

    // Start from the next allocation granularity multiply.
    tryAddr += dwAllocationGranularity;

    while (tryAddr <= (ULONG_PTR)pMaxAddr)
    {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery((LPVOID)tryAddr, &mbi, sizeof(mbi)) == 0)
            break;

        if (mbi.State == MEM_FREE)
            return (LPVOID)tryAddr;

        tryAddr = (ULONG_PTR)mbi.BaseAddress + mbi.RegionSize;

        // Round up to the next allocation granularity.
        tryAddr += dwAllocationGranularity - 1;
        tryAddr -= tryAddr % dwAllocationGranularity;
    }

    return NULL;
}
#endif

//-------------------------------------------------------------------------
#if defined(_M_X64) || defined(__x86_64__)
static VOID ComputeSearchBounds(
    LPVOID pOrigin, ULONG_PTR maxRange, const SYSTEM_INFO* psi,
    ULONG_PTR* pMinAddr, ULONG_PTR* pMaxAddr)
{
    ULONG_PTR minAddr = (ULONG_PTR)psi->lpMinimumApplicationAddress;
    ULONG_PTR maxAddr = (ULONG_PTR)psi->lpMaximumApplicationAddress;

    if ((ULONG_PTR)pOrigin > maxRange && minAddr < (ULONG_PTR)pOrigin - maxRange)
        minAddr = (ULONG_PTR)pOrigin - maxRange;

    if (maxAddr >= maxRange && (ULONG_PTR)pOrigin <= maxAddr - maxRange)
        maxAddr = (ULONG_PTR)pOrigin + maxRange;

    if (maxAddr >= MEMORY_BLOCK_SIZE - 1)
        maxAddr -= MEMORY_BLOCK_SIZE - 1;

    *pMinAddr = minAddr;
    *pMaxAddr = maxAddr;
}
#endif

//-------------------------------------------------------------------------
static PMEMORY_BLOCK RegisterMemoryBlock(PMEMORY_BLOCK pBlock)
{
    PMEMORY_SLOT pSlot = (PMEMORY_SLOT)pBlock + 1;
    pBlock->pFree = NULL;
    pBlock->usedCount = 0;
    pBlock->isPreallocated = FALSE;
    do
    {
        pSlot->pNext = pBlock->pFree;
        pBlock->pFree = pSlot;
        pSlot++;
    } while ((ULONG_PTR)pSlot - (ULONG_PTR)pBlock <= MEMORY_BLOCK_SIZE - MEMORY_SLOT_SIZE);

    pBlock->pNext = g_pMemoryBlocks;
    g_pMemoryBlocks = pBlock;
    return pBlock;
}

//-------------------------------------------------------------------------
static PMEMORY_BLOCK FindExistingBlockInBounds(ULONG_PTR minAddr, ULONG_PTR maxAddr)
{
    PMEMORY_BLOCK pBlock;
    for (pBlock = g_pMemoryBlocks; pBlock != NULL; pBlock = pBlock->pNext)
    {
#if defined(_M_X64) || defined(__x86_64__)
        if ((ULONG_PTR)pBlock < minAddr || (ULONG_PTR)pBlock >= maxAddr)
            continue;
#else
        UNREFERENCED_PARAMETER(minAddr);
        UNREFERENCED_PARAMETER(maxAddr);
#endif
        if (pBlock->pFree != NULL)
            return pBlock;
    }
    return NULL;
}

//-------------------------------------------------------------------------
static PMEMORY_BLOCK AllocBlockInBounds(
    LPVOID pOrigin, ULONG_PTR minAddr, ULONG_PTR maxAddr, const SYSTEM_INFO* psi)
{
    PMEMORY_BLOCK pBlock = NULL;

#if defined(_M_X64) || defined(__x86_64__)
    if (maxAddr < minAddr)
        return NULL;

    // Alloc a new block above if not found.
    {
        LPVOID pAlloc = pOrigin;
        while ((ULONG_PTR)pAlloc >= minAddr)
        {
            pAlloc = FindPrevFreeRegion(pAlloc, (LPVOID)minAddr, psi->dwAllocationGranularity);
            if (pAlloc == NULL)
                break;

            pBlock = (PMEMORY_BLOCK)VirtualAlloc(
                pAlloc, MEMORY_BLOCK_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (pBlock != NULL)
                break;
        }
    }

    // Alloc a new block below if not found.
    if (pBlock == NULL)
    {
        LPVOID pAlloc = pOrigin;
        while ((ULONG_PTR)pAlloc <= maxAddr)
        {
            pAlloc = FindNextFreeRegion(pAlloc, (LPVOID)maxAddr, psi->dwAllocationGranularity);
            if (pAlloc == NULL)
                break;

            pBlock = (PMEMORY_BLOCK)VirtualAlloc(
                pAlloc, MEMORY_BLOCK_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (pBlock != NULL)
                break;
        }
    }
#else
    UNREFERENCED_PARAMETER(pOrigin);
    UNREFERENCED_PARAMETER(minAddr);
    UNREFERENCED_PARAMETER(maxAddr);
    UNREFERENCED_PARAMETER(psi);
    // In x86 mode, a memory block can be placed anywhere.
    pBlock = (PMEMORY_BLOCK)VirtualAlloc(
        NULL, MEMORY_BLOCK_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
#endif

    if (pBlock != NULL)
        RegisterMemoryBlock(pBlock);

    return pBlock;
}

//-------------------------------------------------------------------------
static PMEMORY_BLOCK GetMemoryBlockInRange(LPVOID pOrigin, ULONG_PTR maxRange, const SYSTEM_INFO* psi)
{
    ULONG_PTR minAddr = 0;
    ULONG_PTR maxAddr = 0;
    PMEMORY_BLOCK pBlock;

#if defined(_M_X64) || defined(__x86_64__)
    ComputeSearchBounds(pOrigin, maxRange, psi, &minAddr, &maxAddr);
#else
    UNREFERENCED_PARAMETER(maxRange);
#endif

    pBlock = FindExistingBlockInBounds(minAddr, maxAddr);
    if (pBlock != NULL)
        return pBlock;

    return AllocBlockInBounds(pOrigin, minAddr, maxAddr, psi);
}

//-------------------------------------------------------------------------
static PMEMORY_BLOCK GetMemoryBlock(LPVOID pOrigin)
{
    SYSTEM_INFO si;
    PMEMORY_BLOCK pBlock;

    GetSystemInfo(&si);

    pBlock = GetMemoryBlockInRange(pOrigin, MAX_MEMORY_RANGE, &si);
    if (pBlock != NULL)
        return pBlock;

#if defined(_M_X64) || defined(__x86_64__)
    pBlock = GetMemoryBlockInRange(pOrigin, MAX_EXTENDED_MEMORY_RANGE, &si);
#endif

    return pBlock;
}

//-------------------------------------------------------------------------
UINT PreallocateBuffers(LPVOID pOrigin, UINT blockCount)
{
    SYSTEM_INFO si;
    UINT allocated = 0;
    ULONG_PTR minAddr = 0;
    ULONG_PTR maxAddr = 0;
    PMEMORY_BLOCK pBlock;

    if (pOrigin == NULL || blockCount == 0)
        return 0;

    GetSystemInfo(&si);

#if defined(_M_X64) || defined(__x86_64__)
    ComputeSearchBounds(pOrigin, PREALLOC_PRIMARY_RANGE, &si, &minAddr, &maxAddr);
    while (allocated < blockCount && (pBlock = AllocBlockInBounds(pOrigin, minAddr, maxAddr, &si)) != NULL)
    {
        pBlock->isPreallocated = TRUE;
        ++allocated;
    }

    if (allocated < blockCount)
    {
        ComputeSearchBounds(pOrigin, PREALLOC_FALLBACK_RANGE, &si, &minAddr, &maxAddr);
        while (allocated < blockCount && (pBlock = AllocBlockInBounds(pOrigin, minAddr, maxAddr, &si)) != NULL)
        {
            pBlock->isPreallocated = TRUE;
            ++allocated;
        }
    }
#else
    while (allocated < blockCount && (pBlock = AllocBlockInBounds(pOrigin, minAddr, maxAddr, &si)) != NULL)
    {
        pBlock->isPreallocated = TRUE;
        ++allocated;
    }
#endif

    return allocated;
}

//-------------------------------------------------------------------------
LPVOID AllocateBuffer(LPVOID pOrigin)
{
    PMEMORY_SLOT  pSlot;
    PMEMORY_BLOCK pBlock = GetMemoryBlock(pOrigin);
    if (pBlock == NULL)
        return NULL;

    // Remove an unused slot from the list.
    pSlot = pBlock->pFree;
    pBlock->pFree = pSlot->pNext;
    pBlock->usedCount++;
#ifdef _DEBUG
    // Fill the slot with INT3 for debugging.
    memset(pSlot, 0xCC, sizeof(MEMORY_SLOT));
#endif
    return pSlot;
}

//-------------------------------------------------------------------------
VOID FreeBuffer(LPVOID pBuffer)
{
    PMEMORY_BLOCK pBlock = g_pMemoryBlocks;
    PMEMORY_BLOCK pPrev = NULL;
    ULONG_PTR pTargetBlock = ((ULONG_PTR)pBuffer / MEMORY_BLOCK_SIZE) * MEMORY_BLOCK_SIZE;

    while (pBlock != NULL)
    {
        if ((ULONG_PTR)pBlock == pTargetBlock)
        {
            PMEMORY_SLOT pSlot = (PMEMORY_SLOT)pBuffer;
#ifdef _DEBUG
            // Clear the released slot for debugging.
            memset(pSlot, 0x00, sizeof(MEMORY_SLOT));
#endif
            // Restore the released slot to the list.
            pSlot->pNext = pBlock->pFree;
            pBlock->pFree = pSlot;
            pBlock->usedCount--;

            // Free if unused (keep preallocated blocks pinned until UninitializeBuffer).
            if (pBlock->usedCount == 0 && !pBlock->isPreallocated)
            {
                if (pPrev)
                    pPrev->pNext = pBlock->pNext;
                else
                    g_pMemoryBlocks = pBlock->pNext;

                VirtualFree(pBlock, 0, MEM_RELEASE);
            }

            break;
        }

        pPrev = pBlock;
        pBlock = pBlock->pNext;
    }
}

//-------------------------------------------------------------------------
BOOL IsExecutableAddress(LPVOID pAddress)
{
    MEMORY_BASIC_INFORMATION mi;
    VirtualQuery(pAddress, &mi, sizeof(mi));

    return (mi.State == MEM_COMMIT && (mi.Protect & PAGE_EXECUTE_FLAGS));
}
