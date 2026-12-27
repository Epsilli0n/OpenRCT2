/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#include "TestData.h"

#include <algorithm>
#include <gtest/gtest.h>
#include <openrct2/Cheats.h>
#include <openrct2/Context.h>
#include <openrct2/Game.h>
#include <openrct2/GameState.h>
#include <openrct2/OpenRCT2.h>
#include <openrct2/ParkImporter.h>
#include <openrct2/actions/cheats/CheatSetAction.h>
#include <openrct2/core/MemoryStream.h>
#include <openrct2/core/OrcaStream.hpp>
#include <openrct2/entity/EntityList.h>
#include <openrct2/entity/Guest.h>
#include <openrct2/interface/InteractiveConsole.h>
#include <openrct2/object/ObjectManager.h>
#include <openrct2/park/ParkFile.h>
#include <openrct2/peep/GuestLeaveReason.h>
#include <openrct2/ride/RideManager.hpp>
#include <openrct2/world/Map.h>
#include <string>
#include <vector>

using namespace OpenRCT2;
namespace Leave = OpenRCT2::GuestLeaveReason;

namespace
{
    class TestConsole final : public InteractiveConsole
    {
    public:
        std::vector<std::string> lines;

        void Clear() override
        {
            lines.clear();
        }
        void Close() override
        {
        }
        void Hide() override
        {
        }
        void WriteLine(std::string_view s, FormatToken) override
        {
            lines.emplace_back(s);
        }

        bool Contains(std::string_view text) const
        {
            return std::any_of(
                lines.begin(), lines.end(), [text](const std::string& line) { return line.find(text) != std::string::npos; });
        }
    };
} // namespace

class GuestLeaveReasonTests : public testing::Test
{
protected:
    std::unique_ptr<IContext> context;
    LegacyScene previousScene;

    void SetUp() override
    {
        previousScene = gLegacyScene;
        gOpenRCT2Headless = true;
        gOpenRCT2NoGraphics = true;
        context = CreateContext();
        ASSERT_TRUE(context->Initialise());
        ASSERT_TRUE(context->LoadParkFromFile(TestData::GetParkPath("small_park_with_ferris_wheel.sv6")));
        GameLoadInit();
        auto& state = getGameState();
        state.entities.resetAllEntities();
        state.park.numGuestsInPark = 0;
        state.park.numGuestsHeadingForPark = 0;
        state.park.flags.unset(ParkFlag::noMoney);
        state.currentTicks = 100000;
        Leave::Reset(state);
        Leave::SetWatching(false);
        ASSERT_FALSE(state.park.entrances.empty());
    }

    void TearDown() override
    {
        Leave::SetWatching(false);
        context.reset();
        gLegacyScene = previousScene;
    }

    Guest* AddWalkingGuest()
    {
        auto& state = getGameState();
        const auto entrance = state.park.entrances.front();
        const auto location = entrance.toTileCentre() + CoordsXYZ{ CoordsDirectionDelta[entrance.direction], 0 };
        auto* guest = Guest::generate(location);
        if (guest == nullptr)
            return nullptr;
        guest->moveToAndUpdateSpatialIndex(location);
        guest->outsideOfPark = false;
        state.park.numGuestsHeadingForPark--;
        state.park.numGuestsInPark++;
        guest->setState(PeepState::walking);
        guest->happiness = guest->happinessTarget = 200;
        guest->energy = guest->energyTarget = 200;
        guest->cashInPocket = 100.00_GBP;
        guest->parkEntryTime = state.currentTicks;
        return guest;
    }

    static void RunPeriodicChecks(Guest& guest, int32_t maxChecks)
    {
        const auto ticks = getGameState().currentTicks;
        for (int32_t i = 0; i < maxChecks && !Leave::IsLeaving(guest); ++i)
            guest.tick128UpdateGuest(ticks);
    }

    void SendHome()
    {
        auto& state = getGameState();
        GameActions::CheatSetAction action(CheatType::sendAllGuestsHome);
        ASSERT_EQ(action.Execute(state, state.park).error, GameActions::Status::ok);
    }

    void RoundTrip(MemoryStream& stream)
    {
        stream.SetPosition(0);
        auto importer = ParkImporter::CreateParkFile(context->GetObjectRepository());
        auto result = importer->LoadFromStream(&stream, false);
        context->GetObjectManager().LoadObjects(result.RequiredObjects);
        importer->Import(getGameState());
    }
};

