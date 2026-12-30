// Copyright (c) 2011-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/blockstorage.h>
#include <ibd_timing.h>

#include <chain.h>
#include <clientversion.h>
#include <consensus/validation.h>
#include <flatfile.h>
#include <hash.h>
#include <logging.h>
#include <kernel/chainparams.h>
#include <pow.h>
#include <reverse_iterator.h>
#include <shutdown.h>
#include <signet.h>
#include <streams.h>
#include <undo.h>
#include <util/fs.h>
#include <util/syscall_sandbox.h>
#include <util/system.h>
#include <validation.h>

#include <cassert>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <unistd.h>
#include <unordered_map>
#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/mman.h>
#endif

#ifdef WIN32
#include <io.h>        // _get_osfhandle
#include <windows.h>   // ReadFile, OVERLAPPED
#include <winioctl.h>  // FSCTL_SET_SPARSE
#endif

namespace {
//! Positional read: read `count` bytes at absolute `offset` without disturbing the file's
//! shared seek position.
//!
//! The cached-fd path in ReadBlockFromDisk depends on exactly that property (see the
//! comment there): no stdio buffering and no shared seek position, so it stays correct
//! across threads and across a growing block file.
//!
//! POSIX gives us pread() directly. Windows has no pread(), so emulate it with ReadFile()
//! plus an OVERLAPPED carrying the offset, which on a synchronous handle reads from that
//! absolute position. The OVERLAPPED form does move the underlying file pointer as a side
//! effect, but that is unobservable here: each reader thread owns its own FILE*/descriptor
//! (the thread_local below), so no two threads ever share a handle.
ssize_t PositionalRead(int fd, void* buf, size_t count, int64_t offset)
{
#ifdef WIN32
    const HANDLE h = reinterpret_cast<HANDLE>(_get_osfhandle(fd));
    if (h == INVALID_HANDLE_VALUE) return -1;
    const uint64_t uoff = static_cast<uint64_t>(offset);
    OVERLAPPED ov{};
    ov.Offset     = static_cast<DWORD>(uoff & 0xFFFFFFFFu);
    ov.OffsetHigh = static_cast<DWORD>((uoff >> 32) & 0xFFFFFFFFu);
    DWORD got = 0;
    if (!::ReadFile(h, buf, static_cast<DWORD>(count), &got, &ov)) return -1;
    return static_cast<ssize_t>(got);
#else
    return ::pread(fd, buf, count, static_cast<off_t>(offset));
#endif
}
} // namespace

extern bool g_sync_active;
std::chrono::steady_clock::duration g_wbf_serialize{};
std::chrono::steady_clock::duration g_wbf_findpos{};
std::chrono::steady_clock::duration g_wbf_write{};
std::chrono::steady_clock::duration g_wtd_open{};
std::chrono::steady_clock::duration g_rd_open{};
std::chrono::steady_clock::duration g_wtd_header{};
std::chrono::steady_clock::duration g_wtd_block{};
std::chrono::steady_clock::duration g_wu_findpos{};
std::chrono::steady_clock::duration g_wu_write{};
std::chrono::steady_clock::duration g_wu_rest{};
std::chrono::steady_clock::duration g_uw_open{};
std::chrono::steady_clock::duration g_uw_header{};
std::chrono::steady_clock::duration g_uw_data{};
std::chrono::steady_clock::duration g_uw_checksum{};

