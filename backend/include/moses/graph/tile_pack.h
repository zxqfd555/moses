#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

struct sqlite3;  // forward declaration; avoids leaking <sqlite3.h> into headers

namespace NMoses {
    // A packed tile store: instead of one JSON file per tile (which would be ~26k
    // inodes for all of France at 0.05 degrees), every tile blob is concatenated into
    // ONE `<prefix>.dat` data file and indexed by a `<prefix>.sqlite` table mapping
    // (x, y, version) -> (offset, length). Two inodes total, regardless of tile count.
    //
    // Reads use pread() on a shared read-only fd (no shared cursor, so it is safe to
    // call concurrently from the multi-threaded server). Writes (the one-time offline
    // prep) append to the data file at a tracked offset and record the slice in the
    // index. The SQLite connection and the write offset are mutex-guarded, mirroring
    // TSqliteStorage. The index uses the default rollback journal, so at rest the pack
    // is exactly two files (no persistent -wal/-shm).
    class TTilePack {
    public:
        // Opens (creating if absent) `<prefix>.dat` and `<prefix>.sqlite`.
        explicit TTilePack(const std::string& prefix);
        ~TTilePack();

        TTilePack(const TTilePack&) = delete;
        TTilePack& operator=(const TTilePack&) = delete;

        // Is a tile indexed? (Distinguishes "absent" from "present but empty" — an
        // empty stored tile returns true here but "" from Read, like the per-file
        // cache distinguishes a missing file from an empty elements array.)
        bool Has(int32_t x, int32_t y, int version) const;

        // The tile's stored bytes, or "" if absent (or if it was stored empty).
        std::string Read(int32_t x, int32_t y, int version) const;

        // Append a tile's bytes and index it. Re-appending the same (x,y,version)
        // overwrites the index slice; the old bytes are simply orphaned in the data
        // file (a fresh re-prep should start from a deleted pack).
        void Append(int32_t x, int32_t y, int version, const std::string& bytes);

        // Number of indexed tiles.
        size_t TileCount() const;

    private:
        std::string Prefix;
        int ReadFd = -1;            // O_RDONLY, shared across threads via pread
        int WriteFd = -1;           // O_WRONLY|O_CREAT, opened lazily on first Append
        sqlite3* Idx = nullptr;
        mutable std::mutex Mutex;    // guards Idx, WriteFd and WriteOffset
        uint64_t WriteOffset = 0;    // current end of the data file (next append point)
    };

    // Process-wide pack, one shared instance per prefix. TPbfTileSource is constructed
    // per search, so without sharing two concurrent jobs would open two packs over the
    // same .dat and append at colliding offsets. The singleton funnels every read and
    // append through one mutex-guarded offset + connection.
    std::shared_ptr<TTilePack> GetTilePack(const std::string& prefix);
} // namespace NMoses