TEST_F(GuestLeaveReasonTests, LowStatsDecisionRecordsTheFailedThresholds)
{
    auto* guest = AddWalkingGuest();
    ASSERT_NE(guest, nullptr);
    guest->happiness = guest->happinessTarget = 10;

    RunPeriodicChecks(*guest, 2000);
    ASSERT_TRUE(guest->peepFlags.has(PeepFlag::leavingPark));

    const auto* reason = Leave::Get(*guest);
    ASSERT_NE(reason, nullptr);
    EXPECT_EQ(reason->trigger, Leave::Trigger::lowStats);
    EXPECT_TRUE(reason->lowStats & Leave::LowStat::kHappiness);
    EXPECT_FALSE(reason->lowStats & Leave::LowStat::kCash);
    EXPECT_LT(reason->happiness, 45);
    EXPECT_EQ(reason->happinessThreshold, 45);
    EXPECT_EQ(reason->energyThreshold, 55);
    EXPECT_EQ(reason->cashThreshold, 5.00_GBP);
    EXPECT_EQ(reason->peepId, guest->peepId);

    const auto text = Leave::DescribeGuest(*guest);
    EXPECT_NE(text.find("Low stats: happiness "), std::string::npos) << text;
    EXPECT_NE(text.find("/255 (needs 45)"), std::string::npos) << text;

    ASSERT_EQ(Leave::GetEvents().size(), 1u);
    EXPECT_EQ(Leave::GetEvents().back().guest, guest->id);
    EXPECT_EQ(Leave::GetTriggerTotals()[static_cast<size_t>(Leave::Trigger::lowStats)], 1u);
    EXPECT_EQ(Leave::GetLowStatTotal(Leave::LowStat::kHappiness), 1u);
}

TEST_F(GuestLeaveReasonTests, NoMoneyParkUsesItsOwnThresholdsAndIgnoresCash)
{
    getGameState().park.flags.set(ParkFlag::noMoney);
    auto* guest = AddWalkingGuest();
    ASSERT_NE(guest, nullptr);
    guest->energy = guest->energyTarget = 65;
    guest->cashInPocket = 0;

    const auto reason = Leave::MakeLowStatsReason(*guest);
    EXPECT_EQ(reason.happinessThreshold, 60);
    EXPECT_EQ(reason.energyThreshold, 70);
    EXPECT_EQ(reason.lowStats, Leave::LowStat::kEnergy);
}

TEST_F(GuestLeaveReasonTests, GuestWhoFindsNoRideRecordsTimeInPark)
{
    for (auto& ride : RideManager(getGameState()))
        ride.status = RideStatus::closed;
    auto* guest = AddWalkingGuest();
    ASSERT_NE(guest, nullptr);
    guest->guestNumRides = 0;
    guest->parkEntryTime = getGameState().currentTicks - 5 * 2048;

    RunPeriodicChecks(*guest, 1);
    ASSERT_TRUE(guest->peepFlags.has(PeepFlag::leavingPark));

    const auto* reason = Leave::Get(*guest);
    ASSERT_NE(reason, nullptr);
    EXPECT_EQ(reason->trigger, Leave::Trigger::noRideFound);
    EXPECT_EQ(reason->timeInPark, 5);
    EXPECT_NE(Leave::DescribeGuest(*guest).find("Found no ride to go on"), std::string::npos);
}

TEST_F(GuestLeaveReasonTests, SendAllGuestsHomeKeepsAnEarlierReason)
{
    auto* earlier = AddWalkingGuest();
    auto* stayed = AddWalkingGuest();
    ASSERT_NE(earlier, nullptr);
    ASSERT_NE(stayed, nullptr);
    Leave::Set(*earlier, Leave::MakeReason(*earlier, Leave::Trigger::plugin));
    earlier->headForParkExit();

    SendHome();

    ASSERT_NE(Leave::Get(*earlier), nullptr);
    EXPECT_EQ(Leave::Get(*earlier)->trigger, Leave::Trigger::plugin);
    ASSERT_NE(Leave::Get(*stayed), nullptr);
    EXPECT_EQ(Leave::Get(*stayed)->trigger, Leave::Trigger::sendAllGuestsHome);
    EXPECT_EQ(Leave::DescribeGuest(*stayed), "Sent home by the Send all guests home cheat");
    EXPECT_EQ(Leave::GetEvents().size(), 2u);
}

TEST_F(GuestLeaveReasonTests, NotLeavingGuestHasNoReasonAndUntrackedLeaverIsUnknown)
{
    auto* guest = AddWalkingGuest();
    ASSERT_NE(guest, nullptr);
    EXPECT_TRUE(Leave::DescribeGuest(*guest).empty());

    // A guest that was already leaving in a park saved without leave reasons.
    guest->peepFlags.set(PeepFlag::leavingPark);
    EXPECT_EQ(Leave::Get(*guest), nullptr);
    EXPECT_EQ(Leave::DescribeGuest(*guest), "Unknown (no reason was recorded, for example in a park saved by another build)");
}