namespace node {
std::atomic_bool fReindex(false);

bool CBlockIndexWorkComparator::operator()(const CBlockIndex* pa, const CBlockIndex* pb) const
{
    // First sort by most total work, ...
    if (pa->nChainWork > pb->nChainWork) return false;
    if (pa->nChainWork < pb->nChainWork) return true;

    // ... then by earliest time received, ...
    if (pa->nSequenceId < pb->nSequenceId) return false;
    if (pa->nSequenceId > pb->nSequenceId) return true;

    // Use pointer address as tie breaker (should only happen with blocks
    // loaded from disk, as those all have id 0).
    if (pa < pb) return false;
    if (pa > pb) return true;

    // Identical blocks.
    return false;
}

bool CBlockIndexHeightOnlyComparator::operator()(const CBlockIndex* pa, const CBlockIndex* pb) const
{
    return pa->nHeight < pb->nHeight;
}

std::vector<CBlockIndex*> BlockManager::GetAllBlockIndices()
{
    AssertLockHeld(cs_main);
    std::vector<CBlockIndex*> rv;
    rv.reserve(m_block_index.size());
    m_block_index.ForEach([&](CBlockIndex* block_index) { rv.push_back(block_index); });
    return rv;
}

CBlockIndex* BlockManager::LookupBlockIndex(const uint256& hash)
{
    AssertLockHeld(cs_main);
    return m_block_index.find(hash);
}

const CBlockIndex* BlockManager::LookupBlockIndex(const uint256& hash) const
{
    AssertLockHeld(cs_main);
    return m_block_index.find(hash);
}

namespace {
//! One process-wide file arena, plus an optional in-RAM staging region used only
//! during the load-time build (before records are copied into the file in height
//! order). All arena state is guarded by this mutex.
std::mutex g_arena_mtx;
const std::size_t ARENA_RESERVED = std::size_t{8} * 1024 * 1024 * 1024;

// Staging region: anonymous, in-RAM, released wholesale by ReleaseStaging so the
// RAM goes straight back to the OS (unlike per-record heap frees, which glibc
// tends to retain).
bool  g_stage_active = false;
char* g_stage_base = nullptr;
std::size_t g_stage_offset = 0;

// File-arena bump state (lifted to file scope, guarded by g_arena_mtx, so the
// records can be walked in arena order by ForEachRecord). g_file_use_heap latches
// on if the backing file can't be mapped.
char* g_file_base = nullptr;
std::size_t g_file_offset = 0;
bool g_file_use_heap = false;

inline void* ArenaHeapAlloc(std::size_t b, std::size_t a) { return ::operator new(b, std::align_val_t{a}); }
} // namespace

void* BlockIndexArena::Alloc(std::size_t bytes, std::size_t align)
{
    std::lock_guard<std::mutex> lock(g_arena_mtx);

    // While staging, allocate from the anonymous in-RAM region. Random writes
    // here are cheap (no file writeback); the records are copied into the file in
    // height order once the build is complete.
    if (g_stage_active && g_stage_base != nullptr) {
        const std::size_t aligned = (g_stage_offset + (align - 1)) & ~(align - 1);
        if (aligned + bytes <= ARENA_RESERVED) {
            void* p = g_stage_base + aligned;
            g_stage_offset = aligned + bytes;
            return p;
        }
        // Staging exhausted (should not happen at 8 GiB) — fall through to the file.
    }

    // File arena. It must NEVER be fatal: if the file can't be created or mapped
    // (e.g. the datadir volume is short on space), or the reserve is exhausted, we
    // fall back to the heap for this and all later file allocations — the index
    // then lives in RAM as before, with no paging. Failing instead would surface
    // as a failed block-index load, which makes the daemon force a full reindex.
    const std::size_t reserved = ARENA_RESERVED;
    if (g_file_use_heap) return ArenaHeapAlloc(bytes, align);
    char*& base = g_file_base;
    std::size_t& offset = g_file_offset;
    bool& use_heap = g_file_use_heap;
    auto heap_alloc = [](std::size_t b, std::size_t a) -> void* { return ArenaHeapAlloc(b, a); };
#if defined(_WIN32)
    // Windows equivalent of the POSIX arena below, using the Win32 file-mapping
    // API. A sparse backing file is mapped once as a single fixed view and
    // bump-allocated; the view keeps the file and mapping alive for the life of
    // the process, so the handles are closed once the view exists. The file MUST
    // be marked sparse (FSCTL_SET_SPARSE) before it is sized by CreateFileMapping,
    // otherwise NTFS materializes the full 8 GiB reserve on disk.
    if (base == nullptr) {
        const fs::path path = gArgs.GetDataDirNet() / "blockindex.arena";
        HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) {
            LogPrintf("blockindex arena: CreateFile failed; falling back to heap (no index paging on this run)\n");
            use_heap = true; return heap_alloc(bytes, align);
        }
        DWORD bytes_returned = 0;
        DeviceIoControl(hFile, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &bytes_returned, nullptr);
        HANDLE hMap = CreateFileMappingW(hFile, nullptr, PAGE_READWRITE,
                                         static_cast<DWORD>(reserved >> 32),
                                         static_cast<DWORD>(reserved & 0xFFFFFFFFu), nullptr);
        if (hMap == nullptr) {
            CloseHandle(hFile);
            LogPrintf("blockindex arena: CreateFileMapping failed; falling back to heap (no index paging on this run)\n");
            use_heap = true; return heap_alloc(bytes, align);
        }
        void* m = MapViewOfFile(hMap, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0);
        CloseHandle(hMap);
        CloseHandle(hFile);
        if (m == nullptr) {
            LogPrintf("blockindex arena: MapViewOfFile failed; falling back to heap (no index paging on this run)\n");
            use_heap = true; return heap_alloc(bytes, align);
        }
        base = static_cast<char*>(m);
    }
    const std::size_t aligned = (offset + (align - 1)) & ~(align - 1);
    if (aligned + bytes > reserved) {
        LogPrintf("blockindex arena: reserve exhausted; falling back to heap for further index nodes\n");
        use_heap = true; return heap_alloc(bytes, align);
    }
    void* p = base + aligned;
    offset = aligned + bytes;
    return p;
#else
    if (base == nullptr) {
        const fs::path path = gArgs.GetDataDirNet() / "blockindex.arena";
        const int fd = open(fs::PathToString(path).c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) {
            LogPrintf("blockindex arena: open failed; falling back to heap (no index paging on this run)\n");
            use_heap = true; return heap_alloc(bytes, align);
        }
        if (ftruncate(fd, static_cast<off_t>(reserved)) != 0) {
            close(fd);
            LogPrintf("blockindex arena: ftruncate failed (datadir volume out of space?); falling back to heap (no index paging on this run)\n");
            use_heap = true; return heap_alloc(bytes, align);
        }
        void* m = mmap(nullptr, reserved, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (m == MAP_FAILED) {
            LogPrintf("blockindex arena: mmap failed; falling back to heap (no index paging on this run)\n");
            use_heap = true; return heap_alloc(bytes, align);
        }
        base = static_cast<char*>(m);
    }
    const std::size_t aligned = (offset + (align - 1)) & ~(align - 1);
    if (aligned + bytes > reserved) {
        LogPrintf("blockindex arena: reserve exhausted; falling back to heap for further index nodes\n");
        use_heap = true; return heap_alloc(bytes, align);
    }
    void* p = base + aligned;
    offset = aligned + bytes;
    return p;
#endif
}

void BlockIndexArena::BeginStaging()
{
    std::lock_guard<std::mutex> lock(g_arena_mtx);
    if (g_stage_base == nullptr) {
#if defined(_WIN32)
        g_stage_base = static_cast<char*>(VirtualAlloc(nullptr, ARENA_RESERVED, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (g_stage_base == nullptr) {
            LogPrintf("blockindex arena: staging VirtualAlloc failed; building the index directly in the file (hash order)\n");
            return;
        }
#else
        void* m = mmap(nullptr, ARENA_RESERVED, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (m == MAP_FAILED) {
            LogPrintf("blockindex arena: staging mmap failed; building the index directly in the file (hash order)\n");
            return;
        }
        g_stage_base = static_cast<char*>(m);
#endif
        g_stage_offset = 0;
    }
    g_stage_active = true;
}

bool BlockIndexArena::StagingActive()
{
    std::lock_guard<std::mutex> lock(g_arena_mtx);
    return g_stage_active;
}

void BlockIndexArena::EndStaging()
{
    std::lock_guard<std::mutex> lock(g_arena_mtx);
    g_stage_active = false;
}

void BlockIndexArena::ReleaseStaging()
{
    std::lock_guard<std::mutex> lock(g_arena_mtx);
    g_stage_active = false;
    if (g_stage_base != nullptr) {
#if defined(_WIN32)
        VirtualFree(g_stage_base, 0, MEM_RELEASE);
#else
        munmap(g_stage_base, ARENA_RESERVED);
#endif
        g_stage_base = nullptr;
        g_stage_offset = 0;
    }
}

bool BlockIndexArena::FileGeometry(char*& base, std::size_t& used_bytes)
{
    std::lock_guard<std::mutex> lock(g_arena_mtx);
    if (g_file_use_heap || g_file_base == nullptr) return false;
    base = g_file_base;
    used_bytes = g_file_offset;
    return true;
}

// Allocate a CBlockIndex in the arena (staging region while staging is active,
// else the file) and construct it from a header, or default-construct it.
CBlockIndex* NewBlockIndex(const CBlockHeader* header)
{
    void* mem = BlockIndexArena::Alloc(sizeof(CBlockIndex), alignof(CBlockIndex));
    return header ? new (mem) CBlockIndex(*header) : new (mem) CBlockIndex();
}

CBlockIndex* BlockManager::AddToBlockIndex(const CBlockHeader& block, CBlockIndex*& best_header)
{
    AssertLockHeld(cs_main);

    const uint256 hash = block.GetHash();
    if (CBlockIndex* existing = m_block_index.find(hash)) {
        return existing;
    }
    // Build the record first (with its hash set, so the table can place it by
    // that hash), then insert the pointer.
    CBlockIndex* pindexNew = NewBlockIndex(&block);
    pindexNew->m_block_hash = hash;
    pindexNew->phashBlock = &pindexNew->m_block_hash;
    m_block_index.insert(pindexNew);

    // We assign the sequence id to blocks only when the full data is available,
    // to avoid miners withholding blocks but broadcasting headers, to get a
    // competitive advantage.
    pindexNew->nSequenceId = 0;

    if (CBlockIndex* pprev = m_block_index.find(block.hashPrevBlock)) {
        pindexNew->pprev = pprev;
        pindexNew->nHeight = pindexNew->pprev->nHeight + 1;
        pindexNew->BuildSkip();
    }
    pindexNew->nTimeMax = (pindexNew->pprev ? std::max(pindexNew->pprev->nTimeMax, pindexNew->nTime) : pindexNew->nTime);
    pindexNew->nChainWork = (pindexNew->pprev ? pindexNew->pprev->nChainWork : 0) + GetBlockProof(*pindexNew);
    pindexNew->RaiseValidity(BLOCK_VALID_TREE);
    if (best_header == nullptr || best_header->nChainWork < pindexNew->nChainWork) {
        best_header = pindexNew;
    }

    m_dirty_blockindex.insert(pindexNew);

    return pindexNew;
}

void BlockManager::PruneOneBlockFile(const int fileNumber)
{
    AssertLockHeld(cs_main);
    LOCK(cs_LastBlockFile);

    ForEachBlockIndex([&](CBlockIndex* pindex) {
        if (pindex->nFile == fileNumber) {
            pindex->nStatus &= ~BLOCK_HAVE_DATA;
            pindex->nStatus &= ~BLOCK_HAVE_UNDO;
            pindex->nFile = 0;
            pindex->nDataPos = 0;
            pindex->nUndoPos = 0;
            m_dirty_blockindex.insert(pindex);

            // Prune from m_blocks_unlinked -- any block we prune would have
            // to be downloaded again in order to consider its chain, at which
            // point it would be considered as a candidate for
            // m_blocks_unlinked or setBlockIndexCandidates.
            auto range = m_blocks_unlinked.equal_range(pindex->pprev);
            while (range.first != range.second) {
                std::multimap<CBlockIndex*, CBlockIndex*>::iterator _it = range.first;
                range.first++;
                if (_it->second == pindex) {
                    m_blocks_unlinked.erase(_it);
                }
            }
        }
    });

    m_blockfile_info[fileNumber].SetNull();
    m_dirty_fileinfo.insert(fileNumber);
}

void BlockManager::FindFilesToPruneManual(std::set<int>& setFilesToPrune, int nManualPruneHeight, int chain_tip_height)
{
    assert(IsPruneMode() && nManualPruneHeight > 0);

    LOCK2(cs_main, cs_LastBlockFile);
    if (chain_tip_height < 0) {
        return;
    }

    // last block to prune is the lesser of (user-specified height, MIN_BLOCKS_TO_KEEP from the tip)
    unsigned int nLastBlockWeCanPrune = std::min((unsigned)nManualPruneHeight, chain_tip_height - MIN_BLOCKS_TO_KEEP);
    int count = 0;
    for (int fileNumber = 0; fileNumber < m_last_blockfile; fileNumber++) {
        if (m_blockfile_info[fileNumber].nSize == 0 || m_blockfile_info[fileNumber].nHeightLast > nLastBlockWeCanPrune) {
            continue;
        }
        PruneOneBlockFile(fileNumber);
        setFilesToPrune.insert(fileNumber);
        count++;
    }
    LogPrintf("Prune (Manual): prune_height=%d removed %d blk/rev pairs\n", nLastBlockWeCanPrune, count);
}

void BlockManager::FindFilesToPrune(std::set<int>& setFilesToPrune, uint64_t nPruneAfterHeight, int chain_tip_height, int prune_height, bool is_ibd)
{
    LOCK2(cs_main, cs_LastBlockFile);
    if (chain_tip_height < 0 || GetPruneTarget() == 0) {
        return;
    }
    if ((uint64_t)chain_tip_height <= nPruneAfterHeight) {
        return;
    }

    unsigned int nLastBlockWeCanPrune{(unsigned)std::min(prune_height, chain_tip_height - static_cast<int>(MIN_BLOCKS_TO_KEEP))};
    uint64_t nCurrentUsage = CalculateCurrentUsage();
    // We don't check to prune until after we've allocated new space for files
    // So we should leave a buffer under our target to account for another allocation
    // before the next pruning.
    uint64_t nBuffer = BLOCKFILE_CHUNK_SIZE + UNDOFILE_CHUNK_SIZE;
    uint64_t nBytesToPrune;
    int count = 0;

    if (nCurrentUsage + nBuffer >= GetPruneTarget()) {
        // On a prune event, the chainstate DB is flushed.
        // To avoid excessive prune events negating the benefit of high dbcache
        // values, we should not prune too rapidly.
        // So when pruning in IBD, increase the buffer a bit to avoid a re-prune too soon.
        if (is_ibd) {
            // Since this is only relevant during IBD, we use a fixed 10%
            nBuffer += GetPruneTarget() / 10;
        }

        for (int fileNumber = 0; fileNumber < m_last_blockfile; fileNumber++) {
            nBytesToPrune = m_blockfile_info[fileNumber].nSize + m_blockfile_info[fileNumber].nUndoSize;

            if (m_blockfile_info[fileNumber].nSize == 0) {
                continue;
            }

            if (nCurrentUsage + nBuffer < GetPruneTarget()) { // are we below our target?
                break;
            }

            // don't prune files that could have a block within MIN_BLOCKS_TO_KEEP of the main chain's tip but keep scanning
            if (m_blockfile_info[fileNumber].nHeightLast > nLastBlockWeCanPrune) {
                continue;
            }

            PruneOneBlockFile(fileNumber);
            // Queue up the files for removal
            setFilesToPrune.insert(fileNumber);
            nCurrentUsage -= nBytesToPrune;
            count++;
        }
    }

    LogPrint(BCLog::PRUNE, "target=%dMiB actual=%dMiB diff=%dMiB max_prune_height=%d removed %d blk/rev pairs\n",
             GetPruneTarget() / 1024 / 1024, nCurrentUsage / 1024 / 1024,
             (int64_t(GetPruneTarget()) - int64_t(nCurrentUsage)) / 1024 / 1024,
             nLastBlockWeCanPrune, count);
}

void BlockManager::UpdatePruneLock(const std::string& name, const PruneLockInfo& lock_info) {
    AssertLockHeld(::cs_main);
    m_prune_locks[name] = lock_info;
}

CBlockIndex* BlockManager::InsertBlockIndex(const uint256& hash)
{
    AssertLockHeld(cs_main);

    if (hash.IsNull()) {
        return nullptr;
    }

    if (CBlockIndex* existing = m_block_index.find(hash)) {
        return existing;
    }
    CBlockIndex* pindex = NewBlockIndex(nullptr);
    pindex->m_block_hash = hash;
    pindex->phashBlock = &pindex->m_block_hash;
    m_block_index.insert(pindex);
    return pindex;
}

bool BlockManager::LoadBlockIndex()
{
    // Pre-size the RAM lookup map's bucket array once, so the genesis->tip inserts
    // don't rehash repeatedly (each rehash re-buckets every entry, and that cost
    // lands in header processing). This is 80 MB on the RAM map and is independent
    // of the arena holding the records.
    m_block_index.reserve(10000000);

    // Build the index into an in-RAM staging region first (random writes there
    // are cheap, no file writeback), then copy every record into the file arena
    // in height order so the file is written start-to-finish exactly once and
    // the cold old-history pages evict cleanly. If staging can't be created the
    // records build directly in the file (hash order), as before.
    BlockIndexArena::BeginStaging();
    const bool staged = BlockIndexArena::StagingActive();

    if (!m_block_tree_db->LoadBlockIndexGuts(GetConsensus(), [this](const uint256& hash) EXCLUSIVE_LOCKS_REQUIRED(cs_main) { return this->InsertBlockIndex(hash); })) {
        if (staged) BlockIndexArena::ReleaseStaging();
        return false;
    }

    if (staged) {
        // Copy staging -> file arena in height order. pskip is still null for
        // every record (BuildSkip runs in the chain-work loop below), so it
        // doubles as a temporary forwarding pointer old->new. Parents have a
        // lower height, so they are copied before their children and the pprev
        // fixup finds the parent's forwarding pointer already set. phashBlock
        // points into the (stable) map key, so it stays valid across the copy.
        // We relocate each record with memcpy. CBlockIndex has deleted copy/move
        // assignment (so it is not "trivially copyable" by the trait), but it has
        // no virtual functions and only trivial, self-contained members (integers,
        // uint256, arith_uint256, COutPoint, raw pointers) — no std::string/vector
        // or other types with internal pointers — so a byte copy reproduces it
        // faithfully. The one thing a raw relocation cannot tolerate is a vtable,
        // which this asserts against.
        static_assert(!std::is_polymorphic_v<CBlockIndex>,
                      "height-order arena copy memcpy's CBlockIndex: no vtable allowed");
        assert(m_blocks_unlinked.empty());
        assert(m_dirty_blockindex.empty());

        std::vector<std::pair<int, CBlockIndex*>> keyed;
        keyed.reserve(m_block_index.size());
        m_block_index.ForEach([&](CBlockIndex* ptr) { keyed.emplace_back(ptr->nHeight, ptr); });
        std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

        BlockIndexArena::EndStaging(); // copy allocations now land in the file arena
        for (const auto& [height, old_ptr] : keyed) {
            void* mem = BlockIndexArena::Alloc(sizeof(CBlockIndex), alignof(CBlockIndex));
            std::memcpy(mem, static_cast<const void*>(old_ptr), sizeof(CBlockIndex));
            CBlockIndex* moved = static_cast<CBlockIndex*>(mem);
            moved->phashBlock = &moved->m_block_hash;             // point at the moved record's own hash
            if (moved->pprev) moved->pprev = moved->pprev->pskip; // parent already moved (lower height)
            old_ptr->pskip = moved;                               // forwarding pointer old->new
        }
        // Repoint the table at the moved records (hashes unchanged, so slot
        // positions and fragments are unchanged — only the pointers move).
        m_block_index.RemapPointers([](CBlockIndex* old) { return old->pskip; });
        // every moved record still has pskip == nullptr; BuildSkip sets it below.
        BlockIndexArena::ReleaseStaging();
    }

    // Calculate nChainWork
    std::vector<CBlockIndex*> vSortedByHeight{GetAllBlockIndices()};
    std::sort(vSortedByHeight.begin(), vSortedByHeight.end(),
              CBlockIndexHeightOnlyComparator());

    for (CBlockIndex* pindex : vSortedByHeight) {
        if (ShutdownRequested()) return false;
        pindex->nChainWork = (pindex->pprev ? pindex->pprev->nChainWork : 0) + GetBlockProof(*pindex);
        pindex->nTimeMax = (pindex->pprev ? std::max(pindex->pprev->nTimeMax, pindex->nTime) : pindex->nTime);

        // We can link the chain of blocks for which we've received transactions at some point, or
        // blocks that are assumed-valid on the basis of snapshot load (see
        // PopulateAndValidateSnapshot()).
        // Pruned nodes may have deleted the block.
        if (pindex->nTx > 0) {
            if (pindex->pprev) {
                if (pindex->pprev->nChainTx > 0) {
                    pindex->nChainTx = pindex->pprev->nChainTx + pindex->nTx;
                } else {
                    pindex->nChainTx = 0;
                    m_blocks_unlinked.insert(std::make_pair(pindex->pprev, pindex));
                }
            } else {
                pindex->nChainTx = pindex->nTx;
            }
        }
        if (!(pindex->nStatus & BLOCK_FAILED_MASK) && pindex->pprev && (pindex->pprev->nStatus & BLOCK_FAILED_MASK)) {
            pindex->nStatus |= BLOCK_FAILED_CHILD;
            m_dirty_blockindex.insert(pindex);
        }
        if (pindex->pprev) {
            pindex->BuildSkip();
        }
    }

    return true;
}

bool BlockManager::WriteBlockIndexDB()
{
    AssertLockHeld(::cs_main);
    std::vector<std::pair<int, const CBlockFileInfo*>> vFiles;
    vFiles.reserve(m_dirty_fileinfo.size());
    for (std::set<int>::iterator it = m_dirty_fileinfo.begin(); it != m_dirty_fileinfo.end();) {
        vFiles.push_back(std::make_pair(*it, &m_blockfile_info[*it]));
        m_dirty_fileinfo.erase(it++);
    }
    std::vector<const CBlockIndex*> vBlocks;
    vBlocks.reserve(m_dirty_blockindex.size());
    for (std::set<CBlockIndex*>::iterator it = m_dirty_blockindex.begin(); it != m_dirty_blockindex.end();) {
        vBlocks.push_back(*it);
        m_dirty_blockindex.erase(it++);
    }
    if (!m_block_tree_db->WriteBatchSync(vFiles, m_last_blockfile, vBlocks)) {
        return false;
    }
    return true;
}

bool BlockManager::LoadBlockIndexDB()
{
    if (!LoadBlockIndex()) {
        return false;
    }

    // Load block file info
    m_block_tree_db->ReadLastBlockFile(m_last_blockfile);
    m_blockfile_info.resize(m_last_blockfile + 1);
    LogPrint(BCLog::STARTUP, "%s: last block file = %i\n", __func__, m_last_blockfile);
    for (int nFile = 0; nFile <= m_last_blockfile; nFile++) {
        m_block_tree_db->ReadBlockFileInfo(nFile, m_blockfile_info[nFile]);
    }
    LogPrint(BCLog::STARTUP, "%s: last block file info: %s\n", __func__, m_blockfile_info[m_last_blockfile].ToString());
    for (int nFile = m_last_blockfile + 1; true; nFile++) {
        CBlockFileInfo info;
        if (m_block_tree_db->ReadBlockFileInfo(nFile, info)) {
            m_blockfile_info.push_back(info);
        } else {
            break;
        }
    }

    // Check presence of blk files
    LogPrint(BCLog::STARTUP, "Checking all blk files are present...\n");
    std::set<int> setBlkDataFiles;
    ForEachBlockIndex([&](const CBlockIndex* block_index) {
        if (block_index->nStatus & BLOCK_HAVE_DATA) {
            setBlkDataFiles.insert(block_index->nFile);
        }
    });
    for (std::set<int>::iterator it = setBlkDataFiles.begin(); it != setBlkDataFiles.end(); it++) {
        FlatFilePos pos(*it, 0);
        if (AutoFile{OpenBlockFile(pos, true)}.IsNull()) {
            return false;
        }
    }

    // Check whether we have ever pruned block & undo files
    m_block_tree_db->ReadFlag("prunedblockfiles", m_have_pruned);
    if (m_have_pruned) {
        LogPrintf("LoadBlockIndexDB(): Block files have previously been pruned\n");
    }

    // Check whether we need to continue reindexing
    bool fReindexing = false;
    m_block_tree_db->ReadReindexing(fReindexing);
    if (fReindexing) fReindex = true;

    return true;
}

void BlockManager::ScanAndUnlinkAlreadyPrunedFiles()
{
    AssertLockHeld(::cs_main);
    if (!m_have_pruned) {
        return;
    }

    std::set<int> block_files_to_prune;
    for (int file_number = 0; file_number < m_last_blockfile; file_number++) {
        if (m_blockfile_info[file_number].nSize == 0) {
            block_files_to_prune.insert(file_number);
        }
    }

    UnlinkPrunedFiles(block_files_to_prune);
}

const CBlockIndex* BlockManager::GetLastCheckpoint(const CCheckpointData& data)
{
    const MapCheckpoints& checkpoints = data.mapCheckpoints;

    for (const MapCheckpoints::value_type& i : reverse_iterate(checkpoints)) {
        const uint256& hash = i.second;
        const CBlockIndex* pindex = LookupBlockIndex(hash);
        if (pindex) {
            return pindex;
        }
    }
    return nullptr;
}

bool BlockManager::IsBlockPruned(const CBlockIndex* pblockindex)
{
    AssertLockHeld(::cs_main);
    return (m_have_pruned && !(pblockindex->nStatus & BLOCK_HAVE_DATA) && pblockindex->nTx > 0);
}

const CBlockIndex* BlockManager::GetFirstStoredBlock(const CBlockIndex& start_block)
{
    AssertLockHeld(::cs_main);
    const CBlockIndex* last_block = &start_block;
    while (last_block->pprev && (last_block->pprev->nStatus & BLOCK_HAVE_DATA)) {
        last_block = last_block->pprev;
    }
    return last_block;
}

// If we're using -prune with -reindex, then delete block files that will be ignored by the
// reindex.  Since reindexing works by starting at block file 0 and looping until a blockfile
// is missing, do the same here to delete any later block files after a gap.  Also delete all
// rev files since they'll be rewritten by the reindex anyway.  This ensures that m_blockfile_info
// is in sync with what's actually on disk by the time we start downloading, so that pruning
// works correctly.
void BlockManager::CleanupBlockRevFiles() const
{
    std::map<std::string, fs::path> mapBlockFiles;

    // Glob all blk?????.dat and rev?????.dat files from the blocks directory.
    // Remove the rev files immediately and insert the blk file paths into an
    // ordered map keyed by block file index.
    LogPrintf("Removing unusable blk?????.dat and rev?????.dat files for -reindex with -prune\n");
    for (fs::directory_iterator it(m_opts.blocks_dir); it != fs::directory_iterator(); it++) {
        const std::string path = fs::PathToString(it->path().filename());
        if (fs::is_regular_file(*it) &&
            path.length() == 12 &&
            path.substr(8,4) == ".dat")
        {
            if (path.substr(0, 3) == "blk") {
                mapBlockFiles[path.substr(3, 5)] = it->path();
            } else if (path.substr(0, 3) == "rev") {
                remove(it->path());
            }
        }
    }

    // Remove all block files that aren't part of a contiguous set starting at
    // zero by walking the ordered map (keys are block file indices) by
    // keeping a separate counter.  Once we hit a gap (or if 0 doesn't exist)
    // start removing block files.
    int nContigCounter = 0;
    for (const std::pair<const std::string, fs::path>& item : mapBlockFiles) {
        if (LocaleIndependentAtoi<int>(item.first) == nContigCounter) {
            nContigCounter++;
            continue;
        }
        remove(item.second);
    }
}

CBlockFileInfo* BlockManager::GetBlockFileInfo(size_t n)
{
    LOCK(cs_LastBlockFile);

    return &m_blockfile_info.at(n);
}

bool BlockManager::UndoWriteToDisk(const CBlockUndo& blockundo, FlatFilePos& pos, const uint256& hashBlock, const CMessageHeader::MessageStartChars& messageStart) const
{
    auto uw_prev = ibd_now();
    LOCK(cs_LastBlockFile);
    // Reuse the cached append handle across blocks; reopen only when the undo file
    // rolls over to a new number. Mirrors WriteBlockToDisk, avoiding an open/close per block.
    if (m_undo_write_file_num != pos.nFile) {
        if (m_undo_write_file) { fclose(m_undo_write_file); m_undo_write_file = nullptr; }
        m_undo_write_file = OpenUndoFile(pos);
        m_undo_write_file_num = (m_undo_write_file != nullptr) ? pos.nFile : -1;
    }
    if (m_undo_write_file == nullptr) {
        return error("%s: OpenUndoFile failed", __func__);
    }
    // On a reused handle the position is wherever the last write left it, so seek explicitly.
    if (fseek(m_undo_write_file, pos.nPos, SEEK_SET) != 0) {
        fclose(m_undo_write_file); m_undo_write_file = nullptr; m_undo_write_file_num = -1;
        return error("%s: fseek failed", __func__);
    }
    AutoFile fileout{m_undo_write_file};
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_uw_open += n - uw_prev; uw_prev = n; }

    // Write index header
    unsigned int nSize = GetSerializeSize(blockundo, CLIENT_VERSION);
    fileout << messageStart << nSize;
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_uw_header += n - uw_prev; uw_prev = n; }

    // Write undo data
    long fileOutPos = ftell(fileout.Get());
    if (fileOutPos < 0) {
        fileout.fclose(); m_undo_write_file = nullptr; m_undo_write_file_num = -1;
        return error("%s: ftell failed", __func__);
    }
    pos.nPos = (unsigned int)fileOutPos;
    fileout << blockundo;
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_uw_data += n - uw_prev; uw_prev = n; }

    // calculate & write checksum
    HashWriter hasher{};
    hasher << hashBlock;
    hasher << blockundo;
    fileout << hasher.GetHash();
    fflush(fileout.Get());  // push to the OS buffer (matches the durability of the prior per-block fclose)
    fileout.release();      // keep the handle open in the cache; do not close it here
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_uw_checksum += n - uw_prev; }

