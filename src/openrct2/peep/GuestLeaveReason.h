/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#pragma once

#include "../Identifiers.h"
#include "../core/Money.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <string>

namespace OpenRCT2
{
    class DataSerialiser;
    struct GameState_t;
    struct Guest;
} // namespace OpenRCT2

namespace OpenRCT2::GuestLeaveReason
{
    // Every engine path that makes a guest head for the park exit.
    enum class Trigger : uint8_t
    {
        // The guest was already leaving when tracking started, e.g. in a park saved by another build.
        unknown,
        // Happiness, energy or cash fell below the stay thresholds and the periodic 5% roll succeeded.
        lowStats,
        // The guest had not been on any ride and could not find one to go on.
        noRideFound,
        sendAllGuestsHome,
        plugin,
        easterEggName,
        // A guest without the leaving flag reached the entrance while the park was closed.
        wanderedOutWhileClosed,
        // Guests arriving at the entrance who never got in.
        turnedAwayParkClosed,
        turnedAwayNoPath,
        turnedAwayEntranceFee,
        count,
    };

    namespace LowStat
    {
        constexpr uint8_t kHappiness = 1 << 0;
        constexpr uint8_t kEnergy = 1 << 1;
        constexpr uint8_t kCash = 1 << 2;
    } // namespace LowStat

    struct Reason
    {
        // Guest number, so a reason is never applied to a later guest that reuses the entity id.
        uint32_t peepId{};
        Trigger trigger = Trigger::unknown;
        // LowStat bits, only for Trigger::lowStats.
        uint8_t lowStats{};
        uint8_t happiness{};
        uint8_t happinessThreshold{};
        uint8_t energy{};
        uint8_t energyThreshold{};
        money64 cash{};
        // Minimum cash to stay for Trigger::lowStats, or the entrance fee for Trigger::turnedAwayEntranceFee.
        money64 cashThreshold{};
        // Time in the park as shown in the guest window, for Trigger::noRideFound.
        uint16_t timeInPark{};
        uint32_t tick{};
    };

    struct Event
    {
        uint64_t sequence{};
        EntityId guest = EntityId::GetNull();
        std::string guestName;
        Reason reason;
    };

    struct State
    {
        std::map<EntityId, Reason> reasons;
    };

    constexpr size_t kMaxEvents = 1000;

    // Captures the stats checked by the stay-or-leave decision and which of them failed.
    Reason MakeLowStatsReason(const Guest& guest);
    Reason MakeReason(const Guest& guest, Trigger trigger);

    // Records why the guest is leaving. Only the first reason is kept until the guest is forgotten.
    void Set(Guest& guest, const Reason& reason);
    void Forget(EntityId guest);
    const Reason* Get(const Guest& guest);

    bool IsLeaving(const Guest& guest);
    std::string Describe(const Reason& reason);
    // Empty if the guest is not leaving.
    std::string DescribeGuest(const Guest& guest);
    std::string FormatEvent(const Event& event);
    const char* GetTriggerName(Trigger trigger);

    void Reset(GameState_t& gameState);
    void Serialise(GameState_t& gameState, DataSerialiser& ds);

    // Diagnostic history of leave decisions since the park was loaded. Not part of the game state.
    const std::deque<Event>& GetEvents();
    uint64_t GetLatestSequence();
    const std::array<uint32_t, static_cast<size_t>(Trigger::count)>& GetTriggerTotals();
    uint32_t GetLowStatTotal(uint8_t lowStat);
    void ClearEvents();
    bool IsWatching();
    void SetWatching(bool watching);
} // namespace OpenRCT2::GuestLeaveReason