TEST_F(GuestLeaveReasonTests, ReasonsSurviveSaveWithoutRequiringThisBuild)
{
    auto* first = AddWalkingGuest();
    auto* second = AddWalkingGuest();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    const auto firstId = first->id;
    const auto secondId = second->id;
    SendHome();

    MemoryStream stream;
    ParkFileExporter exporter;
    exporter.Export(getGameState(), stream, kParkFileSaveCompressionLevel);
    {
        stream.SetPosition(0);
        OrcaStream saved(stream, OrcaStream::Mode::reading);
        EXPECT_EQ(saved.getHeader().minVersion, kParkFileMinVersion);
    }

    Leave::Reset(getGameState());
    RoundTrip(stream);

    auto& state = getGameState();
    EXPECT_EQ(state.guestLeaveReasons.reasons.size(), 2u);
    for (auto id : { firstId, secondId })
    {
        auto* guest = state.entities.tryGetEntity<Guest>(id);
        ASSERT_NE(guest, nullptr);
        ASSERT_NE(Leave::Get(*guest), nullptr);
        EXPECT_EQ(Leave::Get(*guest)->trigger, Leave::Trigger::sendAllGuestsHome);
    }
    // The decision history belongs to the session, not the save.
    EXPECT_TRUE(Leave::GetEvents().empty());
}

TEST_F(GuestLeaveReasonTests, RemovedGuestIsForgottenAndReusedIdsAreNotConfused)
{
    auto* guest = AddWalkingGuest();
    ASSERT_NE(guest, nullptr);
    SendHome();
    const auto id = guest->id;
    const auto name = guest->getName();
    guest->remove();

    EXPECT_FALSE(getGameState().guestLeaveReasons.reasons.contains(id));
    ASSERT_EQ(Leave::GetEvents().size(), 1u);
    EXPECT_EQ(Leave::GetEvents().back().guestName, name);
    EXPECT_NE(Leave::FormatEvent(Leave::GetEvents().back()).find(name), std::string::npos);

    // A stale entry left behind for a reused entity id must not describe the new guest.
    auto* next = AddWalkingGuest();
    ASSERT_NE(next, nullptr);
    auto stale = Leave::MakeReason(*next, Leave::Trigger::plugin);
    stale.peepId = next->peepId + 1;
    getGameState().guestLeaveReasons.reasons[next->id] = stale;
    EXPECT_EQ(Leave::Get(*next), nullptr);
    Leave::Set(*next, Leave::MakeReason(*next, Leave::Trigger::sendAllGuestsHome));
    ASSERT_NE(Leave::Get(*next), nullptr);
    EXPECT_EQ(Leave::Get(*next)->trigger, Leave::Trigger::sendAllGuestsHome);
}

TEST_F(GuestLeaveReasonTests, ConsoleCommandShowsSummaryLogAndControlsWatching)
{
    auto* tired = AddWalkingGuest();
    ASSERT_NE(tired, nullptr);
    tired->energy = tired->energyTarget = 20;
    Leave::Set(*tired, Leave::MakeLowStatsReason(*tired));
    tired->headForParkExit();
    ASSERT_NE(AddWalkingGuest(), nullptr);
    SendHome();

    TestConsole console;
    console.Execute("leave_reasons");
    EXPECT_TRUE(console.Contains("Leaving or turned away right now: 2.")) << ::testing::PrintToString(console.lines);
    EXPECT_TRUE(console.Contains("Low stats: 1 (low happiness 0, low energy 1, low cash 0)"));
    EXPECT_TRUE(console.Contains("Send all guests home cheat: 1"));
    EXPECT_TRUE(console.Contains("Leave decisions recorded since the park was loaded: 2."));

    console.Clear();
    console.Execute("leave_reasons log 1");
    EXPECT_TRUE(console.Contains("Last 1 of 2 recorded leave decisions"));
    EXPECT_TRUE(console.Contains("Sent home by the Send all guests home cheat"));
    EXPECT_FALSE(console.Contains("Low stats: energy"));

    console.Execute("leave_reasons watch on");
    EXPECT_TRUE(Leave::IsWatching());
    console.Execute("leave_reasons watch off");
    EXPECT_FALSE(Leave::IsWatching());

    const auto sequence = Leave::GetLatestSequence();
    console.Execute("leave_reasons clear");
    EXPECT_TRUE(Leave::GetEvents().empty());
    EXPECT_EQ(Leave::GetLatestSequence(), sequence);

    console.Clear();
    console.Execute("leave_reasons log 0");
    EXPECT_TRUE(console.Contains("positive whole number"));
}