    return true;
}

bool BlockManager::UndoReadFromDisk(CBlockUndo& blockundo, const CBlockIndex& index) const
{
    const FlatFilePos pos{WITH_LOCK(::cs_main, return index.GetUndoPos())};

    if (pos.IsNull()) {
        return error("%s: no undo data available", __func__);
    }

    // Open history file to read
    AutoFile filein{OpenUndoFile(pos, true)};
    if (filein.IsNull()) {
        return error("%s: OpenUndoFile failed", __func__);
    }

    // Read block
    uint256 hashChecksum;
    HashVerifier verifier{filein}; // Use HashVerifier as reserializing may lose data, c.f. commit d342424301013ec47dc146a4beb49d5c9319d80a
    try {
        verifier << index.pprev->GetBlockHash();
        verifier >> blockundo;
        filein >> hashChecksum;
    } catch (const std::exception& e) {
        return error("%s: Deserialize or I/O error - %s", __func__, e.what());
    }

    // Verify checksum
    if (hashChecksum != verifier.GetHash()) {
        return error("%s: Checksum mismatch", __func__);
    }

    return true;
}

void BlockManager::FlushUndoFile(int block_file, bool finalize)
{
    LOCK(cs_LastBlockFile);
    // Close the cached undo write handle so its buffered data reaches the OS before we fsync.
    if (m_undo_write_file) { fclose(m_undo_write_file); m_undo_write_file = nullptr; m_undo_write_file_num = -1; }
    FlatFilePos undo_pos_old(block_file, m_blockfile_info[block_file].nUndoSize);
    if (!UndoFileSeq().Flush(undo_pos_old, finalize)) {
        AbortNode("Flushing undo file to disk failed. This is likely the result of an I/O error.");
    }
}

