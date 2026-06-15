#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace NMoses {
    // A small key/value document store that persists across runs. Values are JSON
    // documents grouped into named logical "tables". This is the seam we keep
    // narrow so we can swap SQLite for something more production-grade later.
    class IDurableStorage {
    public:
        // Field name + expected value pairs that a row must match.
        using TFieldMatches = std::vector<std::pair<std::string, std::string>>;

        // Insert or overwrite the document at (table, key).
        virtual void SetValue(const std::string& table, const std::string& key,
                              const nlohmann::json& doc) = 0;

        // Insert only if (table, key) does not yet exist. Returns true if inserted,
        // false if the key was already present (left untouched).
        virtual bool AppendValue(const std::string& table, const std::string& key,
                                 const nlohmann::json& doc) = 0;

        // The document stored at (table, key), if any.
        virtual std::optional<nlohmann::json> GetByKey(const std::string& table,
                                                       const std::string& key) = 0;

        // Every document in `table` whose top-level fields match ALL the given
        // (field, value) pairs. An empty match list returns the whole table.
        virtual std::vector<nlohmann::json> GetValues(const std::string& table,
                                                      const TFieldMatches& matches) = 0;

        virtual ~IDurableStorage() = default;
    };
} // namespace NMoses
