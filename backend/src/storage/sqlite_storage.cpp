#include "moses/storage/sqlite_storage.h"

#include <stdexcept>

#include <sqlite3.h>

namespace NMoses {
    namespace {
        // Run a statement that returns no rows, throwing on error.
        void Exec(sqlite3* db, const char* sql) {
            char* err = nullptr;
            if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
                const std::string message = err ? err : "unknown error";
                sqlite3_free(err);
                throw std::runtime_error("sqlite exec failed: " + message);
            }
        }

        // RAII wrapper for a prepared statement.
        class TStatement {
        public:
            TStatement(sqlite3* db, const std::string& sql) {
                if (sqlite3_prepare_v2(db, sql.c_str(), -1, &Stmt, nullptr) != SQLITE_OK) {
                    throw std::runtime_error(std::string("sqlite prepare failed: ") +
                                             sqlite3_errmsg(db));
                }
            }
            ~TStatement() { sqlite3_finalize(Stmt); }

            TStatement(const TStatement&) = delete;
            TStatement& operator=(const TStatement&) = delete;

            void BindText(int index, const std::string& value) {
                // SQLITE_TRANSIENT: SQLite copies the string, so our buffer can die.
                sqlite3_bind_text(Stmt, index, value.c_str(), -1, SQLITE_TRANSIENT);
            }
            int Step() { return sqlite3_step(Stmt); }
            std::string ColumnText(int col) {
                const unsigned char* text = sqlite3_column_text(Stmt, col);
                return text ? reinterpret_cast<const char*>(text) : "";
            }
            sqlite3_stmt* Raw() { return Stmt; }

        private:
            sqlite3_stmt* Stmt = nullptr;
        };
    } // namespace

    TSqliteStorage::TSqliteStorage(const std::string& path) {
        if (sqlite3_open(path.c_str(), &Db) != SQLITE_OK) {
            const std::string message = Db ? sqlite3_errmsg(Db) : "could not open database";
            sqlite3_close(Db);
            throw std::runtime_error("sqlite open failed: " + message);
        }
        // One physical table holds every logical table's documents.
        Exec(Db,
             "CREATE TABLE IF NOT EXISTS kv ("
             "  tbl TEXT NOT NULL,"
             "  k   TEXT NOT NULL,"
             "  doc TEXT NOT NULL,"
             "  PRIMARY KEY (tbl, k)"
             ");");
    }

    TSqliteStorage::~TSqliteStorage() {
        sqlite3_close(Db);
    }

    void TSqliteStorage::SetValue(const std::string& table, const std::string& key,
                                  const nlohmann::json& doc) {
        std::lock_guard<std::mutex> lock(Mutex);
        TStatement stmt(Db, "INSERT OR REPLACE INTO kv (tbl, k, doc) VALUES (?, ?, ?);");
        stmt.BindText(1, table);
        stmt.BindText(2, key);
        stmt.BindText(3, doc.dump());
        if (stmt.Step() != SQLITE_DONE) {
            throw std::runtime_error(std::string("sqlite SetValue failed: ") + sqlite3_errmsg(Db));
        }
    }

    bool TSqliteStorage::AppendValue(const std::string& table, const std::string& key,
                                     const nlohmann::json& doc) {
        std::lock_guard<std::mutex> lock(Mutex);
        // INSERT OR IGNORE leaves an existing row untouched; changes() tells us
        // whether a new row was actually inserted.
        TStatement stmt(Db, "INSERT OR IGNORE INTO kv (tbl, k, doc) VALUES (?, ?, ?);");
        stmt.BindText(1, table);
        stmt.BindText(2, key);
        stmt.BindText(3, doc.dump());
        if (stmt.Step() != SQLITE_DONE) {
            throw std::runtime_error(std::string("sqlite AppendValue failed: ") + sqlite3_errmsg(Db));
        }
        return sqlite3_changes(Db) > 0;
    }

    std::optional<nlohmann::json> TSqliteStorage::GetByKey(const std::string& table,
                                                           const std::string& key) {
        std::lock_guard<std::mutex> lock(Mutex);
        TStatement stmt(Db, "SELECT doc FROM kv WHERE tbl = ? AND k = ?;");
        stmt.BindText(1, table);
        stmt.BindText(2, key);
        if (stmt.Step() == SQLITE_ROW) {
            return nlohmann::json::parse(stmt.ColumnText(0), nullptr, false);
        }
        return std::nullopt;
    }

    std::vector<nlohmann::json> TSqliteStorage::GetValues(const std::string& table,
                                                          const TFieldMatches& matches) {
        std::lock_guard<std::mutex> lock(Mutex);

        // Build "... AND json_extract(doc,'$.field') = ?" for each requested field.
        std::string sql = "SELECT doc FROM kv WHERE tbl = ?";
        for (const auto& [field, value] : matches) {
            (void)value;
            // The field name is interpolated (it is developer-supplied, not user
            // input); the matched VALUE is always bound as a parameter.
            sql += " AND json_extract(doc, '$." + field + "') = ?";
        }
        sql += ";";

        TStatement stmt(Db, sql);
        int param = 1;
        stmt.BindText(param++, table);
        for (const auto& [field, value] : matches) {
            (void)field;
            stmt.BindText(param++, value);
        }

        std::vector<nlohmann::json> rows;
        while (stmt.Step() == SQLITE_ROW) {
            rows.push_back(nlohmann::json::parse(stmt.ColumnText(0), nullptr, false));
        }
        return rows;
    }
} // namespace NMoses