void BlockManager::FlushBlockFile(bool fFinalize, bool finalize_undo)
{
    LOCK(cs_LastBlockFile);

    // Close the cached write handle so its buffered data reaches the OS before we
    // fsync below, and so a finalized/rolled block file is not left held open.
    if (m_block_write_file) { fclose(m_block_write_file); m_block_write_file = nullptr; m_block_write_file_num = -1; }
    if (m_block_read_file) { fclose(m_block_read_file); m_block_read_file = nullptr; m_block_read_file_num = -1; }

    if (m_blockfile_info.size() < 1) {
        // Return if we haven't loaded any blockfiles yet. This happens during
        // chainstate init, when we call ChainstateManager::MaybeRebalanceCaches() (which
        // then calls FlushStateToDisk()), resulting in a call to this function before we
        // have populated `m_blockfile_info` via LoadBlockIndexDB().
        return;
    }
    assert(static_cast<int>(m_blockfile_info.size()) > m_last_blockfile);

    FlatFilePos block_pos_old(m_last_blockfile, m_blockfile_info[m_last_blockfile].nSize);
    if (!BlockFileSeq().Flush(block_pos_old, fFinalize)) {
        AbortNode("Flushing block file to disk failed. This is likely the result of an I/O error.");
    }
    // we do not always flush the undo file, as the chain tip may be lagging behind the incoming blocks,
    // e.g. during IBD or a sync after a node going offline
    if (!fFinalize || finalize_undo) FlushUndoFile(m_last_blockfile, finalize_undo);
}

