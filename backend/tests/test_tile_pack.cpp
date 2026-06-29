#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#include "moses/graph/tile_pack.h"

using namespace NMoses;

namespace {
    // A unique directory per test name — ctest runs tests in parallel (-j), so a shared
    // path would race on pack.dat / pack.sqlite between concurrently-running tests.
    std::string TempPrefix(const std::string& name) {
        const auto dir = std::filesystem::temp_directory_path() / ("moses_tilepack_test_" + name);
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        return (dir / "pack").string();
    }
} // namespace

TEST(TilePack, RoundTripAndPersistence) {
    const std::string prefix = TempPrefix("roundtrip");
    constexpr int kVer = 200050;

    {
        TTilePack pack(prefix);
        EXPECT_FALSE(pack.Has(1, 2, kVer));
        EXPECT_EQ(pack.Read(1, 2, kVer), "");

        pack.Append(1, 2, kVer, "hello");
        pack.Append(3, 4, kVer, "{\"elements\":[]}");
        pack.Append(-5, -6, kVer, "");  // an empty tile is "present" but reads as ""

        EXPECT_TRUE(pack.Has(1, 2, kVer));
        EXPECT_EQ(pack.Read(1, 2, kVer), "hello");
        EXPECT_EQ(pack.Read(3, 4, kVer), "{\"elements\":[]}");
        EXPECT_TRUE(pack.Has(-5, -6, kVer));        // indexed...
        EXPECT_EQ(pack.Read(-5, -6, kVer), "");     // ...but empty payload
        EXPECT_EQ(pack.TileCount(), 3u);

        // A different version key is a different tile.
        EXPECT_FALSE(pack.Has(1, 2, kVer + 1));
    }

    // Reopen: everything persisted across instances.
    {
        TTilePack pack(prefix);
        EXPECT_TRUE(pack.Has(1, 2, kVer));
        EXPECT_EQ(pack.Read(1, 2, kVer), "hello");
        EXPECT_EQ(pack.Read(3, 4, kVer), "{\"elements\":[]}");
        EXPECT_FALSE(pack.Has(9, 9, kVer));
        EXPECT_EQ(pack.TileCount(), 3u);

        // Overwrite an existing tile (old bytes orphaned, index repointed).
        pack.Append(1, 2, kVer, "changed-and-longer");
        EXPECT_EQ(pack.Read(1, 2, kVer), "changed-and-longer");
        EXPECT_EQ(pack.TileCount(), 3u);  // still 3 logical tiles
    }

    // The pack is exactly two files at rest (the whole point: not one inode per tile).
    EXPECT_TRUE(std::filesystem::exists(prefix + ".dat"));
    EXPECT_TRUE(std::filesystem::exists(prefix + ".sqlite"));

    std::filesystem::remove_all(std::filesystem::path(prefix).parent_path());
}

TEST(TilePack, SharedSingletonPerPrefix) {
    const std::string prefix = TempPrefix("singleton");
    auto a = GetTilePack(prefix);
    auto b = GetTilePack(prefix);
    EXPECT_EQ(a.get(), b.get());  // same instance -> consistent append offset
    a->Append(7, 8, 200050, "via-singleton");
    EXPECT_EQ(b->Read(7, 8, 200050), "via-singleton");
    std::filesystem::remove_all(std::filesystem::path(prefix).parent_path());
}
