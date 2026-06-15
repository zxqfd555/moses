#pragma once

#include <mutex>
#include <string>

#include "moses/storage/durable_storage.h"

struct sqlite3;  // forward declaration; avoids leaking <sqlite3.h> into headers

namespace NMoses {
    // SQLite-backed durable storage. Every logical table lives in one physical
    // table `kv(tbl, k, doc)` where `doc` is the JSON document; field matches use
    // SQLite's json_extract(). All calls are serialised with a mutex so the server
    // and the job worker can share one instance safely.
    class TSqliteStorage : public IDurableStorage {
    public:
        // `path` is a database file, or ":memory:" for an ephemeral test database.
        explicit TSqliteStorage(const std::string& path);
        ~TSqliteStorage() override;

        TSqliteStorage(const TSqliteStorage&) = delete;
        TSqliteStorage& operator=(const TSqliteStorage&) = delete;

        void SetValue(const std::string& table, const std::string& key,
                      const nlohmann::json& doc) override;
        bool AppendValue(const std::string& table, const std::string& key,
                         const nlohmann::json& doc) override;
        std::optional<nlohmann::json> GetByKey(const std::string& table,
                                               const std::string& key) override;
        std::vector<nlohmann::json> GetValues(const std::string& table,
                                              const TFieldMatches& matches) override;

    private:
        sqlite3* Db = nullptr;
        std::mutex Mutex;
    };
} // namespace NMoses