uint64_t BlockManager::CalculateCurrentUsage()
{
    LOCK(cs_LastBlockFile);

    uint64_t retval = 0;
    for (const CBlockFileInfo& file : m_blockfile_info) {
        retval += file.nSize + file.nUndoSize;
    }
    return retval;
}

void BlockManager::UnlinkPrunedFiles(const std::set<int>& setFilesToPrune) const
{
    std::error_code ec;
    for (std::set<int>::iterator it = setFilesToPrune.begin(); it != setFilesToPrune.end(); ++it) {
        FlatFilePos pos(*it, 0);
        const bool removed_blockfile{fs::remove(BlockFileSeq().FileName(pos), ec)};
        const bool removed_undofile{fs::remove(UndoFileSeq().FileName(pos), ec)};
        if (removed_blockfile || removed_undofile) {
            LogPrint(BCLog::BLOCKSTORE, "Prune: %s deleted blk/rev (%05u)\n", __func__, *it);
        }
    }
}

FlatFileSeq BlockManager::BlockFileSeq() const
{
    return FlatFileSeq(m_opts.blocks_dir, "blk", m_opts.fast_prune ? 0x4000 /* 16kb */ : BLOCKFILE_CHUNK_SIZE);
}

FlatFileSeq BlockManager::UndoFileSeq() const
{
    return FlatFileSeq(m_opts.blocks_dir, "rev", UNDOFILE_CHUNK_SIZE);
}

