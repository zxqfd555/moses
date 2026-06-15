#include <gtest/gtest.h>

#include "moses/storage/sqlite_storage.h"

using namespace NMoses;

namespace {
    TSqliteStorage MakeMemoryStore() {
        return TSqliteStorage(":memory:");
    }

    TEST(SqliteStorage, SetAndGetByKey) {
        TSqliteStorage store = MakeMemoryStore();
        store.SetValue("jobs", "tok1", {{"state", "done"}, {"score", 42}});

        auto doc = store.GetByKey("jobs", "tok1");
        ASSERT_TRUE(doc.has_value());
        EXPECT_EQ((*doc)["state"], "done");
        EXPECT_EQ((*doc)["score"], 42);
    }

    TEST(SqliteStorage, SetOverwrites) {
        TSqliteStorage store = MakeMemoryStore();
        store.SetValue("jobs", "tok1", {{"state", "pending"}});
        store.SetValue("jobs", "tok1", {{"state", "done"}});
        auto doc = store.GetByKey("jobs", "tok1");
        ASSERT_TRUE(doc.has_value());
        EXPECT_EQ((*doc)["state"], "done") << "SetValue must upsert";
    }

    TEST(SqliteStorage, AppendOnlyIfAbsent) {
        TSqliteStorage store = MakeMemoryStore();
        EXPECT_TRUE(store.AppendValue("jobs", "tok1", {{"state", "pending"}}));
        // Second append for the same key is a no-op and reports false.
        EXPECT_FALSE(store.AppendValue("jobs", "tok1", {{"state", "OTHER"}}));
        auto doc = store.GetByKey("jobs", "tok1");
        ASSERT_TRUE(doc.has_value());
        EXPECT_EQ((*doc)["state"], "pending") << "append must not overwrite";
    }

    TEST(SqliteStorage, GetByKeyMissing) {
        TSqliteStorage store = MakeMemoryStore();
        EXPECT_FALSE(store.GetByKey("jobs", "nope").has_value());
    }

    TEST(SqliteStorage, TablesAreIsolated) {
        TSqliteStorage store = MakeMemoryStore();
        store.SetValue("a", "k", {{"v", 1}});
        store.SetValue("b", "k", {{"v", 2}});
        EXPECT_EQ((*store.GetByKey("a", "k"))["v"], 1);
        EXPECT_EQ((*store.GetByKey("b", "k"))["v"], 2);
    }

    TEST(SqliteStorage, GetValuesByFieldMatch) {
        TSqliteStorage store = MakeMemoryStore();
        store.SetValue("places", "p1", {{"kind", "beach"}, {"name", "Plage"}});
        store.SetValue("places", "p2", {{"kind", "castle"}, {"name", "Chateau"}});
        store.SetValue("places", "p3", {{"kind", "beach"}, {"name", "Sable"}});

        const auto beaches = store.GetValues("places", {{"kind", "beach"}});
        EXPECT_EQ(beaches.size(), 2u);
        for (const auto& row : beaches) {
            EXPECT_EQ(row["kind"], "beach");
        }
    }

    TEST(SqliteStorage, GetValuesMultiFieldMatch) {
        TSqliteStorage store = MakeMemoryStore();
        store.SetValue("places", "p1", {{"kind", "beach"}, {"region", "north"}});
        store.SetValue("places", "p2", {{"kind", "beach"}, {"region", "south"}});

        const auto rows = store.GetValues("places", {{"kind", "beach"}, {"region", "south"}});
        ASSERT_EQ(rows.size(), 1u);
        EXPECT_EQ(rows[0]["region"], "south");
    }

    TEST(SqliteStorage, GetValuesEmptyMatchReturnsWholeTable) {
        TSqliteStorage store = MakeMemoryStore();
        store.SetValue("places", "p1", {{"kind", "beach"}});
        store.SetValue("places", "p2", {{"kind", "castle"}});
        EXPECT_EQ(store.GetValues("places", {}).size(), 2u);
    }
} // namespace
