#include <gtest/gtest.h>

#include "moses/graph/poi_factory.h"

using namespace NMoses;

namespace {
    const TGeoPoint kLoc{48.70, 2.10};

    TEST(PoiFactory, NonPoiTagsYieldNullptr) {
        EXPECT_EQ(CreatePoi(kLoc, {{"shop", "bakery"}}), nullptr);
        EXPECT_EQ(CreatePoi(kLoc, {{"highway", "residential"}}), nullptr);
    }

    TEST(PoiFactory, NonCastleHasNoVisitorAccessFlag) {
        // Only castles/manors carry the visitor-access flag; everything else is kept
        // unconditionally by the builder, so the flag is irrelevant (false) here.
        auto poi = CreatePoi(kLoc, {{"tourism", "viewpoint"}});
        ASSERT_NE(poi, nullptr);
        EXPECT_EQ(poi->Data().Kind, EPoiKind::Belvedere);
        EXPECT_FALSE(poi->HasVisitorAccess());
    }

    TEST(PoiFactory, CastleVisitorAccessFromHoursOrFee) {
        // Opening hours, the visitor-specific variant, or a stated fee (even "no") all
        // mark a castle/manor as documented-visitable.
        EXPECT_TRUE(CreatePoi(kLoc, {{"historic", "castle"},
                                     {"opening_hours", "Mo-Su 10:00-18:00"}})->HasVisitorAccess());
        EXPECT_TRUE(CreatePoi(kLoc, {{"historic", "fort"},
                                     {"opening_hours:visitors", "Apr-Oct 10:00-18:00"}})->HasVisitorAccess());
        EXPECT_TRUE(CreatePoi(kLoc, {{"historic", "castle"}, {"fee", "yes"}})->HasVisitorAccess());
        EXPECT_TRUE(CreatePoi(kLoc, {{"historic", "castle"}, {"fee", "no"}})->HasVisitorAccess());
        // No hours, no fee -> no documented access (the builder then looks at surroundings).
        EXPECT_FALSE(CreatePoi(kLoc, {{"historic", "castle"}})->HasVisitorAccess());
    }

    TEST(PoiFactory, ManorClassifiesAsCastleCategory) {
        auto manor = CreatePoi(kLoc, {{"historic", "manor"}});
        ASSERT_NE(manor, nullptr);
        EXPECT_EQ(manor->Data().Kind, EPoiKind::Castle);
        EXPECT_EQ(PoiCategory(manor->Data()), "castle");
    }

    TEST(PoiFactory, CategoryLabels) {
        auto cat = [](const nlohmann::json& tags) {
            return std::string(PoiCategory(CreatePoi(kLoc, tags)->Data()));
        };
        EXPECT_EQ(cat({{"historic", "castle"}}), "castle");
        EXPECT_EQ(cat({{"amenity", "place_of_worship"}}), "church");
        EXPECT_EQ(cat({{"tourism", "viewpoint"}}), "viewpoint");
        EXPECT_EQ(cat({{"historic", "memorial"}}), "memorial");
        EXPECT_EQ(cat({{"tourism", "museum"}}), "museum");
        EXPECT_EQ(cat({{"amenity", "drinking_water"}}), "water");
    }

    TEST(PoiFactory, ExtractsPhotoAndHeritage) {
        auto img = CreatePoi(kLoc, {{"tourism", "artwork"}, {"image", "http://ex/p.jpg"}});
        ASSERT_NE(img, nullptr);
        EXPECT_EQ(img->Data().PhotoUrl, "http://ex/p.jpg");

        auto commons = CreatePoi(kLoc, {{"historic", "memorial"},
                                        {"wikimedia_commons", "File:Some photo.jpg"}});
        ASSERT_NE(commons, nullptr);
        EXPECT_EQ(commons->Data().PhotoUrl,
                  "https://commons.wikimedia.org/wiki/Special:FilePath/Some_photo.jpg");

        // A Commons *page* URL mistakenly put in `image` is normalised to a direct URL.
        auto imagePage = CreatePoi(kLoc, {{"historic", "memorial"},
                                          {"image", "https://commons.wikimedia.org/wiki/File:Stein A.jpg"}});
        ASSERT_NE(imagePage, nullptr);
        EXPECT_EQ(imagePage->Data().PhotoUrl,
                  "https://commons.wikimedia.org/wiki/Special:FilePath/Stein_A.jpg");

        // A Commons *Category* is a gallery, not a single file -> no photo (the
        // Fondation de Coubertin case), rather than a broken Special:FilePath URL.
        auto category = CreatePoi(kLoc, {{"historic", "castle"},
                                         {"wikimedia_commons", "Category:Château de Coubertin"}});
        ASSERT_NE(category, nullptr);
        EXPECT_TRUE(category->Data().PhotoUrl.empty());

        auto heritage = CreatePoi(kLoc, {{"historic", "monument"}, {"heritage", "2"}});
        ASSERT_NE(heritage, nullptr);
        EXPECT_TRUE(heritage->Data().IsHeritage);

        auto plain = CreatePoi(kLoc, {{"tourism", "viewpoint"}});
        ASSERT_NE(plain, nullptr);
        EXPECT_TRUE(plain->Data().PhotoUrl.empty());
        EXPECT_FALSE(plain->Data().IsHeritage);
    }

} // namespace