FILE* BlockManager::OpenBlockFile(const FlatFilePos& pos, bool fReadOnly) const
{
    return BlockFileSeq().Open(pos, fReadOnly);
}

/** Open an undo file (rev?????.dat) */
FILE* BlockManager::OpenUndoFile(const FlatFilePos& pos, bool fReadOnly) const
{
    return UndoFileSeq().Open(pos, fReadOnly);
}

fs::path BlockManager::GetBlockPosFilename(const FlatFilePos& pos) const
{
    return BlockFileSeq().FileName(pos);
}

bool BlockManager::FindBlockPos(FlatFilePos& pos, unsigned int nAddSize, unsigned int nHeight, CChain& active_chain, uint64_t nTime, bool fKnown)
{
    LOCK(cs_LastBlockFile);

    unsigned int nFile = fKnown ? pos.nFile : m_last_blockfile;
    if (m_blockfile_info.size() <= nFile) {
        m_blockfile_info.resize(nFile + 1);
    }

    bool finalize_undo = false;
    if (!fKnown) {
        unsigned int max_blockfile_size{MAX_BLOCKFILE_SIZE};
        // Use smaller blockfiles in test-only -fastprune mode - but avoid
        // the possibility of having a block not fit into the block file.
        if (m_opts.fast_prune) {
            max_blockfile_size = 0x10000; // 64kiB
            if (nAddSize >= max_blockfile_size) {
                // dynamically adjust the blockfile size to be larger than the added size
                max_blockfile_size = nAddSize + 1;
            }
        }
        assert(nAddSize < max_blockfile_size);
        while (m_blockfile_info[nFile].nSize + nAddSize >= max_blockfile_size) {
            // when the undo file is keeping up with the block file, we want to flush it explicitly
            // when it is lagging behind (more blocks arrive than are being connected), we let the
            // undo block write case handle it
            finalize_undo = (m_blockfile_info[nFile].nHeightLast == (unsigned int)active_chain.Tip()->nHeight);
            nFile++;
            if (m_blockfile_info.size() <= nFile) {
                m_blockfile_info.resize(nFile + 1);
            }
        }
        pos.nFile = nFile;
        pos.nPos = m_blockfile_info[nFile].nSize;
    }

    if ((int)nFile != m_last_blockfile) {
        if (!fKnown) {
            LogPrint(BCLog::BLOCKSTORE, "Leaving block file %i: %s\n", m_last_blockfile, m_blockfile_info[m_last_blockfile].ToString());
        }
        FlushBlockFile(!fKnown, finalize_undo);
        m_last_blockfile = nFile;
    }

    m_blockfile_info[nFile].AddBlock(nHeight, nTime);
    if (fKnown) {
        m_blockfile_info[nFile].nSize = std::max(pos.nPos + nAddSize, m_blockfile_info[nFile].nSize);
    } else {
        m_blockfile_info[nFile].nSize += nAddSize;
    }

    if (!fKnown) {
        bool out_of_space;
        size_t bytes_allocated = BlockFileSeq().Allocate(pos, nAddSize, out_of_space);
        if (out_of_space) {
            return AbortNode("Disk space is too low!", _("Disk space is too low!"));
        }
        if (bytes_allocated != 0 && IsPruneMode()) {
            m_check_for_pruning = true;
        }
    }

    m_dirty_fileinfo.insert(nFile);
    return true;
}

bool BlockManager::FindUndoPos(BlockValidationState& state, int nFile, FlatFilePos& pos, unsigned int nAddSize)
{
    pos.nFile = nFile;

    LOCK(cs_LastBlockFile);

    pos.nPos = m_blockfile_info[nFile].nUndoSize;
    m_blockfile_info[nFile].nUndoSize += nAddSize;
    m_dirty_fileinfo.insert(nFile);

    bool out_of_space;
    size_t bytes_allocated = UndoFileSeq().Allocate(pos, nAddSize, out_of_space);
    if (out_of_space) {
        return AbortNode(state, "Disk space is too low!", _("Disk space is too low!"));
    }
    if (bytes_allocated != 0 && IsPruneMode()) {
        m_check_for_pruning = true;
    }

    return true;
}

bool BlockManager::WriteBlockToDisk(const CBlock& block, FlatFilePos& pos, const CMessageHeader::MessageStartChars& messageStart) const
{
    auto wtd_prev = ibd_now();
    LOCK(cs_LastBlockFile);
    // Reuse the cached append handle across blocks; reopen only when the block file
    // rolls over to a new number. This avoids an open/close syscall pair per block.
    if (m_block_write_file_num != pos.nFile) {
        if (m_block_write_file) { fclose(m_block_write_file); m_block_write_file = nullptr; }
        m_block_write_file = OpenBlockFile(pos, false);
        m_block_write_file_num = (m_block_write_file != nullptr) ? pos.nFile : -1;
    }
    if (m_block_write_file == nullptr) {
        return error("WriteBlockToDisk: OpenBlockFile failed");
    }
    // On a reused handle the position is wherever the last write left it, so seek explicitly.
    if (fseek(m_block_write_file, pos.nPos, SEEK_SET) != 0) {
        fclose(m_block_write_file); m_block_write_file = nullptr; m_block_write_file_num = -1;
        return error("WriteBlockToDisk: fseek failed");
    }
    CAutoFile fileout(m_block_write_file, SER_DISK, CLIENT_VERSION);
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_wtd_open += n - wtd_prev; wtd_prev = n; }

    // Write index header
    unsigned int nSize = GetSerializeSize(block, fileout.GetVersion());
    fileout << messageStart << nSize;

    // Write block
    long fileOutPos = ftell(fileout.Get());
    if (fileOutPos < 0) {
        fileout.fclose(); m_block_write_file = nullptr; m_block_write_file_num = -1;
        return error("WriteBlockToDisk: ftell failed");
    }
    pos.nPos = (unsigned int)fileOutPos;
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_wtd_header += n - wtd_prev; wtd_prev = n; }
    fileout << block;
    fflush(fileout.Get());  // push to the OS buffer (matches the durability of the prior per-block fclose)
    fileout.release();      // keep the handle open in the cache; do not close it here
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_wtd_block += n - wtd_prev; }

    return true;
}

