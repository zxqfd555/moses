#include "moses/graph/tile_pack.h"

#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include <map>
#include <stdexcept>
#include <vector>

#include <sqlite3.h>
#include <spdlog/spdlog.h>

namespace NMoses {
    namespace {
        void Exec(sqlite3* db, const char* sql) {
            char* err = nullptr;
            if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
                const std::string message = err ? err : "unknown error";
                sqlite3_free(err);
                throw std::runtime_error("tile_pack sqlite exec failed: " + message);
            }
        }
    } // namespace

    TTilePack::TTilePack(const std::string& prefix) : Prefix(prefix) {
        const std::string dataPath = Prefix + ".dat";
        const std::string idxPath = Prefix + ".sqlite";

        if (sqlite3_open(idxPath.c_str(), &Idx) != SQLITE_OK) {
            const std::string message = Idx ? sqlite3_errmsg(Idx) : "could not open index";
            sqlite3_close(Idx);
            throw std::runtime_error("tile_pack: cannot open index " + idxPath + ": " + message);
        }
        Exec(Idx,
             "CREATE TABLE IF NOT EXISTS tiles ("
             "  x   INTEGER NOT NULL,"
             "  y   INTEGER NOT NULL,"
             "  ver INTEGER NOT NULL,"
             "  off INTEGER NOT NULL,"
             "  len INTEGER NOT NULL,"
             "  PRIMARY KEY (x, y, ver)"
             ");");
        // Memory-map the (tiny) index for fast point lookups; default journal keeps
        // the pack to two files at rest.
        Exec(Idx, "PRAGMA mmap_size=268435456;");

        // Read fd: shared across threads via pread (no shared cursor).
        ReadFd = ::open(dataPath.c_str(), O_RDONLY | O_CREAT, 0644);
        if (ReadFd < 0) {
            sqlite3_close(Idx);
            throw std::runtime_error("tile_pack: cannot open data file " + dataPath);
        }
        struct stat st {};
        if (::fstat(ReadFd, &st) == 0) {
            WriteOffset = static_cast<uint64_t>(st.st_size);
        }
    }

    TTilePack::~TTilePack() {
        if (ReadFd >= 0) {
            ::close(ReadFd);
        }
        if (WriteFd >= 0) {
            ::close(WriteFd);
        }
        sqlite3_close(Idx);
    }

    bool TTilePack::Has(int32_t x, int32_t y, int version) const {
        std::lock_guard<std::mutex> lock(Mutex);
        sqlite3_stmt* stmt = nullptr;
        sqlite3_prepare_v2(Idx, "SELECT 1 FROM tiles WHERE x=? AND y=? AND ver=?;", -1, &stmt,
                           nullptr);
        sqlite3_bind_int(stmt, 1, x);
        sqlite3_bind_int(stmt, 2, y);
        sqlite3_bind_int(stmt, 3, version);
        const bool found = sqlite3_step(stmt) == SQLITE_ROW;
        sqlite3_finalize(stmt);
        return found;
    }

    std::string TTilePack::Read(int32_t x, int32_t y, int version) const {
        uint64_t off = 0;
        uint64_t len = 0;
        {
            std::lock_guard<std::mutex> lock(Mutex);
            sqlite3_stmt* stmt = nullptr;
            sqlite3_prepare_v2(Idx, "SELECT off, len FROM tiles WHERE x=? AND y=? AND ver=?;", -1,
                               &stmt, nullptr);
            sqlite3_bind_int(stmt, 1, x);
            sqlite3_bind_int(stmt, 2, y);
            sqlite3_bind_int(stmt, 3, version);
            if (sqlite3_step(stmt) != SQLITE_ROW) {
                sqlite3_finalize(stmt);
                return "";
            }
            off = static_cast<uint64_t>(sqlite3_column_int64(stmt, 0));
            len = static_cast<uint64_t>(sqlite3_column_int64(stmt, 1));
            sqlite3_finalize(stmt);
        }
        if (len == 0) {
            return "";
        }
        // pread on the shared read fd is thread-safe (its own offset per call).
        std::string buf(len, '\0');
        uint64_t got = 0;
        while (got < len) {
            const ssize_t n = ::pread(ReadFd, buf.data() + got, len - got, off + got);
            if (n <= 0) {
                spdlog::warn("tile_pack: short read for tile {},{} v{}", x, y, version);
                return "";
            }
            got += static_cast<uint64_t>(n);
        }
        return buf;
    }

    void TTilePack::Append(int32_t x, int32_t y, int version, const std::string& bytes) {
        std::lock_guard<std::mutex> lock(Mutex);
        if (WriteFd < 0) {
            WriteFd = ::open((Prefix + ".dat").c_str(), O_WRONLY | O_CREAT, 0644);
            if (WriteFd < 0) {
                throw std::runtime_error("tile_pack: cannot open data file for write");
            }
        }
        const uint64_t off = WriteOffset;
        uint64_t written = 0;
        while (written < bytes.size()) {
            const ssize_t n =
                ::pwrite(WriteFd, bytes.data() + written, bytes.size() - written, off + written);
            if (n <= 0) {
                throw std::runtime_error("tile_pack: write failed");
            }
            written += static_cast<uint64_t>(n);
        }
        WriteOffset += bytes.size();

        sqlite3_stmt* stmt = nullptr;
        sqlite3_prepare_v2(
            Idx, "INSERT OR REPLACE INTO tiles (x, y, ver, off, len) VALUES (?, ?, ?, ?, ?);", -1,
            &stmt, nullptr);
        sqlite3_bind_int(stmt, 1, x);
        sqlite3_bind_int(stmt, 2, y);
        sqlite3_bind_int(stmt, 3, version);
        sqlite3_bind_int64(stmt, 4, static_cast<sqlite3_int64>(off));
        sqlite3_bind_int64(stmt, 5, static_cast<sqlite3_int64>(bytes.size()));
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            sqlite3_finalize(stmt);
            throw std::runtime_error(std::string("tile_pack: index insert failed: ") +
                                     sqlite3_errmsg(Idx));
        }
        sqlite3_finalize(stmt);
    }

    size_t TTilePack::TileCount() const {
        std::lock_guard<std::mutex> lock(Mutex);
        sqlite3_stmt* stmt = nullptr;
        sqlite3_prepare_v2(Idx, "SELECT COUNT(*) FROM tiles;", -1, &stmt, nullptr);
        size_t count = 0;
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            count = static_cast<size_t>(sqlite3_column_int64(stmt, 0));
        }
        sqlite3_finalize(stmt);
        return count;
    }

    std::shared_ptr<TTilePack> GetTilePack(const std::string& prefix) {
        static std::mutex mutex;
        static std::map<std::string, std::shared_ptr<TTilePack>> cache;
        std::lock_guard<std::mutex> lock(mutex);
        auto it = cache.find(prefix);
        if (it == cache.end()) {
            it = cache.emplace(prefix, std::make_shared<TTilePack>(prefix)).first;
        }
        return it->second;
    }
} // namespace NMoses