bool BlockManager::WriteUndoDataForBlock(const CBlockUndo& blockundo, BlockValidationState& state, CBlockIndex& block)
{
    AssertLockHeld(::cs_main);
    // Write undo information to disk
    if (block.GetUndoPos().IsNull()) {
        auto wu_prev = ibd_now();
        FlatFilePos _pos;
        if (!FindUndoPos(state, block.nFile, _pos, ::GetSerializeSize(blockundo, CLIENT_VERSION) + 40)) {
            return error("ConnectBlock(): FindUndoPos failed");
        }
        { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_wu_findpos += n - wu_prev; wu_prev = n; }
        if (!UndoWriteToDisk(blockundo, _pos, block.pprev->GetBlockHash(), GetParams().MessageStart())) {
            return AbortNode(state, "Failed to write undo data");
        }
        { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_wu_write += n - wu_prev; wu_prev = n; }
        // rev files are written in block height order, whereas blk files are written as blocks come in (often out of order)
        // we want to flush the rev (undo) file once we've written the last block, which is indicated by the last height
        // in the block file info as below; note that this does not catch the case where the undo writes are keeping up
        // with the block writes (usually when a synced up node is getting newly mined blocks) -- this case is caught in
        // the FindBlockPos function
        if (_pos.nFile < m_last_blockfile && static_cast<uint32_t>(block.nHeight) == m_blockfile_info[_pos.nFile].nHeightLast) {
            FlushUndoFile(_pos.nFile, true);
        }

        // update nUndoPos in block index
        block.nUndoPos = _pos.nPos;
        block.nStatus |= BLOCK_HAVE_UNDO;
        m_dirty_blockindex.insert(&block);
        { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_wu_rest += n - wu_prev; }
    }

    return true;
}

bool BlockManager::ReadBlockFromDisk(CBlock& block, const FlatFilePos& pos, bool cached) const
{
    block.SetNull();

    if (cached) {
        // Persistent per-thread fd, read via pread. pread reads straight from the OS at the given
        // offset: no stdio read buffer (so it can never serve stale bytes the way a reused FILE*
        // did) and no shared seek position (so it is safe across threads and across the growing
        // file). We keep a FILE* only to own the fd's lifetime; we never fread/fseek it. Reopen
        // only on a block-file-number change.
        thread_local FILE* t_read_file = nullptr;
        thread_local int   t_read_file_num = -1;
        auto ro_prev = ibd_now();
        if (t_read_file_num != pos.nFile) {
            if (t_read_file) fclose(t_read_file);
            t_read_file = OpenBlockFile(pos, true);
            t_read_file_num = (t_read_file != nullptr) ? pos.nFile : -1;
        }
        { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_rd_open += n - ro_prev; }
        if (t_read_file == nullptr) {
            return error("ReadBlockFromDisk: OpenBlockFile failed for %s", pos.ToString());
        }
        const int fd = fileno(t_read_file);
        // The 8-byte meta header ([4]magic [4]size) precedes the block data at pos.nPos, so the
        // serialized block length is the little-endian uint32 at pos.nPos - 4 (cf. ReadRawBlockFromDisk).
        unsigned char szbuf[4];
        if (PositionalRead(fd, szbuf, sizeof(szbuf), (int64_t)pos.nPos - 4) != (ssize_t)sizeof(szbuf)) {
            fclose(t_read_file); t_read_file = nullptr; t_read_file_num = -1;
            return error("ReadBlockFromDisk: pread size failed for %s", pos.ToString());
        }
        const uint32_t blk_size = (uint32_t)szbuf[0] | ((uint32_t)szbuf[1] << 8) |
                                  ((uint32_t)szbuf[2] << 16) | ((uint32_t)szbuf[3] << 24);
        if (blk_size == 0 || blk_size > MAX_SIZE) {
            return error("ReadBlockFromDisk: bad block size %u for %s", blk_size, pos.ToString());
        }
        std::vector<uint8_t> buf(blk_size);
        if (PositionalRead(fd, buf.data(), blk_size, (int64_t)pos.nPos) != (ssize_t)blk_size) {
            fclose(t_read_file); t_read_file = nullptr; t_read_file_num = -1;
            return error("ReadBlockFromDisk: pread block failed for %s", pos.ToString());
        }
        try {
            CDataStream ds(buf, SER_DISK, CLIENT_VERSION);
            ds >> block;
        } catch (const std::exception& e) {
            return error("%s: Deserialize error - %s at %s", __func__, e.what(), pos.ToString());
        }
    } else {
        // Open history file to read
        CAutoFile filein(OpenBlockFile(pos, true), SER_DISK, CLIENT_VERSION);
        if (filein.IsNull()) {
            return error("ReadBlockFromDisk: OpenBlockFile failed for %s", pos.ToString());
        }

        // Read block
        try {
            filein >> block;
        } catch (const std::exception& e) {
            return error("%s: Deserialize or I/O error - %s at %s", __func__, e.what(), pos.ToString());
        }
    }

    // Check the header
    bool isPoS = block.IsProofOfStake();

// LogPrintf ("isPoS %d \n", isPoS);

/*
FILE *f = fopen ("/root/flurm", "a");
fprintf(f,"  blockstorage.cpp nVersion = %d\n", block.nVersion);
fprintf(f, "  nTime    = %u\n", block.nTime);
fprintf(f, "  nBits    = 0x%08x\n", block.nBits);
fprintf(f, "  nNonce   = %u\n", block.nNonce);
fprintf(f, "  hash     = %s\n", block.GetHash().ToString().c_str());
fprintf(f, "  powhash  = %s\n", block.GetPoWHash().ToString().c_str());
fprintf(f, "  merkle   = %s\n", block.hashMerkleRoot.ToString().c_str());
fclose(f);
*/

    // legacy digitalcoin is multi-algo PoW (scrypt/sha256d/x11 per block); lynx's single
    // GetPoWHash can't match its real per-block hash, so blanket-skip this read-time PoW
    // check on digitalcoin during legacy sync; re-introduce at cutover.
    if (std::string(CURRENT_CHAIN) != "digitalcoin" && !isPoS && !CheckProofOfWork(block.GetPoWHash(), block.nBits, GetConsensus())) {
        return error("ReadBlockFromDisk: Errors in block header at %s", pos.ToString());
    }

    // Signet only: check block solution
    if (GetConsensus().signet_blocks && !CheckSignetBlockSolution(block, GetConsensus())) {
        return error("ReadBlockFromDisk: Errors in block solution at %s", pos.ToString());
    }

    return true;
}

bool BlockManager::ReadBlockFromDisk(CBlock& block, const CBlockIndex& index, bool cached) const
{
    const FlatFilePos block_pos{WITH_LOCK(cs_main, return index.GetBlockPos())};

    // Deserialize this block's txs in its own height's format: legacy (with nTime) at or below the
    // transition, Lynx above. Without this a stale global (e.g. left by mining) misreads the tx stream.
    g_currentValidatingBlockHeight = index.nHeight;
    if (!ReadBlockFromDisk(block, block_pos, cached)) {
        return false;
    }
    if (block.GetHash() != index.GetBlockHash()) {
        return error("ReadBlockFromDisk(CBlock&, CBlockIndex*): GetHash() doesn't match index for %s at %s",
                     index.ToString(), block_pos.ToString());
    }
    return true;
}

bool BlockManager::ReadRawBlockFromDisk(std::vector<uint8_t>& block, const FlatFilePos& pos, const CMessageHeader::MessageStartChars& message_start) const
{
    FlatFilePos hpos = pos;
    hpos.nPos -= 8; // Seek back 8 bytes for meta header
    AutoFile filein{OpenBlockFile(hpos, true)};
    if (filein.IsNull()) {
        return error("%s: OpenBlockFile failed for %s", __func__, pos.ToString());
    }

    try {
        CMessageHeader::MessageStartChars blk_start;
        unsigned int blk_size;

        filein >> blk_start >> blk_size;

        if (memcmp(blk_start, message_start, CMessageHeader::MESSAGE_START_SIZE)) {
            return error("%s: Block magic mismatch for %s: %s versus expected %s", __func__, pos.ToString(),
                         HexStr(blk_start),
                         HexStr(message_start));
        }

        if (blk_size > MAX_SIZE) {
            return error("%s: Block data is larger than maximum deserialization size for %s: %s versus %s", __func__, pos.ToString(),
                         blk_size, MAX_SIZE);
        }

        block.resize(blk_size); // Zeroing of memory is intentional here
        filein.read(MakeWritableByteSpan(block));
    } catch (const std::exception& e) {
        return error("%s: Read from block file failed: %s for %s", __func__, e.what(), pos.ToString());
    }

    return true;
}

FlatFilePos BlockManager::SaveBlockToDisk(const CBlock& block, int nHeight, CChain& active_chain, const FlatFilePos* dbp)
{
    // Serialize this block's txs in its own height's format (legacy with nTime at or below the
    // transition, Lynx above) for both the size computation and the disk write below.
    auto wbf_prev = ibd_now();
    g_currentValidatingBlockHeight = nHeight;
    unsigned int nBlockSize = ::GetSerializeSize(block, CLIENT_VERSION);
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_wbf_serialize += n - wbf_prev; wbf_prev = n; }
    FlatFilePos blockPos;
    const auto position_known {dbp != nullptr};
    if (position_known) {
        blockPos = *dbp;
    } else {
        // when known, blockPos.nPos points at the offset of the block data in the blk file. that already accounts for
        // the serialization header present in the file (the 4 magic message start bytes + the 4 length bytes = 8 bytes = BLOCK_SERIALIZATION_HEADER_SIZE).
        // we add BLOCK_SERIALIZATION_HEADER_SIZE only for new blocks since they will have the serialization header added when written to disk.
        nBlockSize += static_cast<unsigned int>(BLOCK_SERIALIZATION_HEADER_SIZE);
    }
    if (!FindBlockPos(blockPos, nBlockSize, nHeight, active_chain, block.GetBlockTime(), position_known)) {
        error("%s: FindBlockPos failed", __func__);
        return FlatFilePos();
    }
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_wbf_findpos += n - wbf_prev; wbf_prev = n; }
    if (!position_known) {
        if (!WriteBlockToDisk(block, blockPos, GetParams().MessageStart())) {
            AbortNode("Failed to write block");
            return FlatFilePos();
        }
    }
    { auto n = ibd_now(); if (IBD_TIMING && g_sync_active) g_wbf_write += n - wbf_prev; }
    return blockPos;
}

class ImportingNow
{
    std::atomic<bool>& m_importing;

public:
    ImportingNow(std::atomic<bool>& importing) : m_importing{importing}
    {
        assert(m_importing == false);
        m_importing = true;
    }
    ~ImportingNow()
    {
        assert(m_importing == true);
        m_importing = false;
    }
};

void ThreadImport(ChainstateManager& chainman, std::vector<fs::path> vImportFiles, const fs::path& mempool_path)
{
    SetSyscallSandboxPolicy(SyscallSandboxPolicy::INITIALIZATION_LOAD_BLOCKS);
    ScheduleBatchPriority();

    {
        ImportingNow imp{chainman.m_blockman.m_importing};

        // -reindex
        if (fReindex) {
            // Seed the genesis block into the index before scanning the block files. The
            // scan re-accepts each block via AcceptBlock/CheckTransaction; the genesis is
            // added here via LoadGenesisBlock (the same path normal startup uses, which
            // does not re-run CheckTransaction), so the scan finds it already present and
            // skips re-accepting it. Without this, an assimilated chain whose genesis
            // coinbase carries a long message (scriptSig > 100 bytes) fails the coinbase
            // length check during reindex, invalidating the genesis and orphaning the
            // whole chain. No-op once the genesis is present; mirrors the call below.
            chainman.ActiveChainstate().LoadGenesisBlock();
            int nFile = 0;
            // Map of disk positions for blocks with unknown parent (only used for reindex);
            // parent hash -> child disk position, multiple children can have the same parent.
            std::multimap<uint256, FlatFilePos> blocks_with_unknown_parent;
            while (true) {
                FlatFilePos pos(nFile, 0);
                if (!fs::exists(chainman.m_blockman.GetBlockPosFilename(pos))) {
                    break; // No block files left to reindex
                }
                FILE* file = chainman.m_blockman.OpenBlockFile(pos, true);
                if (!file) {
                    break; // This error is logged in OpenBlockFile
                }
                LogPrintf("Reindexing block file blk%05u.dat...\n", (unsigned int)nFile);
                chainman.ActiveChainstate().LoadExternalBlockFile(file, &pos, &blocks_with_unknown_parent);
                if (ShutdownRequested()) {
                    LogPrintf("Shutdown requested. Exit %s\n", __func__);
                    return;
                }
                nFile++;
            }
            WITH_LOCK(::cs_main, chainman.m_blockman.m_block_tree_db->WriteReindexing(false));
            fReindex = false;
            LogPrintf("Reindexing finished\n");
            // To avoid ending up in a situation without genesis block, re-try initializing (no-op if reindexing worked):
            chainman.ActiveChainstate().LoadGenesisBlock();
        }

        // -loadblock=
        for (const fs::path& path : vImportFiles) {
            FILE* file = fsbridge::fopen(path, "rb");
            if (file) {
                LogPrintf("Importing blocks file %s...\n", fs::PathToString(path));
                chainman.ActiveChainstate().LoadExternalBlockFile(file);
                if (ShutdownRequested()) {
                    LogPrintf("Shutdown requested. Exit %s\n", __func__);
                    return;
                }
            } else {
                LogPrintf("Warning: Could not open blocks file %s\n", fs::PathToString(path));
            }
        }

        // scan for better chains in the block chain database, that are not yet connected in the active best chain

        // We can't hold cs_main during ActivateBestChain even though we're accessing
        // the chainman unique_ptrs since ABC requires us not to be holding cs_main, so retrieve
        // the relevant pointers before the ABC call.
        for (Chainstate* chainstate : WITH_LOCK(::cs_main, return chainman.GetAll())) {
            BlockValidationState state;
            if (!chainstate->ActivateBestChain(state, nullptr)) {
                LogPrintf("Failed to connect best block (%s)\n", state.ToString());
                StartShutdown();
                return;
            }
        }

        if (chainman.m_blockman.StopAfterBlockImport()) {
            LogPrintf("Stopping after block import\n");
            StartShutdown();
            return;
        }
    } // End scope of ImportingNow
    chainman.ActiveChainstate().LoadMempool(mempool_path);
}
} // namespace node
